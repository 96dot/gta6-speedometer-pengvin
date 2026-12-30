#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "core/gauge.h"
#include "core/limit_sign.h"
#include "core/settings.h"
#include "game/safe_mem.h"

struct RingFns {
  void* (SP_MSABI* newShape)() = nullptr;
  void* (SP_MSABI* newText)() = nullptr;
  std::uint8_t (SP_MSABI* insertChild)(void* panel, void* child, std::uint32_t index) = nullptr;
  void (SP_MSABI* markDirty)(void* widget, std::uint32_t flags) = nullptr;
  void (SP_MSABI* setVisible)(void* widget, std::uint8_t visible) = nullptr;
  void (SP_MSABI* setText)(void* widget, const char* text) = nullptr;
  void (SP_MSABI* invalidateLayout)(void* widget) = nullptr;
  void* (SP_MSABI* heapEnter)(void* saved, std::uint32_t heap) = nullptr;
  void (SP_MSABI* heapLeave)(std::uintptr_t saved) = nullptr;
  void* (SP_MSABI* heapAlloc)(std::uint64_t align, std::uint64_t size) = nullptr;
  bool (*adopt)(std::uintptr_t shape) = nullptr;
  bool (*restore)(std::uintptr_t shape) = nullptr;
  void (*setLook)(const gauge::Look& look) = nullptr;
  std::uint32_t (*paintCount)() = nullptr;
};

class RingHud {
 public:
  using LogFn = std::function<void(const std::string&)>;
  RingHud(const RingFns& fns, LogFn log) : fns_(fns), log_(std::move(log)) {}

  // Returns true when the ring handled (or hid) the speed display; returns false when the
  // caller should fall back to MinimapDriver plain-text display (simple mode or ring failure).
  bool tick(std::uintptr_t minimap, std::optional<float> mps, float limitMps,
            const Settings& settings, std::uint64_t nowMs);
  // Restores original game shape vtables on adopted ring widgets using guarded memory writes only
  // (safe to call during shutdown without invoking Win64 UI functions).
  void restoreVtables();

 private:
  struct Label {
    std::uintptr_t widget = 0;
    std::string text;
    std::int16_t points = 0;
  };
  struct Slot {
    std::uintptr_t minimap = 0;
    std::uintptr_t panel = 0;
    std::uintptr_t ring = 0;
    Label number, unit;
    LimitSign sign;
    Units units = Units::mph;
    gauge::Look look;
    bool shown = false;
    std::uint8_t onScreen = 0;
    bool failed = false;
    bool painted = false;
    std::uint32_t paintsBefore = 0;
    std::uint64_t lastMs = 0;
    std::uint64_t unseenMs = 0;
    std::uint64_t textMs = 0;
    int shownSpeed = -1;
  };

  Slot* slotFor(std::uintptr_t minimap, bool create);
  bool attach(Slot& s, std::uintptr_t panel, std::uintptr_t gameText);
  void bind(Slot& s, std::uintptr_t panel, const std::uintptr_t (&widgets)[3]);
  void place(std::uintptr_t widget, float right, float bottom);
  void setLabel(Label& l, const std::string& text, int points);
  void centre(const Label& l, float right, float bottom);
  void show(Slot& s, bool visible);
  bool working(Slot& s, std::uint64_t nowMs);
  void say(const std::string& line) const {
    if (log_) log_(line);
  }

  RingFns fns_;
  LogFn log_;
  std::array<Slot, 4> slots_{};
};
