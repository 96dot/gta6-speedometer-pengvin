#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "core/settings.h"
#include "game/safe_mem.h"

struct GameFns {
  void (SP_MSABI* setText)(void* widget, const char* text) = nullptr;
  void (SP_MSABI* setVisible)(void* widget, std::uint8_t visible) = nullptr;
  void (SP_MSABI* setHorizonHidden)(void* viewport, std::uint8_t hidden) = nullptr;
  void (SP_MSABI* setShowAltimeter)(void* flag, std::uint8_t show, std::uint32_t unused) = nullptr;
  void (SP_MSABI* invalidateLayout)(void* widget) = nullptr;
};

// Shows speed in the minimap's altimeter text (Simple mode or fallback when the ring cannot be
// created), restoring the widget's original layout when releasing control.
class MinimapDriver {
 public:
  using LogFn = std::function<void(const std::string&)>;
  MinimapDriver(const GameFns& fns, LogFn log) : fns_(fns), log_(std::move(log)) {}

  void beginTick(std::uintptr_t minimap, std::optional<float> mps, const Settings& settings,
                 std::uint64_t nowMs);
  void endTick(std::uintptr_t minimap);
  bool updateAltimeter(std::uintptr_t minimap);

 private:
  struct MovedWidget {
    std::uintptr_t ptr = 0;
    Placement original;
    Placement applied;
    bool moved = false;
  };
  struct Slot {
    std::uintptr_t minimap = 0;
    std::optional<float> mps;
    std::uint64_t nowMs = 0;
    Margins margins;
    Units units = Units::mph;
    bool raisedFlag = false;
    bool owned = false;
    MovedWidget text;
    MovedWidget panel;
    std::uintptr_t arrow = 0;
    std::uint8_t arrowFlag153 = 0;
    std::uint8_t arrowVisible = 1;
    int shown = -1;
    std::uint64_t textMs = 0;
    int reportIn = 0;
  };

  Slot* slotFor(std::uintptr_t minimap, bool create);
  void bind(Slot& s, std::uintptr_t text);
  bool show(Slot& s);
  void release(Slot& s);
  bool move(MovedWidget& w, const Margins& m, bool outer);
  void restore(MovedWidget& w);
  void report(const char* when, const Slot& s);

  GameFns fns_;
  LogFn log_;
  std::array<Slot, 4> slots_{};
};
