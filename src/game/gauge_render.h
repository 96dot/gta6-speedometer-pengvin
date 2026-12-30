#pragma once
#include <cstdint>

#include "core/gauge.h"
#include "game/safe_mem.h"

struct RenderFns {
  void (SP_MSABI* widgetRender)(void* widget, void* node) = nullptr;
  std::uint8_t (SP_MSABI* nodeValid)(void* node) = nullptr;
  void (SP_MSABI* reserveBytes)(void* vec, std::uint64_t capacity) = nullptr;
  void (SP_MSABI* growFills)(void* vec, void* same, std::uint64_t count) = nullptr;
  void (SP_MSABI* growStrokes)(void* vec, void* same, std::uint64_t count) = nullptr;
  void (SP_MSABI* setNodePath)(void* node, void* path) = nullptr;
  std::uintptr_t shapeAllocator = 0;
  std::uintptr_t pathVtable = 0;
};

bool gaugeRenderInit(const RenderFns& fns, std::uintptr_t shapeVtable,
                     std::uintptr_t expectedRender) noexcept;

void gaugeRenderSetShuttingDown(bool shuttingDown) noexcept;
bool gaugeRenderAdopt(std::uintptr_t widget) noexcept;
bool gaugeRenderRestore(std::uintptr_t widget) noexcept;
void gaugeRenderSet(const gauge::Look& look);
std::uint32_t gaugeRenderCount() noexcept;
void* makeGamePath(const Drawing& drawing) noexcept;
