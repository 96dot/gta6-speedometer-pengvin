#pragma once
#include <cstdint>

#include "core/layout.h"
#include "core/speed.h"

// User-configurable speedometer settings (mirrored between Pause -> Settings -> PengVIn -> Mods
// and the in-game Phone app).
struct Settings {
  Margins margins;
  Units units = Units::mph;
  bool limitPopup = true;      // sliding speed-limit sign; pink overspeed bar is always active
  bool simple = false;         // plain text only ("57 mph"), no ring or sign
  std::uint32_t updateMs = 0;  // 0 = instant, 1000 = 1 s, 2000 = 2 s

  bool operator==(const Settings&) const = default;
};
