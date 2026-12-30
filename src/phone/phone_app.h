#pragma once
#include <cstdint>

#include "core/settings.h"

enum class Button : std::uint8_t { up, down, left, right, select, back };

enum class Spot : std::uint8_t {
  back, mph, kmh, popup, simple, instant, oneSecond, twoSeconds,
  keep, use
};

class PhoneApp {
 public:
  void open(const Settings& now);
  void sync(const Settings& now);

  struct Result {
    bool changed = false;
    bool leave = false;
  };
  Result press(Button b);

  const Settings& settings() const { return settings_; }
  Spot spot() const { return spot_; }
  bool warning() const { return warning_; }
  bool popupUsable() const { return !settings_.simple; }

 private:
  void move(int rows, int columns);
  Result select();
  Spot rateSpot() const;

  Settings settings_;
  Spot spot_ = Spot::mph;
  bool warning_ = false;
};
