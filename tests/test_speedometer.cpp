#include <dlfcn.h>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/gauge.h"
#include "core/layout.h"
#include "core/limit_sign.h"
#include "core/settings.h"
#include "core/shape_path.h"
#include "core/speed.h"
#include "game/addresses.h"
#include "game/code_match.h"
#include "game/gauge_render.h"
#include "game/minimap_driver.h"
#include "game/player_vehicle.h"
#include "game/ring_hud.h"
#include "game/road_limit.h"
#include "game/safe_mem.h"
#include "pengvin_mod.h"
#include "phone/app_drawing.h"
#include "phone/font.h"
#include "phone/phone_app.h"
#include "phone/rasterizer.h"

namespace {

int gChecks = 0;

#define CHECK(expr)                                                                         \
  do {                                                                                      \
    ++gChecks;                                                                              \
    if (!(expr)) {                                                                          \
      std::cerr << "FAIL [" << __FILE__ << ":" << __LINE__ << "]: " << #expr << std::endl;  \
      std::exit(1);                                                                         \
    }                                                                                       \
  } while (0)

bool directRead(std::uintptr_t addr, std::uint8_t* out, std::size_t len) {
  if (addr < 0x10000u || !out) return false;
  std::memcpy(out, reinterpret_cast<const void*>(addr), len);
  return true;
}

bool directWrite(std::uintptr_t addr, const std::uint8_t* data, std::size_t len) {
  if (addr < 0x10000u || !data) return false;
  std::memcpy(reinterpret_cast<void*>(addr), data, len);
  return true;
}

void testCoreSpeedAndLayout() {
  CHECK(speedFromMps(0.0f, Units::mph) == 0);
  CHECK(speedFromMps(0.13f, Units::mph) == 0);
  CHECK(speedFromMps(25.4813f, Units::mph) == 57);
  CHECK(speedFromMps(25.4813f, Units::kmh) == 92);
  CHECK(speedFromMps(9999.0f, Units::mph) == 999);
  CHECK(speedFromMps(NAN, Units::kmh) == 0);
  CHECK(speedText(57, Units::mph) == "57 mph");
  CHECK(speedText(92, Units::kmh) == "92 km/h");

  SpeedSampler sampler;
  CHECK(!sampler.sample(100, std::nullopt, 1000).has_value());
  CHECK(sampler.sample(100, 10.0f, 1000).value() == 10.0f);
  CHECK(sampler.sample(500, 20.0f, 1000).value() == 10.0f);
  CHECK(sampler.sample(1100, 20.0f, 1000).value() == 20.0f);
  CHECK(!sampler.sample(1200, std::nullopt, 1000).has_value());

  const Placement orig{10, 20, 30, 40, kAlignLeft};
  const Placement swapped = toBottomRight(orig, {-1, -1}, true);
  CHECK(swapped.hAlign == kAlignRight && swapped.left == 30 && swapped.right == 10 &&
        swapped.bottom == 40);
  const Placement customOuter = toBottomRight(orig, {100, 50}, true);
  CHECK(customOuter.left == 0 && customOuter.right == 100 && customOuter.bottom == 50);
  const Placement customInner = toBottomRight(orig, {100, 50}, false);
  CHECK(customInner.left == 0 && customInner.right == 0 && customInner.bottom == 0);
}

void testLimitSignAndGauge() {
  CHECK(!postedLimitFromMps(0.0f, Units::mph).has_value());
  CHECK(!postedLimitFromMps(120.0f, Units::mph).has_value());
  CHECK(postedLimitFromMps(70.0f / kMphPerMps, Units::mph).value() == 70);
  CHECK(postedLimitFromMps(70.0f / kMphPerMps, Units::kmh).value() == 113);

  LimitSign sign;
  sign.update(1000, 68, 70, Units::mph);
  CHECK(sign.limit() == 70);
  CHECK(!sign.over());
  sign.update(1100, 72, 70, Units::mph);
  CHECK(sign.over());
  CHECK(sign.out() > 0.0f);
  // Hold gap for < 3s across junction
  sign.update(2500, 72, std::nullopt, Units::mph);
  CHECK(sign.limit() == 70 && sign.over());
  // Clear after > 3s gap (candidate became 0 at 2500ms)
  sign.update(5600, 72, std::nullopt, Units::mph);
  CHECK(!sign.over());

  const gauge::Look a{.mph = 60, .limit = 70, .signOut = 0.5f, .over = false};
  const gauge::Look b{.mph = 60.1f, .limit = 70, .signOut = 0.5f, .over = false};
  const gauge::Look c{.mph = 61.0f, .limit = 70, .signOut = 0.5f, .over = false};
  CHECK(!gauge::looksDifferent(a, b));
  CHECK(gauge::looksDifferent(a, c));

  const Drawing d = gauge::draw(a);
  CHECK(!d.bytes.empty());
  CHECK(!d.fills.empty());
  CHECK(!d.strokes.empty());
}

void testShapePainterStyleCap() {
  ShapePainter p;
  for (int i = 0; i < 80; ++i) {
    p.layer(0xFF000000u | static_cast<std::uint32_t>(i + 1));
    p.move(0, 0);
    p.line(10, 0);
    p.line(10, 10);
  }
  const Drawing d = p.finish();
  CHECK(d.fills.size() == ShapePainter::kMaxStyles);
}

void testCodeMatches() {
  CHECK(codeMatches(rva::kMinimapTick.bytes, rva::kMinimapTick.bytes));

  rva::Bytes16 tlsPatched = rva::kHeapEnter.bytes;
  tlsPatched[7] = 0xB8;
  tlsPatched[8] = 0;
  tlsPatched[9] = 0;
  tlsPatched[10] = 0;
  tlsPatched[11] = 0;
  tlsPatched[12] = 0x90;
  tlsPatched[13] = 0xE8;
  CHECK(codeMatches(tlsPatched, rva::kHeapEnter.bytes));

  rva::Bytes16 bad = rva::kMinimapTick.bytes;
  bad[0] = 0x90;
  CHECK(!codeMatches(bad, rva::kMinimapTick.bytes));
}

void testHalfToFloatAndRoadLimit() {
  CHECK(std::abs(halfToFloat(0x3C00) - 1.0f) < 1e-4f);
  CHECK(std::abs(halfToFloat(0x4200) - 3.0f) < 1e-4f);
  CHECK(std::isnan(halfToFloat(0x7C00)));

  alignas(16) std::uint8_t vehBuf[0x200]{};
  alignas(16) std::uint8_t instBuf[0x100]{};
  alignas(16) std::uint8_t bodyBuf[0x100]{};
  alignas(16) std::uint8_t nodeBuf[0x80]{};

  const auto vehAddr = reinterpret_cast<std::uintptr_t>(vehBuf);
  const auto instAddr = reinterpret_cast<std::uintptr_t>(instBuf);
  const auto bodyAddr = reinterpret_cast<std::uintptr_t>(bodyBuf);
  const auto nodeAddr = reinterpret_cast<std::uintptr_t>(nodeBuf);

  const std::uint32_t handle = 0x40001u;
  std::memcpy(vehBuf + 0x9C, &handle, sizeof(handle));
  vehBuf[0xFA] = 0;
  std::memcpy(vehBuf + 0x38, &instAddr, sizeof(instAddr));
  instBuf[0x1A] = 0;
  std::memcpy(instBuf + 0x28, &bodyAddr, sizeof(bodyAddr));
  const float vel[3] = {30.0f, 0.0f, 0.0f};
  std::memcpy(bodyBuf + 0x80, vel, sizeof(vel));

  nodeBuf[road_node::kFlags] = 0;
  const std::uint16_t half31_25 = 0x4FD0u;
  std::memcpy(nodeBuf + road_node::kSpeedLimit, &half31_25, sizeof(half31_25));

  static std::uintptr_t sVehPtr = 0;
  static std::uintptr_t sNodePtr = 0;
  sVehPtr = vehAddr;
  sNodePtr = nodeAddr;

  static std::uintptr_t sFakeBase = 0x100000000ull;
  auto mockRead = [](std::uintptr_t addr, std::uint8_t* out, std::size_t len) -> bool {
    if (addr == sFakeBase + rva::kPlayerVehicle && len == sizeof(std::uintptr_t)) {
      std::memcpy(out, &sVehPtr, len);
      return true;
    }
    if (addr == sFakeBase + rva::kPauseA || addr == sFakeBase + rva::kPauseB) {
      std::memset(out, 0, len);
      return true;
    }
    return directRead(addr, out, len);
  };
  safe_mem::setOps({mockRead, directWrite});

  const auto spd = readPlayerVehicleSpeed(sFakeBase);
  CHECK(spd.has_value() && std::abs(*spd - 30.0f) < 1e-3f);

  vehBuf[0xFA] = 1;
  CHECK(!readPlayerVehicleSpeed(sFakeBase).has_value());
  vehBuf[0xFA] = 0;

  auto mockCallWin64 = [](std::uintptr_t func, const std::uint64_t* args, std::size_t argc,
                          std::uint64_t* outRax, std::uint32_t* outSig) -> bool {
    if (outSig) *outSig = 0;
    if (argc != 1 || !args || !outRax) return false;
    if (func == 0x1111u) {
      *outRax = 0x2222u;
      return true;
    }
    if (func == 0x3333u && args[0] == 0x2222u) {
      *outRax = sNodePtr;
      return true;
    }
    return false;
  };
  const RoadFns road{0x1111u, 0x3333u, mockCallWin64};
  const float lim = readRoadLimitMps(sFakeBase, road);
  CHECK(std::abs(lim - 31.25f) < 0.05f);

  auto faultCallWin64 = [](std::uintptr_t, const std::uint64_t*, std::size_t, std::uint64_t*,
                           std::uint32_t* outSig) -> bool {
    if (outSig) *outSig = 11u;
    return false;
  };
  CHECK(readRoadLimitMps(sFakeBase, {0x1111u, 0x3333u, faultCallWin64}) == 0.0f);

  safe_mem::setOps({directRead, directWrite});
}

// ---- Gauge path allocator & vtable adoption/restoration tests ----

struct FakeVec {
  std::uint8_t* data;
  std::uint64_t size;
  std::uint64_t capacity;
};

static std::uint8_t gFakePathBuf[0x200]{};
static std::uint8_t gFillStorage[0x400]{};
static std::uint8_t gStrokeStorage[0x400]{};
static std::uint8_t gCmdStorage[0x2000]{};
static bool gForceSmallCapacity = false;
static int gOrigRenderCalls = 0;

void SP_MSABI fakeWidgetRender(void*, void*) {}
void SP_MSABI fakeOrigShapeRender(void*, void*) { ++gOrigRenderCalls; }
std::uint8_t SP_MSABI fakeNodeValid(void*) { return 1; }
void SP_MSABI fakeReserveBytes(void* v, std::uint64_t cap) {
  auto* vec = static_cast<FakeVec*>(v);
  vec->data = gCmdStorage;
  vec->capacity = gForceSmallCapacity ? 1u : cap;
}
void SP_MSABI fakeGrowFills(void* v, void*, std::uint64_t count) {
  auto* vec = static_cast<FakeVec*>(v);
  vec->data = gFillStorage;
  vec->capacity = gForceSmallCapacity ? 0u : count;
}
void SP_MSABI fakeGrowStrokes(void* v, void*, std::uint64_t count) {
  auto* vec = static_cast<FakeVec*>(v);
  vec->data = gStrokeStorage;
  vec->capacity = gForceSmallCapacity ? 0u : count;
}
void SP_MSABI fakeSetNodePath(void*, void*) {}
void* SP_MSABI fakeAlloc(std::uintptr_t, std::uint64_t, void*) { return gFakePathBuf; }

void testGaugeRenderHardening() {
  safe_mem::setOps({directRead, directWrite});

  std::array<std::uintptr_t, 16> allocVtable{};
  allocVtable[0x50 / 8] = reinterpret_cast<std::uintptr_t>(&fakeAlloc);
  std::uintptr_t allocObj = reinterpret_cast<std::uintptr_t>(allocVtable.data());
  std::uintptr_t allocGlobal = reinterpret_cast<std::uintptr_t>(&allocObj);

  std::array<std::uintptr_t, 73> shapeVtable{};
  shapeVtable[1 + 31] = reinterpret_cast<std::uintptr_t>(&fakeOrigShapeRender);
  const std::uintptr_t origVt = reinterpret_cast<std::uintptr_t>(shapeVtable.data() + 1);

  const RenderFns fns{&fakeWidgetRender, &fakeNodeValid, &fakeReserveBytes, &fakeGrowFills,
                      &fakeGrowStrokes,  &fakeSetNodePath,
                      reinterpret_cast<std::uintptr_t>(&allocGlobal), 0x12345678u};
  CHECK(gaugeRenderInit(fns, origVt, reinterpret_cast<std::uintptr_t>(&fakeOrigShapeRender)));

  const Drawing d = gauge::draw({.mph = 67, .limit = 70, .signOut = 1.0f, .over = false});

  gForceSmallCapacity = false;
  CHECK(makeGamePath(d) != nullptr);

  // Undersized vector capacity must fail safely instead of writing out of bounds.
  gForceSmallCapacity = true;
  CHECK(makeGamePath(d) == nullptr);
  gForceSmallCapacity = false;

  // Null allocator function pointer must fail safely.
  allocVtable[0x50 / 8] = 0;
  CHECK(makeGamePath(d) == nullptr);
  allocVtable[0x50 / 8] = reinterpret_cast<std::uintptr_t>(&fakeAlloc);

  // Adopt widget, verify renderGauge, shutdown fallback, and vtable restoration.
  alignas(16) std::uint8_t widgetBuf[0x200]{};
  const auto wAddr = reinterpret_cast<std::uintptr_t>(widgetBuf);
  CHECK(gaugeRenderAdopt(wAddr));
  widgetBuf[widget::kShown] = 1;
  const std::uint32_t dirty = widget::kDirtyShape;
  std::memcpy(widgetBuf + widget::kDirty, &dirty, sizeof(dirty));
  gaugeRenderSet({.mph = 55});

  std::uintptr_t adoptedVt = 0;
  std::memcpy(&adoptedVt, widgetBuf, sizeof(adoptedVt));
  CHECK(adoptedVt != origVt);
  auto renderFn = reinterpret_cast<void (SP_MSABI*)(void*, void*)>(
      reinterpret_cast<std::uintptr_t*>(adoptedVt)[31]);
  int dummyNode = 0;
  renderFn(widgetBuf, &dummyNode);
  CHECK(gaugeRenderCount() == 1);

  gOrigRenderCalls = 0;
  gaugeRenderSetShuttingDown(true);
  renderFn(widgetBuf, &dummyNode);
  CHECK(gOrigRenderCalls == 1);
  gaugeRenderSetShuttingDown(false);

  CHECK(gaugeRenderRestore(wAddr));
  std::uintptr_t restoredVt = 0;
  std::memcpy(&restoredVt, widgetBuf, sizeof(restoredVt));
  CHECK(restoredVt == origVt);
}

// ---- MinimapDriver stale-arrow safety test ----

static std::vector<void*> gSetVisibleCalls;
static std::string gLastText;

void SP_MSABI mockSetText(void*, const char* t) { gLastText = t ? t : ""; }
void SP_MSABI mockSetVisible(void* w, std::uint8_t) { gSetVisibleCalls.push_back(w); }
void SP_MSABI mockSetHorizonHidden(void*, std::uint8_t) {}
void SP_MSABI mockSetShowAltimeter(void*, std::uint8_t, std::uint32_t) {}
void SP_MSABI mockInvalidateLayout(void*) {}

void testMinimapDriverStaleArrow() {
  safe_mem::setOps({directRead, directWrite});
  gSetVisibleCalls.clear();
  gLastText.clear();

  alignas(16) std::uint8_t minimapBuf[0x340]{};
  alignas(16) std::uint8_t vpBuf[0x40]{};
  alignas(16) std::uint8_t panelBuf[0x200]{};
  alignas(16) std::uint8_t textBuf[0x200]{};
  alignas(16) std::uint8_t arrowBuf[0x200]{};

  const auto minimapAddr = reinterpret_cast<std::uintptr_t>(minimapBuf);
  const auto vpAddr = reinterpret_cast<std::uintptr_t>(vpBuf);
  const auto panelAddr = reinterpret_cast<std::uintptr_t>(panelBuf);
  const auto textAddr = reinterpret_cast<std::uintptr_t>(textBuf);
  const auto arrowAddr = reinterpret_cast<std::uintptr_t>(arrowBuf);

  std::uintptr_t childList[2] = {textAddr, arrowAddr};
  const auto childListAddr = reinterpret_cast<std::uintptr_t>(childList);
  const std::uint32_t childCount = 2;

  std::memcpy(minimapBuf + minimap::kViewport, &vpAddr, sizeof(vpAddr));
  std::memcpy(minimapBuf + minimap::kAltimeterText, &textAddr, sizeof(textAddr));
  std::memcpy(textBuf + widget::kParent, &panelAddr, sizeof(panelAddr));
  std::memcpy(panelBuf + widget::kChildCount, &childCount, sizeof(childCount));
  std::memcpy(panelBuf + widget::kChildren, &childListAddr, sizeof(childListAddr));
  const std::uint32_t arrowHash = widget::kHashPanArrow;
  std::memcpy(arrowBuf + widget::kNameHash, &arrowHash, sizeof(arrowHash));
  arrowBuf[widget::kFlag153] = 1;
  arrowBuf[widget::kVisible] = 1;

  MinimapDriver driver({&mockSetText, &mockSetVisible, &mockSetHorizonHidden,
                        &mockSetShowAltimeter, &mockInvalidateLayout},
                       nullptr);
  Settings s{};
  driver.beginTick(minimapAddr, 25.4813f, s, 1000);
  CHECK(driver.updateAltimeter(minimapAddr));
  driver.endTick(minimapAddr);
  CHECK(gLastText == "57 mph");
  CHECK(gSetVisibleCalls.size() == 1 && gSetVisibleCalls[0] == arrowBuf);

  // Remove arrow child while keeping panel & text: stale pointer must never be touched.
  childList[1] = 0;
  gSetVisibleCalls.clear();
  arrowBuf[widget::kFlag153] = 77;
  driver.beginTick(minimapAddr, 30.0f, s, 1200);
  CHECK(driver.updateAltimeter(minimapAddr));
  driver.endTick(minimapAddr);
  CHECK(gSetVisibleCalls.empty());
  CHECK(arrowBuf[widget::kFlag153] == 77);
}

// ---- RingHud attach, paint verification, fallback & vtable restore tests ----

alignas(16) static std::uint8_t gRingShapeBuf[0x200]{};
alignas(16) static std::uint8_t gRingNumBuf[0x200]{};
alignas(16) static std::uint8_t gRingUnitBuf[0x200]{};
static int gRingTextAllocIdx = 0;
static std::uint32_t gRingMockPaintCount = 0;
static std::uintptr_t gRestoredWidget = 0;

void* SP_MSABI rhNewShape() { return gRingShapeBuf; }
void* SP_MSABI rhNewText() { return (gRingTextAllocIdx++ == 0) ? gRingNumBuf : gRingUnitBuf; }
std::uint8_t SP_MSABI rhInsertChild(void* panel, void* child, std::uint32_t) {
  auto* p = static_cast<std::uint8_t*>(panel);
  std::uint32_t cap = 0, cnt = 0;
  std::uintptr_t arr = 0;
  std::memcpy(&cap, p + widget::kChildCapacity, sizeof(cap));
  std::memcpy(&cnt, p + widget::kChildCount, sizeof(cnt));
  std::memcpy(&arr, p + widget::kChildren, sizeof(arr));
  if (cnt >= cap || !arr) return 0;
  auto* list = reinterpret_cast<std::uintptr_t*>(arr);
  list[cnt++] = reinterpret_cast<std::uintptr_t>(child);
  std::memcpy(p + widget::kChildCount, &cnt, sizeof(cnt));
  return 1;
}
void SP_MSABI rhMarkDirty(void*, std::uint32_t) {}
void SP_MSABI rhSetVisible(void* w, std::uint8_t v) {
  static_cast<std::uint8_t*>(w)[widget::kVisible] = v;
}
void SP_MSABI rhSetText(void*, const char*) {}
void SP_MSABI rhInvalidateLayout(void*) {}
void* SP_MSABI rhHeapEnter(void* saved, std::uint32_t) {
  if (saved) std::memset(saved, 0, sizeof(std::uintptr_t));
  return nullptr;
}
void SP_MSABI rhHeapLeave(std::uintptr_t) {}
void* SP_MSABI rhHeapAlloc(std::uint64_t, std::uint64_t) { return nullptr; }
bool rhAdopt(std::uintptr_t) { return true; }
bool rhRestore(std::uintptr_t w) {
  gRestoredWidget = w;
  return true;
}
void rhSetLook(const gauge::Look&) {}
std::uint32_t rhPaintCount() { return gRingMockPaintCount; }

void testRingHudLifecycle() {
  safe_mem::setOps({directRead, directWrite});
  std::memset(gRingShapeBuf, 0, sizeof(gRingShapeBuf));
  std::memset(gRingNumBuf, 0, sizeof(gRingNumBuf));
  std::memset(gRingUnitBuf, 0, sizeof(gRingUnitBuf));
  gRingTextAllocIdx = 0;
  gRingMockPaintCount = 0;
  gRestoredWidget = 0;

  alignas(16) std::uint8_t minimapBuf[0x340]{};
  alignas(16) std::uint8_t gameTextBuf[0x200]{};
  alignas(16) std::uint8_t innerBuf[0x200]{};
  alignas(16) std::uint8_t panelBuf[0x200]{};
  std::uintptr_t childList[8]{};

  const auto minimapAddr = reinterpret_cast<std::uintptr_t>(minimapBuf);
  const auto gameTextAddr = reinterpret_cast<std::uintptr_t>(gameTextBuf);
  const auto innerAddr = reinterpret_cast<std::uintptr_t>(innerBuf);
  const auto panelAddr = reinterpret_cast<std::uintptr_t>(panelBuf);
  const auto childListAddr = reinterpret_cast<std::uintptr_t>(childList);
  const std::uint32_t cap = 8, cnt = 1;
  childList[0] = innerAddr;

  std::memcpy(minimapBuf + minimap::kAltimeterText, &gameTextAddr, sizeof(gameTextAddr));
  std::memcpy(gameTextBuf + widget::kParent, &innerAddr, sizeof(innerAddr));
  std::memcpy(innerBuf + widget::kParent, &panelAddr, sizeof(panelAddr));
  std::memcpy(panelBuf + widget::kChildCapacity, &cap, sizeof(cap));
  std::memcpy(panelBuf + widget::kChildCount, &cnt, sizeof(cnt));
  std::memcpy(panelBuf + widget::kChildren, &childListAddr, sizeof(childListAddr));
  panelBuf[widget::kShown] = 1;

  // Give our created widgets non-zero sizes once painted
  const float sz[2] = {100.0f, 50.0f};
  std::memcpy(gRingShapeBuf + widget::kSize, sz, sizeof(sz));
  std::memcpy(gRingNumBuf + widget::kSize, sz, sizeof(sz));
  std::memcpy(gRingUnitBuf + widget::kSize, sz, sizeof(sz));

  RingHud hud({&rhNewShape, &rhNewText, &rhInsertChild, &rhMarkDirty, &rhSetVisible, &rhSetText,
               &rhInvalidateLayout, &rhHeapEnter, &rhHeapLeave, &rhHeapAlloc, &rhAdopt, &rhRestore,
               &rhSetLook, &rhPaintCount},
              nullptr);

  Settings s{};
  // First tick attaches 3 widgets and shows them
  CHECK(hud.tick(minimapAddr, 20.0f, 30.0f, s, 1000));
  CHECK(gRingShapeBuf[widget::kVisible] == 1);

  // Paint completes -> ring stays active
  ++gRingMockPaintCount;
  CHECK(hud.tick(minimapAddr, 22.0f, 30.0f, s, 1100));

  // Simple mode hides ring and returns false so MinimapDriver takes over
  s.simple = true;
  CHECK(!hud.tick(minimapAddr, 22.0f, 30.0f, s, 1200));
  CHECK(gRingShapeBuf[widget::kVisible] == 0);

  // restoreVtables() restores adopted ring shape vtable
  hud.restoreVtables();
  CHECK(gRestoredWidget == reinterpret_cast<std::uintptr_t>(gRingShapeBuf));
}

void testPhoneAppAndRasterizer() {
  CHECK(hasGlyph(u'S') && hasGlyph(u'0') && hasGlyph(u'\u2019'));

  PhoneApp app;
  Settings s{};
  app.open(s);
  CHECK(app.spot() == Spot::mph);
  CHECK(!app.warning());

  app.press(Button::right);
  CHECK(app.spot() == Spot::kmh);
  auto r = app.press(Button::select);
  CHECK(r.changed && app.settings().units == Units::kmh);

  app.press(Button::down);   // popup
  app.press(Button::down);   // simple
  app.press(Button::down);   // rate (instant)
  app.press(Button::right);  // 1 s
  r = app.press(Button::select);
  CHECK(r.changed && app.settings().updateMs == 1000u);
  app.press(Button::left);  // instant
  r = app.press(Button::select);
  CHECK(!r.changed && app.warning() && app.spot() == Spot::keep);

  app.press(Button::right);
  CHECK(app.spot() == Spot::use);
  r = app.press(Button::select);
  CHECK(r.changed && !app.warning() && app.settings().updateMs == 0u);

  // Rasterize 128x128 icon
  std::vector<std::uint8_t> icon;
  phone_raster::renderPhoneIcon(icon, 128);
  CHECK(icon.size() == 128u * 128u * 4u);
  CHECK(icon[3] == 0u);
  const std::size_t centerIdx = (64u * 128u + 64u) * 4u;
  CHECK(icon[centerIdx + 3] == 255u);
  CHECK(icon[centerIdx + 0] > 200u && icon[centerIdx + 1] > 200u && icon[centerIdx + 2] > 200u);

  // Rasterize 512x1024 phone screen: normal, simplified, animated (cached), and battery warning.
  phone_raster::ScreenRenderer renderer;
  std::vector<std::uint8_t> screen;
  app_drawing::View v{
      .settings = app.settings(), .spot = Spot::kmh, .warning = false, .signOut = 1.0f};
  renderer.render(v, screen, PENGVIN_PHONE_SCREEN_WIDTH, PENGVIN_PHONE_SCREEN_HEIGHT);
  CHECK(screen.size() ==
        static_cast<std::size_t>(PENGVIN_PHONE_SCREEN_WIDTH) * PENGVIN_PHONE_SCREEN_HEIGHT * 4u);
  std::size_t nonBgPixels = 0;
  for (std::size_t i = 0; i < screen.size(); i += 4u) {
    if (screen[i] != 0x0Cu || screen[i + 1] != 0x0Au || screen[i + 2] != 0x0Fu) ++nonBgPixels;
  }
  CHECK(nonBgPixels > 50000u);

  // Cached slide animation frame differs from signOut = 1.0
  std::vector<std::uint8_t> screenMid;
  v.signOut = 0.25f;
  renderer.render(v, screenMid, PENGVIN_PHONE_SCREEN_WIDTH, PENGVIN_PHONE_SCREEN_HEIGHT);
  CHECK(screenMid != screen);

  // Simplified mode screen renders differently from full ring screen
  std::vector<std::uint8_t> screenSimple;
  v.settings.simple = true;
  v.signOut = 0.0f;
  renderer.render(v, screenSimple, PENGVIN_PHONE_SCREEN_WIDTH, PENGVIN_PHONE_SCREEN_HEIGHT);
  CHECK(screenSimple != screen);

  // Battery warning dialog dims uniformly with zero 1-px bright seam at rows 55..57 and 966..968
  v.settings.simple = false;
  v.warning = true;
  v.spot = Spot::keep;
  std::vector<std::uint8_t> screenWarn;
  renderer.render(v, screenWarn, PENGVIN_PHONE_SCREEN_WIDTH, PENGVIN_PHONE_SCREEN_HEIGHT);
  CHECK(screenWarn != screen);
  const auto pxR = [&](std::uint32_t x, std::uint32_t y) {
    return screenWarn[(static_cast<std::size_t>(y) * PENGVIN_PHONE_SCREEN_WIDTH + x) * 4u];
  };
  CHECK(pxR(2, 55) == pxR(2, 56) && pxR(2, 56) == pxR(2, 57));
  CHECK(pxR(2, 966) == pxR(2, 967) && pxR(2, 967) == pxR(2, 968));
}

// ---- Mock Host ABI Test via dlopen ----

struct MockHostState {
  std::uintptr_t fakeBase = 0x140000000ull;
  std::map<std::uint32_t, std::vector<std::uint8_t>> originalCode;
  bool failSecondHook = false;
  bool returnNullOriginal = false;
  int detoursInstalled = 0;
  int detoursRemoved = 0;
  int legacyDetoursInstalled = 0;
  int legacyDetoursRemoved = 0;
  std::uint64_t nextHandle = 1;

  struct CfgEntry {
    pengvin_config_id_t id = 0;
    bool bVal = false;
    std::int64_t iVal = 0;
    std::uint32_t cVal = 0;
    pengvin_config_bool_fn bCb = nullptr;
    pengvin_config_int_fn iCb = nullptr;
    pengvin_config_choice_fn cCb = nullptr;
    std::uintptr_t user = 0;
  };
  std::unordered_map<std::string, CfgEntry> cfgByKey;
  std::unordered_map<pengvin_config_id_t, std::string> keyById;
  pengvin_config_id_t nextCfgId = 1;

  pengvin_phone_app_t phoneApp{};
  std::uint32_t phoneId = 0;
  int phoneAddCount = 0;
  int phoneRemoveCount = 0;
  int phoneCloseCount = 0;
  int phonePaintCount = 0;
  std::size_t lastPaintLen = 0;
  std::vector<std::string> logs;
};

static MockHostState* gMock = nullptr;

void mockLog(std::uintptr_t, pengvin_log_level_t, pengvin_utf8_t msg) {
  if (gMock && msg.data) {
    gMock->logs.emplace_back(reinterpret_cast<const char*>(msg.data), msg.len);
  }
}

bool mockHostRead(std::uintptr_t addr, std::uint8_t* out, std::size_t len) {
  if (!gMock || !out) return false;
  if (addr >= gMock->fakeBase) {
    const auto rva = static_cast<std::uint32_t>(addr - gMock->fakeBase);
    const auto it = gMock->originalCode.find(rva);
    if (it != gMock->originalCode.end() && it->second.size() >= len) {
      std::memcpy(out, it->second.data(), len);
      return true;
    }
  }
  return false;
}

bool mockHostWrite(std::uintptr_t, const std::uint8_t*, std::size_t) { return true; }

bool mockHostCallWin64(std::uintptr_t, const std::uint64_t*, std::size_t, std::uint64_t*,
                       std::uint32_t*) {
  return false;
}

bool mockOriginalBytes(std::uintptr_t, std::uintptr_t target, std::uint8_t* out, std::size_t len) {
  return mockHostRead(target, out, len);
}

std::uint32_t mockDetourInstall(std::uintptr_t, const pengvin_detour_desc_t* desc,
                                std::uint64_t* outHandle) {
  if (!gMock || !desc || !outHandle) return PENGVIN_HOOK_INVALID;
  if (gMock->failSecondHook && gMock->detoursInstalled == 1) return PENGVIN_HOOK_BUSY;
  if (desc->out_original) {
    *desc->out_original = gMock->returnNullOriginal ? 0u : (0xDEADBEEF0000ull + gMock->nextHandle);
  }
  *outHandle = gMock->nextHandle++;
  ++gMock->detoursInstalled;
  return PENGVIN_HOOK_OK;
}

std::uint32_t mockDetourRemove(std::uintptr_t, std::uint64_t) {
  if (gMock) ++gMock->detoursRemoved;
  return PENGVIN_HOOK_OK;
}

bool mockLegacyInstall(std::uintptr_t, std::uintptr_t, const std::uint8_t*, std::size_t,
                       std::uintptr_t, std::uintptr_t* outOrig) {
  if (!gMock || !outOrig) return false;
  *outOrig = 0xCAFEBABE0000ull + static_cast<std::uint64_t>(++gMock->legacyDetoursInstalled);
  return true;
}

bool mockLegacyRemove(std::uintptr_t, std::uintptr_t) {
  if (gMock) ++gMock->legacyDetoursRemoved;
  return true;
}

pengvin_config_id_t mockRegBool(std::uintptr_t, pengvin_utf8_t key, pengvin_utf8_t, pengvin_utf8_t,
                                bool def, pengvin_config_bool_fn cb, std::uintptr_t user) {
  const std::string k(reinterpret_cast<const char*>(key.data), key.len);
  const auto id = gMock->nextCfgId++;
  gMock->cfgByKey[k] = {.id = id, .bVal = def, .bCb = cb, .user = user};
  gMock->keyById[id] = k;
  return id;
}

pengvin_config_id_t mockRegInt(std::uintptr_t, pengvin_utf8_t key, pengvin_utf8_t, pengvin_utf8_t,
                               std::int64_t def, std::int64_t, std::int64_t, std::int64_t,
                               pengvin_config_int_fn cb, std::uintptr_t user) {
  const std::string k(reinterpret_cast<const char*>(key.data), key.len);
  const auto id = gMock->nextCfgId++;
  gMock->cfgByKey[k] = {.id = id, .iVal = def, .iCb = cb, .user = user};
  gMock->keyById[id] = k;
  return id;
}

pengvin_config_id_t mockRegChoice(std::uintptr_t, pengvin_utf8_t key, pengvin_utf8_t,
                                  pengvin_utf8_t, const pengvin_utf8_t*, std::size_t,
                                  std::uint32_t def, pengvin_config_choice_fn cb,
                                  std::uintptr_t user) {
  const std::string k(reinterpret_cast<const char*>(key.data), key.len);
  const auto id = gMock->nextCfgId++;
  gMock->cfgByKey[k] = {.id = id, .cVal = def, .cCb = cb, .user = user};
  gMock->keyById[id] = k;
  return id;
}

bool mockGetBool(std::uintptr_t, pengvin_config_id_t id) {
  return gMock->cfgByKey[gMock->keyById[id]].bVal;
}
bool mockSetBool(std::uintptr_t, pengvin_config_id_t id, bool v) {
  gMock->cfgByKey[gMock->keyById[id]].bVal = v;
  return true;
}
std::int64_t mockGetInt(std::uintptr_t, pengvin_config_id_t id) {
  return gMock->cfgByKey[gMock->keyById[id]].iVal;
}
bool mockSetInt(std::uintptr_t, pengvin_config_id_t id, std::int64_t v) {
  gMock->cfgByKey[gMock->keyById[id]].iVal = v;
  return true;
}
std::uint32_t mockGetChoice(std::uintptr_t, pengvin_config_id_t id) {
  return gMock->cfgByKey[gMock->keyById[id]].cVal;
}
bool mockSetChoice(std::uintptr_t, pengvin_config_id_t id, std::uint32_t v) {
  gMock->cfgByKey[gMock->keyById[id]].cVal = v;
  return true;
}

bool mockPhonePrepare(std::uintptr_t) { return true; }
std::uint32_t mockPhoneAdd(std::uintptr_t, const pengvin_phone_app_t* app) {
  if (!gMock || !app || !app->icon || app->icon_width != 128u || app->icon_height != 128u) return 0;
  gMock->phoneApp = *app;
  gMock->phoneId = static_cast<std::uint32_t>(++gMock->phoneAddCount);
  return gMock->phoneId;
}
bool mockPhoneRemove(std::uintptr_t, std::uint32_t id) {
  if (!gMock || id == 0u) return false;
  ++gMock->phoneRemoveCount;
  gMock->phoneId = 0;
  return true;
}
bool mockPhoneClose(std::uintptr_t, std::uint32_t id) {
  if (!gMock || id == 0u) return false;
  ++gMock->phoneCloseCount;
  return true;
}
bool mockPhonePaint(std::uintptr_t, std::uint32_t id, const std::uint8_t* rgba, std::size_t len) {
  if (!gMock || id == 0u || !rgba) return false;
  ++gMock->phonePaintCount;
  gMock->lastPaintLen = len;
  return true;
}

pengvin_host_api_t makeMockHost(MockHostState& st) {
  gMock = &st;
  st.originalCode.clear();
  for (const rva::Fn& f : rva::kAll) {
    st.originalCode[f.rva] = std::vector<std::uint8_t>(f.bytes.begin(), f.bytes.end());
  }
  pengvin_host_api_t host{};
  host.abi_version = PENGVIN_MOD_ABI_VERSION;
  host.size = sizeof(pengvin_host_api_t);
  host.title_base = st.fakeBase;
  host.title_image_size = rva::kMinImageSize + 0x1000u;
  host.title_timestamp = rva::kTitleTimeDateStamp;
  host.log = mockLog;
  host.memory.read = mockHostRead;
  host.memory.write = mockHostWrite;
  host.memory.call_win64 = mockHostCallWin64;
  host.hooks.install_detour = mockLegacyInstall;
  host.hooks.remove_detour = mockLegacyRemove;
  host.detours.install = mockDetourInstall;
  host.detours.remove = mockDetourRemove;
  host.detours_more.original_bytes = mockOriginalBytes;
  host.config.register_bool = mockRegBool;
  host.config.register_int = mockRegInt;
  host.config.register_choice = mockRegChoice;
  host.config.get_bool = mockGetBool;
  host.config.set_bool = mockSetBool;
  host.config.get_int = mockGetInt;
  host.config.set_int = mockSetInt;
  host.config.get_choice = mockGetChoice;
  host.config.set_choice = mockSetChoice;
  host.phone.prepare = mockPhonePrepare;
  host.phone.add = mockPhoneAdd;
  host.phone.remove = mockPhoneRemove;
  host.phone.close = mockPhoneClose;
  host.phone.paint = mockPhonePaint;
  return host;
}

void testDlopenModAbi(const char* soPath) {
  void* handle = dlopen(soPath, RTLD_NOW | RTLD_LOCAL);
  CHECK(handle != nullptr);
  auto entry = reinterpret_cast<pengvin_mod_entry_fn>(dlsym(handle, PENGVIN_MOD_ENTRY_SYMBOL));
  CHECK(entry != nullptr);

  // 1. Wrong build timestamp rejected
  {
    MockHostState st;
    auto host = makeMockHost(st);
    host.title_timestamp = 0x12345678u;
    pengvin_mod_callbacks_t cbs{};
    cbs.size = sizeof(cbs);
    CHECK(!entry(&host, &cbs));
    CHECK(st.detoursInstalled == 0 && st.phoneAddCount == 0);
  }

  // 2. Prologue mismatch rejected
  {
    MockHostState st;
    auto host = makeMockHost(st);
    st.originalCode[rva::kSetText.rva][0] ^= 0xFFu;
    pengvin_mod_callbacks_t cbs{};
    cbs.size = sizeof(cbs);
    CHECK(!entry(&host, &cbs));
    CHECK(st.detoursInstalled == 0 && st.phoneAddCount == 0);
  }

  // 3. Partial hook failure rolls back first hook
  {
    MockHostState st;
    auto host = makeMockHost(st);
    st.failSecondHook = true;
    pengvin_mod_callbacks_t cbs{};
    cbs.size = sizeof(cbs);
    CHECK(!entry(&host, &cbs));
    CHECK(st.detoursInstalled == 1 && st.detoursRemoved == 1);
    CHECK(st.cfgByKey.empty() && st.phoneAddCount == 0);
  }

  // 4. Null out_original returned by detours.install rolls back cleanly
  {
    MockHostState st;
    auto host = makeMockHost(st);
    st.returnNullOriginal = true;
    pengvin_mod_callbacks_t cbs{};
    cbs.size = sizeof(cbs);
    CHECK(!entry(&host, &cbs));
    CHECK(st.detoursInstalled == 1 && st.detoursRemoved == 1);
  }

  // 5. ABI 1.0 host fallback (legacy install_detour + phone disabled, 7 settings)
  {
    MockHostState st;
    auto host = makeMockHost(st);
    host.size = offsetof(pengvin_host_api_t, mod_dir);
    pengvin_mod_callbacks_t cbs{};
    cbs.size = sizeof(cbs);
    CHECK(entry(&host, &cbs));
    CHECK(st.legacyDetoursInstalled == 2 && st.phoneAddCount == 0 && st.cfgByKey.size() == 7u);
    cbs.shutdown(cbs.user);
    CHECK(st.legacyDetoursRemoved == 2);
  }

  // 6. Full ABI 1.7 lifecycle: phone interaction, on-screen Back button, wheel INT32_MIN, shutdown
  {
    MockHostState st;
    auto host = makeMockHost(st);
    pengvin_mod_callbacks_t cbs{};
    cbs.size = sizeof(cbs);
    CHECK(entry(&host, &cbs));
    CHECK(st.detoursInstalled == 2 && st.detoursRemoved == 0);
    CHECK(st.phoneAddCount == 1 && st.phoneId != 0u);
    CHECK(st.cfgByKey.size() == 8u);
    CHECK(cbs.tick != nullptr && cbs.shutdown != nullptr);

    // Open phone app -> paints 512x1024 RGBA
    st.phoneApp.on_opened(st.phoneApp.user);
    CHECK(st.phonePaintCount == 1);
    CHECK(st.lastPaintLen ==
          static_cast<std::size_t>(PENGVIN_PHONE_SCREEN_WIDTH) * PENGVIN_PHONE_SCREEN_HEIGHT * 4u);

    // Wheel with INT32_MIN must not UB/crash
    st.phoneApp.on_wheel(st.phoneApp.user, std::numeric_limits<std::int32_t>::min());
    st.phoneApp.on_wheel(st.phoneApp.user, 6);  // scroll back up to Spot::back

    // Selecting on-screen Back chevron via ACCEPT must explicitly call host->phone.close()
    CHECK(st.phoneApp.on_press(st.phoneApp.user, PENGVIN_PHONE_ACCEPT, false));
    CHECK(st.phoneCloseCount == 1);

    // Re-open, switch to km/h, verify host->config 'units' updates without clobbering other fields
    st.phoneApp.on_opened(st.phoneApp.user);
    CHECK(st.phoneApp.on_press(st.phoneApp.user, PENGVIN_PHONE_RIGHT, false));
    CHECK(st.phoneApp.on_press(st.phoneApp.user, PENGVIN_PHONE_ACCEPT, false));
    CHECK(st.cfgByKey["units"].cVal == 1u);

    // Toggle limit_popup off from Pause menu -> tick animates signOut and repaints phone
    const int paintsBefore = st.phonePaintCount;
    const auto& popupCfg = st.cfgByKey["limit_popup"];
    popupCfg.bCb(popupCfg.user, popupCfg.id, false);
    cbs.tick(cbs.user, 1, 0.05, true);
    CHECK(st.phonePaintCount > paintsBefore);

    // Hardware BACK button returns false to let PengVIn close the app
    CHECK(!st.phoneApp.on_press(st.phoneApp.user, PENGVIN_PHONE_BACK, false));

    // Live toggle phone_app off then back on
    const auto& phoneCfg = st.cfgByKey["phone_app"];
    phoneCfg.bCb(phoneCfg.user, phoneCfg.id, false);
    CHECK(st.phoneRemoveCount == 1);
    phoneCfg.bCb(phoneCfg.user, phoneCfg.id, true);
    CHECK(st.phoneAddCount == 2);

    // Clean shutdown removes both hooks and phone app
    cbs.shutdown(cbs.user);
    CHECK(st.detoursRemoved == 2);
    CHECK(st.phoneRemoveCount == 2);
  }

  dlclose(handle);
}

}  // namespace

int main(int argc, char** argv) {
  testCoreSpeedAndLayout();
  testLimitSignAndGauge();
  testShapePainterStyleCap();
  testCodeMatches();
  testHalfToFloatAndRoadLimit();
  testGaugeRenderHardening();
  testMinimapDriverStaleArrow();
  testRingHudLifecycle();
  testPhoneAppAndRasterizer();
  if (argc >= 2) {
    testDlopenModAbi(argv[1]);
  }
  std::cout << "PASS: " << gChecks << " checks succeeded." << std::endl;
  return 0;
}
