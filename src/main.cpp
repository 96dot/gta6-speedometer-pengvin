/*
 * SPDX-License-Identifier: MIT
 * GTA 6 Speedometer — Native Linux PengVIn Mod (ABI v1)
 * Ported from UriFuentes/gta6-speedometer v0.5.0 (MIT).
 *
 * Adds a bottom-right minimap speed ring (mph / km/h) with a sliding road
 * speed-limit sign, plain-text fallback mode, native PengVIn Phone settings
 * app (ABI v1.7+), and live Pause -> Settings -> PengVIn -> Mods controls.
 */

#include "pengvin_mod.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "core/limit_sign.h"
#include "core/settings.h"
#include "core/speed.h"
#include "game/addresses.h"
#include "game/code_match.h"
#include "game/gauge_render.h"
#include "game/minimap_driver.h"
#include "game/player_vehicle.h"
#include "game/ring_hud.h"
#include "game/road_limit.h"
#include "game/safe_mem.h"
#include "phone/app_drawing.h"
#include "phone/phone_app.h"
#include "phone/rasterizer.h"

#ifndef PENGVIN_MOD_EXPORT
#define PENGVIN_MOD_EXPORT __attribute__((visibility("default")))
#endif

#pragma GCC visibility push(hidden)
namespace {

constexpr const char* kModVersion = "0.5.0-pengvin.1";  // keep in sync with mod.toml
constexpr std::uint32_t kPhoneIconSize = 128u;
constexpr std::int64_t kMinMargin = -1;
constexpr std::int64_t kMaxMargin = 4000;

using MinimapFn = void (SP_MSABI*)(void*);

enum HookSlot : std::size_t {
  H_MINIMAP_TICK = 0,
  H_UPDATE_ALTIMETER = 1,
  H_COUNT = 2
};

struct InstalledHook {
  std::uintptr_t target = 0;
  std::uint64_t chainHandle = 0;
  bool chained = false;
  bool installed = false;
};

const pengvin_utf8_t kUnitOpts[] = {
    PENGVIN_UTF8_LIT("mph"),
    PENGVIN_UTF8_LIT("km/h"),
};

const pengvin_utf8_t kRateOpts[] = {
    PENGVIN_UTF8_LIT("Instant"),
    PENGVIN_UTF8_LIT("1 s"),
    PENGVIN_UTF8_LIT("2 s"),
};

std::uint32_t rateMsFromChoice(std::uint32_t idx) noexcept {
  if (idx == 1u) return 1000u;
  if (idx == 2u) return 2000u;
  return 0u;
}

std::uint32_t choiceFromRateMs(std::uint32_t ms) noexcept {
  if (ms == 1000u) return 1u;
  if (ms == 2000u) return 2u;
  return 0u;
}

std::uint64_t steadyNowMs() noexcept {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
}

// Persistent hook trampolines (8-byte aligned, never zeroed while mapped).
alignas(8) std::uintptr_t gOrigRaw[H_COUNT]{};
static_assert(alignof(decltype(gOrigRaw)) >= 8, "out_original must be 8-byte aligned");

InstalledHook gHooks[H_COUNT]{};
const pengvin_host_api_t* gHost = nullptr;
std::atomic<std::uintptr_t> gBase{0u};
std::atomic<int> gActiveDetours{0};
bool gInitialized = false;
bool gHasDetoursApi = false;
bool gHasOriginalBytesApi = false;
bool gHasPhoneApi = false;
std::atomic<bool> gShuttingDown{false};

struct DetourGuard {
  DetourGuard() noexcept { gActiveDetours.fetch_add(1, std::memory_order_acq_rel); }
  ~DetourGuard() noexcept { gActiveDetours.fetch_sub(1, std::memory_order_acq_rel); }
};

// Live settings (lock-free atomics for hook & tick reads).
std::atomic<bool> gCfgEnabled{true};
std::atomic<std::uint8_t> gCfgUnits{static_cast<std::uint8_t>(Units::mph)};
std::atomic<bool> gCfgLimitPopup{true};
std::atomic<bool> gCfgSimple{false};
std::atomic<std::uint32_t> gCfgUpdateMs{0u};
std::atomic<int> gCfgMarginRight{-1};
std::atomic<int> gCfgMarginBottom{-1};
std::atomic<bool> gCfgPhoneApp{true};

pengvin_config_id_t gCfgIdEnabled = 0;
pengvin_config_id_t gCfgIdUnits = 0;
pengvin_config_id_t gCfgIdLimitPopup = 0;
pengvin_config_id_t gCfgIdSimple = 0;
pengvin_config_id_t gCfgIdUpdateRate = 0;
pengvin_config_id_t gCfgIdMarginRight = 0;
pengvin_config_id_t gCfgIdMarginBottom = 0;
pengvin_config_id_t gCfgIdPhoneApp = 0;

// HUD state (guarded by gHudMu; never held across orig_tick/orig_altimeter or road/vehicle reads.
// Leaf widget helpers called inside RingHud/MinimapDriver are assumed non-reentrant with respect
// to kMinimapTick/kUpdateAltimeter).
std::mutex gHudMu;
SpeedSampler gSampler;
std::optional<MinimapDriver> gDriver;
std::optional<RingHud> gRing;
RoadFns gRoad{};

// Phone lifecycle lock (serializes registerPhoneApp/unregisterPhoneApp/gPhoneIconRgba against
// onShutdown; never acquired inside gPhoneMu or from host->phone callbacks).
std::mutex gPhoneLifeMu;
std::vector<std::uint8_t> gPhoneIconRgba;
std::atomic<std::uint32_t> gPhoneAppId{0u};

// Phone UI state (guarded by gPhoneMu; never held across host->phone.add/remove/close or config
// setters).
std::mutex gPhoneMu;
std::vector<std::uint8_t> gPhoneScreenRgba;
phone_raster::ScreenRenderer gPhoneRenderer;
PhoneApp gPhoneApp;
bool gPhoneOpen = false;
float gPhoneSign = 0.0f;
app_drawing::View gLastPaintedView{};
bool gHasPaintedOnce = false;

std::uintptr_t loadOrig(HookSlot slot) noexcept {
  return std::atomic_ref<std::uintptr_t>(gOrigRaw[slot]).load(std::memory_order_acquire);
}

void logFmt(pengvin_log_level_t level, const char* fmt, ...)
    __attribute__((format(printf, 2, 3)));
void logFmt(pengvin_log_level_t level, const char* fmt, ...) {
  if (!gHost || !gHost->log) return;
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  const int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  if (n <= 0) return;
  std::size_t len = static_cast<std::size_t>(n);
  if (len >= sizeof(buf)) len = sizeof(buf) - 1u;
  gHost->log(gHost->ctx, level, {reinterpret_cast<const std::uint8_t*>(buf), len});
}

void logMsg(const std::string& msg) {
  if (!gHost || !gHost->log || msg.empty()) return;
  gHost->log(gHost->ctx, PENGVIN_LOG_INFO,
             {reinterpret_cast<const std::uint8_t*>(msg.data()), msg.size()});
}

Settings loadSettings() noexcept {
  Settings s{};
  s.margins.right = gCfgMarginRight.load(std::memory_order_relaxed);
  s.margins.bottom = gCfgMarginBottom.load(std::memory_order_relaxed);
  s.units = gCfgUnits.load(std::memory_order_relaxed) == static_cast<std::uint8_t>(Units::kmh)
                ? Units::kmh
                : Units::mph;
  s.limitPopup = gCfgLimitPopup.load(std::memory_order_relaxed);
  s.simple = gCfgSimple.load(std::memory_order_relaxed);
  s.updateMs = gCfgUpdateMs.load(std::memory_order_relaxed);
  return s;
}

void storeChangedSettingsFromPhone(const Settings& before, const Settings& after) noexcept {
  if (before.units != after.units) {
    gCfgUnits.store(static_cast<std::uint8_t>(after.units), std::memory_order_relaxed);
  }
  if (before.limitPopup != after.limitPopup) {
    gCfgLimitPopup.store(after.limitPopup, std::memory_order_relaxed);
  }
  if (before.simple != after.simple) {
    gCfgSimple.store(after.simple, std::memory_order_relaxed);
  }
  if (before.updateMs != after.updateMs) {
    gCfgUpdateMs.store(after.updateMs, std::memory_order_relaxed);
  }
}

void pushChangedSettingsToHostConfig(const Settings& before, const Settings& after) noexcept {
  if (!gHost) return;
  if (gHost->config.set_choice) {
    if (before.units != after.units && gCfgIdUnits != 0u) {
      gHost->config.set_choice(gHost->config.ctx, gCfgIdUnits,
                               after.units == Units::kmh ? 1u : 0u);
    }
    if (before.updateMs != after.updateMs && gCfgIdUpdateRate != 0u) {
      gHost->config.set_choice(gHost->config.ctx, gCfgIdUpdateRate,
                               choiceFromRateMs(after.updateMs));
    }
  }
  if (gHost->config.set_bool) {
    if (before.limitPopup != after.limitPopup && gCfgIdLimitPopup != 0u) {
      gHost->config.set_bool(gHost->config.ctx, gCfgIdLimitPopup, after.limitPopup);
    }
    if (before.simple != after.simple && gCfgIdSimple != 0u) {
      gHost->config.set_bool(gHost->config.ctx, gCfgIdSimple, after.simple);
    }
  }
}

template <class F>
F gameFn(std::uintptr_t base, const rva::Fn& f) noexcept {
  return reinterpret_cast<F>(base + f.rva);
}

// ---- Guarded Win64 detours ----

void SP_MSABI onMinimapTick(void* cm) noexcept {
  const auto orig = reinterpret_cast<MinimapFn>(loadOrig(H_MINIMAP_TICK));
  if (!orig) return;

  DetourGuard activeGuard;
  const std::uintptr_t base = gBase.load(std::memory_order_acquire);
  if (gShuttingDown.load(std::memory_order_acquire) || !cm || base == 0u) {
    orig(cm);
    return;
  }

  const auto addr = reinterpret_cast<std::uintptr_t>(cm);
  bool calledOrig = false;
  try {
    const bool enabled = gCfgEnabled.load(std::memory_order_relaxed);
    const Settings settings = loadSettings();
    const std::uint64_t now = steadyNowMs();

    // Perform vehicle + road limit reads outside gHudMu so no mutex is held during Win64 calls.
    std::optional<float> rawMps;
    if (enabled) {
      rawMps = readPlayerVehicleSpeed(base);
    }

    std::optional<float> sampledMps;
    {
      std::lock_guard lock(gHudMu);
      sampledMps = gSampler.sample(now, rawMps, settings.updateMs);
    }

    float limitMps = 0.0f;
    if (enabled && sampledMps && !settings.simple) {
      limitMps = readRoadLimitMps(base, gRoad);
    }

    {
      std::lock_guard lock(gHudMu);
      if (gRing) {
        if (gRing->tick(addr, enabled ? sampledMps : std::nullopt, limitMps, settings, now)) {
          sampledMps.reset();
        }
      }
      if (gDriver) {
        gDriver->beginTick(addr, enabled ? sampledMps : std::nullopt, settings, now);
      }
    }

    calledOrig = true;
    orig(cm);

    {
      std::lock_guard lock(gHudMu);
      if (gDriver) gDriver->endTick(addr);
    }
  } catch (...) {
    if (!calledOrig) orig(cm);
  }
}

void SP_MSABI onUpdateAltimeter(void* cm) noexcept {
  const auto orig = reinterpret_cast<MinimapFn>(loadOrig(H_UPDATE_ALTIMETER));
  if (!orig) return;

  DetourGuard activeGuard;
  if (gShuttingDown.load(std::memory_order_acquire) || !cm) {
    orig(cm);
    return;
  }

  bool handled = false;
  try {
    std::lock_guard lock(gHudMu);
    if (gDriver) {
      handled = gDriver->updateAltimeter(reinterpret_cast<std::uintptr_t>(cm));
    }
  } catch (...) {
    handled = false;
  }

  if (!handled) orig(cm);
}

// ---- PengVIn Phone App (ABI v1.7+) ----

float signTarget(const PhoneApp& app) noexcept {
  return app.popupUsable() && app.settings().limitPopup ? 1.0f : 0.0f;
}

void paintPhoneLocked(std::uint32_t appId, bool force) {
  if (!gHost || !gHasPhoneApi || !gHost->phone.paint || appId == 0u || !gPhoneOpen) return;
  const app_drawing::View view{
      .settings = gPhoneApp.settings(),
      .spot = gPhoneApp.spot(),
      .warning = gPhoneApp.warning(),
      .signOut = easeOutCubic(gPhoneSign),
  };
  if (!force && gHasPaintedOnce && view == gLastPaintedView) return;
  gPhoneRenderer.render(view, gPhoneScreenRgba, PENGVIN_PHONE_SCREEN_WIDTH,
                        PENGVIN_PHONE_SCREEN_HEIGHT);
  gHost->phone.paint(gHost->phone.ctx, appId, gPhoneScreenRgba.data(), gPhoneScreenRgba.size());
  gLastPaintedView = view;
  gHasPaintedOnce = true;
}

void onPhoneOpened(std::uintptr_t) noexcept {
  if (gShuttingDown.load(std::memory_order_acquire)) return;
  try {
    const std::uint32_t id = gPhoneAppId.load(std::memory_order_acquire);
    const Settings now = loadSettings();
    std::lock_guard lock(gPhoneMu);
    gPhoneApp.open(now);
    gPhoneSign = signTarget(gPhoneApp);
    gPhoneOpen = true;
    gHasPaintedOnce = false;
    paintPhoneLocked(id, true);
  } catch (...) {
  }
}

bool onPhonePress(std::uintptr_t, std::uint32_t press, bool) noexcept {
  if (gShuttingDown.load(std::memory_order_acquire)) return false;
  try {
    std::optional<Button> btn;
    switch (press) {
      case PENGVIN_PHONE_UP: btn = Button::up; break;
      case PENGVIN_PHONE_DOWN: btn = Button::down; break;
      case PENGVIN_PHONE_LEFT: btn = Button::left; break;
      case PENGVIN_PHONE_RIGHT: btn = Button::right; break;
      case PENGVIN_PHONE_ACCEPT: btn = Button::select; break;
      case PENGVIN_PHONE_BACK: btn = Button::back; break;
      default: break;
    }
    if (!btn) return true;

    const std::uint32_t id = gPhoneAppId.load(std::memory_order_acquire);
    const Settings external = loadSettings();
    PhoneApp::Result result{};
    Settings before{};
    Settings updated{};
    bool closeViaApi = false;
    {
      std::lock_guard lock(gPhoneMu);
      if (!gPhoneOpen) return press != PENGVIN_PHONE_BACK;
      gPhoneApp.sync(external);
      before = gPhoneApp.settings();
      result = gPhoneApp.press(*btn);
      updated = gPhoneApp.settings();
      if (result.leave) {
        gPhoneOpen = false;
        // PengVIn closes an app on a `false` return only for PENGVIN_PHONE_BACK; when the user
        // selects the on-screen Back chevron with ACCEPT, request close explicitly via phone.close.
        if (press == PENGVIN_PHONE_BACK) return false;
        closeViaApi = true;
      } else {
        if (result.changed) {
          storeChangedSettingsFromPhone(before, updated);
        }
        paintPhoneLocked(id, false);
      }
    }
    if (closeViaApi) {
      if (gHost && gHasPhoneApi && gHost->phone.close && id != 0u) {
        gHost->phone.close(gHost->phone.ctx, id);
      }
      return true;
    }
    if (result.changed) {
      pushChangedSettingsToHostConfig(before, updated);
    }
    return true;
  } catch (...) {
    return true;
  }
}

void onPhoneWheel(std::uintptr_t, std::int32_t notches) noexcept {
  if (gShuttingDown.load(std::memory_order_acquire) || notches == 0) return;
  try {
    const std::uint32_t id = gPhoneAppId.load(std::memory_order_acquire);
    const Settings external = loadSettings();
    const Button btn = notches > 0 ? Button::up : Button::down;
    const int steps =
        static_cast<int>(std::min<std::int64_t>(std::llabs(static_cast<std::int64_t>(notches)), 6));
    std::lock_guard lock(gPhoneMu);
    if (!gPhoneOpen) return;
    gPhoneApp.sync(external);
    for (int i = 0; i < steps; ++i) {
      (void)gPhoneApp.press(btn);
    }
    paintPhoneLocked(id, false);
  } catch (...) {
  }
}

void onPhoneClosed(std::uintptr_t, std::uint32_t) noexcept {
  try {
    std::lock_guard lock(gPhoneMu);
    gPhoneOpen = false;
    gHasPaintedOnce = false;
  } catch (...) {
  }
}

void registerPhoneApp() noexcept {
  try {
    std::lock_guard lifeLock(gPhoneLifeMu);
    if (gShuttingDown.load(std::memory_order_acquire) || !gHost || !gHasPhoneApi ||
        !gHost->phone.add) {
      return;
    }
    if (gPhoneAppId.load(std::memory_order_acquire) != 0u) return;
    if (gPhoneIconRgba.empty()) {
      phone_raster::renderPhoneIcon(gPhoneIconRgba, kPhoneIconSize);
    }
    pengvin_phone_app_t desc{};
    desc.size = sizeof(desc);
    desc.flags = 0u;
    desc.key = PENGVIN_UTF8_LIT("speedometer");
    desc.name = PENGVIN_UTF8_LIT("Speedometer");
    desc.icon = gPhoneIconRgba.data();
    desc.icon_width = kPhoneIconSize;
    desc.icon_height = kPhoneIconSize;
    desc.on_opened = onPhoneOpened;
    desc.on_press = onPhonePress;
    desc.on_wheel = onPhoneWheel;
    desc.on_closed = onPhoneClosed;
    desc.user = 0u;

    const std::uint32_t id = gHost->phone.add(gHost->phone.ctx, &desc);
    if (id != 0u) {
      gPhoneAppId.store(id, std::memory_order_release);
      logFmt(PENGVIN_LOG_INFO, "phone app 'Speedometer' registered (id=%u)", id);
    } else {
      logFmt(PENGVIN_LOG_WARN, "phone app 'Speedometer' could not be registered");
    }
  } catch (...) {
  }
}

void unregisterPhoneApp() noexcept {
  try {
    std::lock_guard lifeLock(gPhoneLifeMu);
    const std::uint32_t id = gPhoneAppId.exchange(0u, std::memory_order_acq_rel);
    if (id != 0u && gHost && gHasPhoneApi && gHost->phone.remove) {
      gHost->phone.remove(gHost->phone.ctx, id);
    }
    std::lock_guard lock(gPhoneMu);
    gPhoneOpen = false;
    gHasPaintedOnce = false;
    gPhoneRenderer.reset();
  } catch (...) {
  }
}

// ---- Live config callbacks (script thread) ----

void onCfgEnabled(std::uintptr_t, pengvin_config_id_t, bool value) noexcept {
  gCfgEnabled.store(value, std::memory_order_relaxed);
}

void onCfgUnits(std::uintptr_t, pengvin_config_id_t, std::uint32_t idx) noexcept {
  const Units u = idx == 1u ? Units::kmh : Units::mph;
  gCfgUnits.store(static_cast<std::uint8_t>(u), std::memory_order_relaxed);
}

void onCfgLimitPopup(std::uintptr_t, pengvin_config_id_t, bool value) noexcept {
  gCfgLimitPopup.store(value, std::memory_order_relaxed);
}

void onCfgSimple(std::uintptr_t, pengvin_config_id_t, bool value) noexcept {
  gCfgSimple.store(value, std::memory_order_relaxed);
}

void onCfgUpdateRate(std::uintptr_t, pengvin_config_id_t, std::uint32_t idx) noexcept {
  gCfgUpdateMs.store(rateMsFromChoice(idx), std::memory_order_relaxed);
}

void onCfgMarginRight(std::uintptr_t, pengvin_config_id_t, std::int64_t value) noexcept {
  gCfgMarginRight.store(static_cast<int>(std::clamp(value, kMinMargin, kMaxMargin)),
                        std::memory_order_relaxed);
}

void onCfgMarginBottom(std::uintptr_t, pengvin_config_id_t, std::int64_t value) noexcept {
  gCfgMarginBottom.store(static_cast<int>(std::clamp(value, kMinMargin, kMaxMargin)),
                         std::memory_order_relaxed);
}

void onCfgPhoneApp(std::uintptr_t, pengvin_config_id_t, bool value) noexcept {
  const bool prev = gCfgPhoneApp.exchange(value, std::memory_order_acq_rel);
  if (prev == value || gShuttingDown.load(std::memory_order_acquire) || !gHasPhoneApi) return;
  if (value) {
    registerPhoneApp();
  } else {
    unregisterPhoneApp();
  }
}

// ---- Script tick & shutdown ----

void onTick(std::uintptr_t, std::uint32_t, double dt, bool) noexcept {
  if (gShuttingDown.load(std::memory_order_acquire)) return;
  const std::uint32_t id = gPhoneAppId.load(std::memory_order_acquire);
  if (id == 0u) return;

  try {
    const Settings external = loadSettings();
    std::lock_guard lock(gPhoneMu);
    if (!gPhoneOpen) return;
    gPhoneApp.sync(external);
    const float target = signTarget(gPhoneApp);
    const float dtMs = std::clamp(static_cast<float>(dt * 1000.0), 0.0f, 100.0f);
    const float step = dtMs / static_cast<float>(LimitSign::kSlideMs);
    gPhoneSign = std::clamp(target, gPhoneSign - step, gPhoneSign + step);
    paintPhoneLocked(id, false);
  } catch (...) {
  }
}

void removeAllHooks() noexcept {
  if (!gHost) return;
  for (std::size_t i = 0; i < H_COUNT; ++i) {
    if (!gHooks[i].installed) continue;
    if (gHooks[i].chained && gHasDetoursApi && gHost->detours.remove) {
      gHost->detours.remove(gHost->detours.ctx, gHooks[i].chainHandle);
    } else if (!gHooks[i].chained && gHost->hooks.remove_detour) {
      gHost->hooks.remove_detour(gHost->hooks.ctx, gHooks[i].target);
    }
    gHooks[i] = {};
  }
}

void resetConfigIds() noexcept {
  gCfgIdEnabled = 0;
  gCfgIdUnits = 0;
  gCfgIdLimitPopup = 0;
  gCfgIdSimple = 0;
  gCfgIdUpdateRate = 0;
  gCfgIdMarginRight = 0;
  gCfgIdMarginBottom = 0;
  gCfgIdPhoneApp = 0;
}

void onShutdown(std::uintptr_t) noexcept {
  gShuttingDown.store(true, std::memory_order_release);
  gaugeRenderSetShuttingDown(true);
  unregisterPhoneApp();
  removeAllHooks();

  // Wait briefly for any in-flight detour callback to leave before clearing HUD state and globals.
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(50);
  while (gActiveDetours.load(std::memory_order_acquire) > 0 &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }

  try {
    std::lock_guard lock(gHudMu);
    // PengVIn suspends title threads before calling shutdown, so we restore adopted shape widget
    // vtables via guarded memory writes only (no Win64 UI calls on the shutdown thread).
    if (gRing) gRing->restoreVtables();
    gSampler.reset();
    gRing.reset();
    gDriver.reset();
  } catch (...) {
  }
  try {
    std::lock_guard lock(gPhoneMu);
    gPhoneApp = {};
    gPhoneOpen = false;
    gPhoneSign = 0.0f;
    gHasPaintedOnce = false;
    gPhoneScreenRgba.clear();
    gPhoneRenderer.reset();
  } catch (...) {
  }

  logFmt(PENGVIN_LOG_INFO, "GTA 6 Speedometer %s stopped", kModVersion);
  resetConfigIds();
  {
    std::lock_guard lifeLock(gPhoneLifeMu);
    gHost = nullptr;
    gHasPhoneApi = false;
  }
  gBase.store(0u, std::memory_order_release);
  gInitialized = false;
  gHasDetoursApi = false;
  gHasOriginalBytesApi = false;
}

// ---- Verification & hook installation ----

bool verifyFunctionPrologue(std::uintptr_t base, const rva::Fn& fn) noexcept {
  if (!gHost || base == 0u ||
      static_cast<std::uint64_t>(fn.rva) + fn.bytes.size() > gHost->title_image_size) {
    return false;
  }
  const std::uintptr_t addr = base + fn.rva;
  rva::Bytes16 bytes{};
  if (gHasOriginalBytesApi && gHost->detours_more.original_bytes &&
      gHost->detours_more.original_bytes(gHost->detours_more.ctx, addr, bytes.data(),
                                         bytes.size())) {
    return bytes == fn.bytes;
  }
  if (!safeRead(addr, bytes.data(), bytes.size())) return false;
  return codeMatches(bytes, fn.bytes);
}

bool installOneHook(std::uintptr_t base, HookSlot slot, const char* name, const rva::Fn& fn,
                    std::size_t hookLen, std::uintptr_t detour) noexcept {
  const std::uintptr_t target = base + fn.rva;
  std::atomic_ref<std::uintptr_t>(gOrigRaw[slot]).store(0u, std::memory_order_release);

  if (gHasDetoursApi && gHost->detours.install) {
    pengvin_detour_desc_t desc{};
    desc.size = sizeof(desc);
    desc.flags = 0u;
    desc.target = target;
    desc.expected = fn.bytes.data();
    desc.expected_len = hookLen;
    desc.detour = detour;
    desc.out_original = &gOrigRaw[slot];
    std::uint64_t handle = 0;
    const std::uint32_t rc = gHost->detours.install(gHost->detours.ctx, &desc, &handle);
    if (rc != PENGVIN_HOOK_OK) {
      logFmt(PENGVIN_LOG_ERROR, "hook '%s' (+0x%08X): detours.install failed (rc=%u)", name,
             fn.rva, rc);
      return false;
    }
    if (loadOrig(slot) == 0u) {
      if (gHost->detours.remove) gHost->detours.remove(gHost->detours.ctx, handle);
      logFmt(PENGVIN_LOG_ERROR, "hook '%s' (+0x%08X): null original pointer; rolled back", name,
             fn.rva);
      return false;
    }
    gHooks[slot] = {target, handle, true, true};
    logFmt(PENGVIN_LOG_INFO, "hook '%s' installed (chained, +0x%08X)", name, fn.rva);
    return true;
  }

  if (gHost->hooks.install_detour) {
    if (!gHost->hooks.install_detour(gHost->hooks.ctx, target, fn.bytes.data(), hookLen, detour,
                                     &gOrigRaw[slot])) {
      logFmt(PENGVIN_LOG_ERROR, "hook '%s' (+0x%08X): install_detour failed", name, fn.rva);
      return false;
    }
    if (loadOrig(slot) == 0u) {
      if (gHost->hooks.remove_detour) gHost->hooks.remove_detour(gHost->hooks.ctx, target);
      logFmt(PENGVIN_LOG_ERROR, "hook '%s' (+0x%08X): null original pointer; rolled back", name,
             fn.rva);
      return false;
    }
    gHooks[slot] = {target, 0u, false, true};
    logFmt(PENGVIN_LOG_INFO, "hook '%s' installed (+0x%08X)", name, fn.rva);
    return true;
  }

  logFmt(PENGVIN_LOG_ERROR, "hook '%s': host provides no detour API", name);
  return false;
}

void registerSettings() noexcept {
  if (!gHost) return;
  const auto& cfg = gHost->config;

  if (cfg.register_bool && cfg.get_bool) {
    gCfgIdEnabled = cfg.register_bool(
        cfg.ctx, PENGVIN_UTF8_LIT("enabled"), PENGVIN_UTF8_LIT("Enable Speedometer"),
        PENGVIN_UTF8_LIT("Show the minimap speedometer while driving ground or water vehicles."),
        true, onCfgEnabled, 0u);
    if (gCfgIdEnabled != 0u) {
      gCfgEnabled.store(cfg.get_bool(cfg.ctx, gCfgIdEnabled), std::memory_order_relaxed);
    }

    gCfgIdLimitPopup = cfg.register_bool(
        cfg.ctx, PENGVIN_UTF8_LIT("limit_popup"), PENGVIN_UTF8_LIT("Speed Limit Popup"),
        PENGVIN_UTF8_LIT(
            "Slide out the road speed-limit sign near or over the limit. The bar still turns pink "
            "when speeding."),
        true, onCfgLimitPopup, 0u);
    if (gCfgIdLimitPopup != 0u) {
      gCfgLimitPopup.store(cfg.get_bool(cfg.ctx, gCfgIdLimitPopup), std::memory_order_relaxed);
    }

    gCfgIdSimple = cfg.register_bool(
        cfg.ctx, PENGVIN_UTF8_LIT("simple"), PENGVIN_UTF8_LIT("Simplified Speedometer"),
        PENGVIN_UTF8_LIT("Show only the speed as plain text (e.g. 57 mph) without the ring."),
        false, onCfgSimple, 0u);
    if (gCfgIdSimple != 0u) {
      gCfgSimple.store(cfg.get_bool(cfg.ctx, gCfgIdSimple), std::memory_order_relaxed);
    }

    if (gHasPhoneApi) {
      gCfgIdPhoneApp = cfg.register_bool(
          cfg.ctx, PENGVIN_UTF8_LIT("phone_app"), PENGVIN_UTF8_LIT("In-Game Phone App"),
          PENGVIN_UTF8_LIT("Add a Speedometer settings app tile to the in-game phone."), true,
          onCfgPhoneApp, 0u);
      if (gCfgIdPhoneApp != 0u) {
        gCfgPhoneApp.store(cfg.get_bool(cfg.ctx, gCfgIdPhoneApp), std::memory_order_relaxed);
      }
    }
  }

  if (cfg.register_choice && cfg.get_choice) {
    gCfgIdUnits = cfg.register_choice(
        cfg.ctx, PENGVIN_UTF8_LIT("units"), PENGVIN_UTF8_LIT("Units"),
        PENGVIN_UTF8_LIT("Display speed and road limits in mph or km/h."), kUnitOpts, 2u, 0u,
        onCfgUnits, 0u);
    if (gCfgIdUnits != 0u) {
      const std::uint32_t idx = cfg.get_choice(cfg.ctx, gCfgIdUnits);
      gCfgUnits.store(static_cast<std::uint8_t>(idx == 1u ? Units::kmh : Units::mph),
                      std::memory_order_relaxed);
    }

    gCfgIdUpdateRate = cfg.register_choice(
        cfg.ctx, PENGVIN_UTF8_LIT("update_rate"), PENGVIN_UTF8_LIT("Speed Update Rate"),
        PENGVIN_UTF8_LIT("How often the displayed speed refreshes while driving."), kRateOpts, 3u,
        0u, onCfgUpdateRate, 0u);
    if (gCfgIdUpdateRate != 0u) {
      gCfgUpdateMs.store(rateMsFromChoice(cfg.get_choice(cfg.ctx, gCfgIdUpdateRate)),
                         std::memory_order_relaxed);
    }
  }

  if (cfg.register_int && cfg.get_int) {
    gCfgIdMarginRight = cfg.register_int(
        cfg.ctx, PENGVIN_UTF8_LIT("margin_right"), PENGVIN_UTF8_LIT("Right Margin"),
        PENGVIN_UTF8_LIT("Distance from the minimap's right edge in UI units (-1 = default)."),
        kMinMargin, kMinMargin, kMaxMargin, 5, onCfgMarginRight, 0u);
    if (gCfgIdMarginRight != 0u) {
      gCfgMarginRight.store(
          static_cast<int>(std::clamp(cfg.get_int(cfg.ctx, gCfgIdMarginRight), kMinMargin,
                                      kMaxMargin)),
          std::memory_order_relaxed);
    }

    gCfgIdMarginBottom = cfg.register_int(
        cfg.ctx, PENGVIN_UTF8_LIT("margin_bottom"), PENGVIN_UTF8_LIT("Bottom Margin"),
        PENGVIN_UTF8_LIT("Distance from the minimap's bottom edge in UI units (-1 = default)."),
        kMinMargin, kMinMargin, kMaxMargin, 5, onCfgMarginBottom, 0u);
    if (gCfgIdMarginBottom != 0u) {
      gCfgMarginBottom.store(
          static_cast<int>(std::clamp(cfg.get_int(cfg.ctx, gCfgIdMarginBottom), kMinMargin,
                                      kMaxMargin)),
          std::memory_order_relaxed);
    }
  }
}

}  // namespace
#pragma GCC visibility pop

extern "C" PENGVIN_MOD_EXPORT bool pengvin_mod_entry(const pengvin_host_api_t* host,
                                                     pengvin_mod_callbacks_t* callbacks) {
  if (!host || !callbacks || host->abi_version != PENGVIN_MOD_ABI_VERSION ||
      host->size < offsetof(pengvin_host_api_t, mod_dir) ||
      callbacks->size < sizeof(pengvin_mod_callbacks_t)) {
    return false;
  }
  if (!host->log || !host->memory.read || !host->memory.write || !host->memory.call_win64) {
    return false;
  }
  if (gInitialized) return false;

  try {
    gHost = host;
    const std::uintptr_t base = host->title_base;
    gBase.store(base, std::memory_order_release);
    gShuttingDown.store(false, std::memory_order_release);
    resetConfigIds();

    gHasDetoursApi =
        host->size >= offsetof(pengvin_host_api_t, detours) + sizeof(host->detours) &&
        host->detours.install != nullptr && host->detours.remove != nullptr;
    gHasOriginalBytesApi =
        host->size >= offsetof(pengvin_host_api_t, detours_more) + sizeof(host->detours_more) &&
        host->detours_more.original_bytes != nullptr;
    gHasPhoneApi =
        host->size >= offsetof(pengvin_host_api_t, phone) + sizeof(host->phone) &&
        host->phone.add != nullptr && host->phone.remove != nullptr &&
        host->phone.paint != nullptr && host->phone.close != nullptr;

    safe_mem::setOps({host->memory.read, host->memory.write});

    if (base == 0u || host->title_timestamp != rva::kTitleTimeDateStamp ||
        host->title_image_size < rva::kMinImageSize) {
      logFmt(PENGVIN_LOG_ERROR,
             "unsupported title build (timestamp=0x%08X, image_size=0x%08X); expected GTA VI "
             "1.0.2.1 (0x%08X)",
             host->title_timestamp, host->title_image_size, rva::kTitleTimeDateStamp);
      gHost = nullptr;
      gBase.store(0u, std::memory_order_release);
      return false;
    }

    for (const rva::Fn& fn : rva::kAll) {
      if (!verifyFunctionPrologue(base, fn)) {
        logFmt(PENGVIN_LOG_ERROR, "unexpected code at rva 0x%08X: mod idle", fn.rva);
        gHost = nullptr;
        gBase.store(0u, std::memory_order_release);
        return false;
      }
    }

    // Initialize HUD drivers.
    {
      std::lock_guard lock(gHudMu);
      gSampler.reset();
      gDriver.emplace(
          GameFns{gameFn<void (SP_MSABI*)(void*, const char*)>(base, rva::kSetText),
                  gameFn<void (SP_MSABI*)(void*, std::uint8_t)>(base, rva::kSetVisible),
                  gameFn<void (SP_MSABI*)(void*, std::uint8_t)>(base, rva::kSetHorizonHidden),
                  gameFn<void (SP_MSABI*)(void*, std::uint8_t, std::uint32_t)>(
                      base, rva::kSetShowAltimeter),
                  gameFn<void (SP_MSABI*)(void*)>(base, rva::kInvalidateLayout)},
          logMsg);

      const RenderFns render{gameFn<void (SP_MSABI*)(void*, void*)>(base, rva::kWidgetRender),
                             gameFn<std::uint8_t (SP_MSABI*)(void*)>(base, rva::kNodeValid),
                             gameFn<void (SP_MSABI*)(void*, std::uint64_t)>(base,
                                                                            rva::kReserveBytes),
                             gameFn<void (SP_MSABI*)(void*, void*, std::uint64_t)>(base,
                                                                                   rva::kGrowFills),
                             gameFn<void (SP_MSABI*)(void*, void*, std::uint64_t)>(
                                 base, rva::kGrowStrokes),
                             gameFn<void (SP_MSABI*)(void*, void*)>(base, rva::kSetNodePath),
                             base + rva::kShapeAllocator,
                             base + rva::kPathVtable};

      if (gaugeRenderInit(render, base + rva::kShapeVtable, base + rva::kShapeRender.rva)) {
        gRoad = {base + rva::kVehicleRoute.rva, base + rva::kRouteRoadNode.rva,
                 host->memory.call_win64};
        gRing.emplace(
            RingFns{gameFn<void* (SP_MSABI*)()>(base, rva::kNewShape),
                    gameFn<void* (SP_MSABI*)()>(base, rva::kNewText),
                    gameFn<std::uint8_t (SP_MSABI*)(void*, void*, std::uint32_t)>(
                        base, rva::kInsertChild),
                    gameFn<void (SP_MSABI*)(void*, std::uint32_t)>(base, rva::kMarkDirty),
                    gameFn<void (SP_MSABI*)(void*, std::uint8_t)>(base, rva::kSetVisible),
                    gameFn<void (SP_MSABI*)(void*, const char*)>(base, rva::kSetText),
                    gameFn<void (SP_MSABI*)(void*)>(base, rva::kInvalidateLayout),
                    gameFn<void* (SP_MSABI*)(void*, std::uint32_t)>(base, rva::kHeapEnter),
                    gameFn<void (SP_MSABI*)(std::uintptr_t)>(base, rva::kHeapLeave),
                    gameFn<void* (SP_MSABI*)(std::uint64_t, std::uint64_t)>(base, rva::kHeapAlloc),
                    &gaugeRenderAdopt, &gaugeRenderRestore, &gaugeRenderSet, &gaugeRenderCount},
            logMsg);
      } else {
        gRing.reset();
        logFmt(PENGVIN_LOG_WARN, "shape widgets not as expected: using plain-text speedometer");
      }
    }

    // Install minimap hooks before registering settings/phone app so partial failure rolls back
    // cleanly without leaving dangling config callbacks.
    if (!installOneHook(base, H_MINIMAP_TICK, "minimap_tick", rva::kMinimapTick,
                        rva::kMinimapTickHookLen,
                        reinterpret_cast<std::uintptr_t>(&onMinimapTick)) ||
        !installOneHook(base, H_UPDATE_ALTIMETER, "update_altimeter", rva::kUpdateAltimeter,
                        rva::kUpdateAltimeterHookLen,
                        reinterpret_cast<std::uintptr_t>(&onUpdateAltimeter))) {
      gShuttingDown.store(true, std::memory_order_release);
      removeAllHooks();
      std::lock_guard lock(gHudMu);
      gRing.reset();
      gDriver.reset();
      gHost = nullptr;
      gBase.store(0u, std::memory_order_release);
      return false;
    }

    registerSettings();

    if (gHasPhoneApi) {
      if (gCfgPhoneApp.load(std::memory_order_relaxed)) {
        registerPhoneApp();
      } else if (host->phone.prepare) {
        (void)host->phone.prepare(host->phone.ctx);
      }
    } else {
      logFmt(PENGVIN_LOG_INFO, "host ABI < 1.7: phone app disabled (Pause Settings remain active)");
    }

    gInitialized = true;
    callbacks->user = 0u;
    callbacks->tick = onTick;
    callbacks->shutdown = onShutdown;
    logFmt(PENGVIN_LOG_INFO, "GTA 6 Speedometer %s loaded", kModVersion);
    return true;
  } catch (...) {
    gShuttingDown.store(true, std::memory_order_release);
    removeAllHooks();
    unregisterPhoneApp();
    gHost = nullptr;
    gBase.store(0u, std::memory_order_release);
    return false;
  }
}
