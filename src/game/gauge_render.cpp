#include "game/gauge_render.h"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>

#include "game/addresses.h"
#include "game/safe_mem.h"

namespace {

constexpr std::size_t kSlots = 72;
constexpr std::size_t kRenderSlot = 31;
using Vtable = std::array<std::uintptr_t, kSlots + 1>;
using ShapeRenderFn = void (SP_MSABI*)(void* widget, void* node);
using AllocFn = void* (SP_MSABI*)(std::uintptr_t allocator, std::uint64_t size, void* arg);

RenderFns gFns{};
Vtable gVtable{};
std::uintptr_t gOrigShapeVtable = 0;
ShapeRenderFn gOrigShapeRender = nullptr;
std::mutex gLookMutex;
gauge::Look gLook{};
std::atomic<std::uint32_t> gRepaints{0};
std::atomic<bool> gShuttingDown{false};

struct Vec {
  std::uint8_t* data;
  std::uint64_t size;
  std::uint64_t capacity;
};

struct GameFill {
  std::uint32_t argb;
  std::uint32_t pad;
  void* gradient;
};

struct GameStroke {
  float width;
  float unit;
  std::uint32_t capsAndJoins;  // 0 = round
  float miter;
  std::uint32_t argb;
  std::uint32_t pad;
  void* gradient;
  void* dashes;
};

struct GamePath {
  std::uintptr_t vtable;
  std::int32_t refs;
  std::uint32_t pad0;
  std::uint32_t state;  // 5 = path closed
  std::uint32_t pad1;
  Vec fills;
  Vec strokes;
  Vec* commands;
  std::uint32_t pad2;
  float start[2];
  float last[2];
  std::uint32_t pad3;
  Vec commandStorage;
};

static_assert(sizeof(GameFill) == 0x10 && sizeof(GameStroke) == 0x28 && sizeof(GamePath) == 0x80);
static_assert(offsetof(GamePath, fills) == 0x18 && offsetof(GamePath, strokes) == 0x30 &&
              offsetof(GamePath, commands) == 0x48 && offsetof(GamePath, commandStorage) == 0x68);

bool renderBase(void* widget, void* node) noexcept {
  if (!widget || !node || !gFns.widgetRender || !gFns.nodeValid) return false;
  gFns.widgetRender(widget, node);
  const auto addr = reinterpret_cast<std::uintptr_t>(widget);
  std::uint32_t dirty = 0;
  std::uint8_t shown = 0;
  if (!readAt(addr + widget::kDirty, dirty) || !readAt(addr + widget::kShown, shown)) return false;
  return shown == 1 && (dirty & widget::kDirtyShape) != 0 && gFns.nodeValid(node) != 0;
}

bool paint(void* node, const Drawing& drawing) noexcept {
  if (!gFns.setNodePath) return false;
  void* path = makeGamePath(drawing);
  if (!path) return false;
  gFns.setNodePath(node, nullptr);
  gFns.setNodePath(node, path);
  return true;
}

void SP_MSABI renderGauge(void* widget, void* node) noexcept {
  if (gShuttingDown.load(std::memory_order_acquire)) {
    if (gOrigShapeRender) gOrigShapeRender(widget, node);
    return;
  }
  try {
    if (!renderBase(widget, node)) return;
    gauge::Look look;
    {
      std::lock_guard lock(gLookMutex);
      look = gLook;
    }
    if (paint(node, gauge::draw(look))) {
      gRepaints.fetch_add(1, std::memory_order_relaxed);
    }
  } catch (...) {
  }
}

bool copyVtable(Vtable& to, std::uintptr_t from, std::uintptr_t expectedRender) noexcept {
  if (from < 8 || expectedRender == 0) return false;
  return safeRead(from - 8, to.data(), sizeof(to)) && to[1 + kRenderSlot] == expectedRender;
}

}  // namespace

bool gaugeRenderInit(const RenderFns& fns, std::uintptr_t shapeVtable,
                     std::uintptr_t expectedRender) noexcept {
  if (!fns.widgetRender || !fns.nodeValid || !fns.reserveBytes || !fns.growFills ||
      !fns.growStrokes || !fns.setNodePath || !fns.shapeAllocator || !fns.pathVtable) {
    return false;
  }
  Vtable next{};
  if (!copyVtable(next, shapeVtable, expectedRender)) return false;
  gFns = fns;
  gVtable = next;
  gOrigShapeVtable = shapeVtable;
  gOrigShapeRender = reinterpret_cast<ShapeRenderFn>(expectedRender);
  gVtable[1 + kRenderSlot] = reinterpret_cast<std::uintptr_t>(&renderGauge);
  {
    std::lock_guard lock(gLookMutex);
    gLook = {};
  }
  gShuttingDown.store(false, std::memory_order_release);
  gRepaints.store(0, std::memory_order_relaxed);
  return true;
}

void gaugeRenderSetShuttingDown(bool shuttingDown) noexcept {
  gShuttingDown.store(shuttingDown, std::memory_order_release);
}

bool gaugeRenderAdopt(std::uintptr_t widget) noexcept {
  if (!gOrigShapeRender) return false;
  return writeAt(widget, reinterpret_cast<std::uintptr_t>(gVtable.data() + 1));
}

bool gaugeRenderRestore(std::uintptr_t widget) noexcept {
  if (!gOrigShapeVtable || !widget) return false;
  std::uintptr_t cur = 0;
  const std::uintptr_t ours = reinterpret_cast<std::uintptr_t>(gVtable.data() + 1);
  if (!readAt(widget, cur) || cur != ours) return false;
  return writeAt(widget, gOrigShapeVtable);
}

void gaugeRenderSet(const gauge::Look& look) {
  std::lock_guard lock(gLookMutex);
  gLook = look;
}

std::uint32_t gaugeRenderCount() noexcept { return gRepaints.load(std::memory_order_relaxed); }

void* makeGamePath(const Drawing& d) noexcept {
  std::uintptr_t allocator = 0, vtable = 0, alloc = 0;
  if (d.bytes.empty() || !gFns.reserveBytes || !gFns.growFills || !gFns.growStrokes ||
      !readAt(gFns.shapeAllocator, allocator) || !allocator || !readAt(allocator, vtable) ||
      !vtable || !readAt(vtable + 0x50, alloc) || !alloc) {
    return nullptr;
  }

  auto* p = static_cast<GamePath*>(
      reinterpret_cast<AllocFn>(alloc)(allocator, sizeof(GamePath), nullptr));
  if (!p) return nullptr;
  *p = GamePath{};
  p->vtable = gFns.pathVtable;
  p->refs = 1;
  p->commands = &p->commandStorage;

  if (!d.fills.empty()) {
    gFns.growFills(&p->fills, &p->fills, d.fills.size());
    if (!p->fills.data || p->fills.capacity < d.fills.size()) return nullptr;
    for (std::size_t i = 0; i < d.fills.size(); ++i) {
      reinterpret_cast<GameFill*>(p->fills.data)[i] = {d.fills[i], 0, nullptr};
    }
  }

  if (!d.strokes.empty()) {
    gFns.growStrokes(&p->strokes, &p->strokes, d.strokes.size());
    if (!p->strokes.data || p->strokes.capacity < d.strokes.size()) return nullptr;
    for (std::size_t i = 0; i < d.strokes.size(); ++i) {
      reinterpret_cast<GameStroke*>(p->strokes.data)[i] = {
          d.strokes[i].width, 0.05f, 0, 3.0f, d.strokes[i].argb, 0, nullptr, nullptr};
    }
  }

  gFns.reserveBytes(&p->commandStorage, d.bytes.size());
  if (!p->commandStorage.data || p->commandStorage.capacity < d.bytes.size()) return nullptr;
  std::memcpy(p->commandStorage.data, d.bytes.data(), d.bytes.size());
  p->commandStorage.size = d.bytes.size();
  p->state = 5;
  return p;
}
