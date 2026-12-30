#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>

#include "core/speed.h"

std::optional<int> postedLimitFromMps(float mps, Units units);

inline float easeOutCubic(float t) noexcept {
  const float rest = 1.0f - std::clamp(t, 0.0f, 1.0f);
  return 1.0f - rest * rest * rest;
}

class LimitSign {
 public:
  static constexpr std::uint64_t kSlideMs = 220;

  void update(std::uint64_t nowMs, int speed, std::optional<int> limit, Units units);

  float out() const { return easeOutCubic(position_); }
  int limit() const { return limit_; }
  bool over() const { return over_; }

 private:
  static constexpr int kNearMph = 5, kNearKmh = 8;
  static constexpr std::uint64_t kHoldMs = 700;
  static constexpr std::uint64_t kNewLimitMs = 300;
  static constexpr std::uint64_t kGapMs = 3000;
  static constexpr std::uint64_t kOverHoldMs = 300;

  int limit_ = 0;
  bool known_ = false;
  int candidate_ = 0;
  std::uint64_t candidateMs_ = 0;
  std::uint64_t wantedMs_ = 0;
  std::uint64_t lastMs_ = 0;
  std::uint64_t overMs_ = 0;
  bool shown_ = false;
  bool over_ = false;
  float position_ = 0;
};
