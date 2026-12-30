#pragma once
#include <cstdint>
#include <optional>
#include <string>

enum class Units : std::uint8_t { mph, kmh };

inline constexpr float kMphPerMps = 2.2369363f;
inline constexpr float kKmhPerMps = 3.6f;

// Metres per second -> whole number to display (0..999).
// Creep below 0.14 m/s and non-finite values show as 0.
int speedFromMps(float metresPerSecond, Units units);

// "mph" or "km/h"
const char* unitText(Units units);

// "57 mph" / "92 km/h"
std::string speedText(int speed, Units units);

// Holds each sampled speed for `everyMs` to support 1s / 2s update rates.
class SpeedSampler {
 public:
  std::optional<float> sample(std::uint64_t nowMs, std::optional<float> mps, std::uint32_t everyMs);
  void reset() {
    held_.reset();
    heldMs_ = 0;
  }

 private:
  std::optional<float> held_;
  std::uint64_t heldMs_ = 0;
};
