#pragma once
#include "core/shape_path.h"

namespace gauge {

inline constexpr float kRadius = 51;
inline constexpr float kSignTravel = 66;
inline constexpr float kWidth = 147;
inline constexpr float kHeight = 2 * kRadius;
inline constexpr float kCentreX = kWidth - kRadius;
inline constexpr float kCentreY = kRadius;
inline constexpr float kFullMph = 120;

inline constexpr int kNumberPoints = 40;
inline constexpr int kWideNumberPoints = 32;
inline constexpr int kUnitPoints = 20;
inline constexpr float kNumberRise = 7;
inline constexpr float kUnitDrop = 22;

struct Look {
  float mph = 0;
  int limit = 0;
  float signOut = 0;
  bool over = false;

  bool operator==(const Look&) const = default;
};

Drawing draw(const Look& look);
void paint(ShapePainter& p, const Look& look);
bool looksDifferent(const Look& a, const Look& b);

}  // namespace gauge
