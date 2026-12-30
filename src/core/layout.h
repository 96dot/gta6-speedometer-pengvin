#pragma once
#include <cstdint>

struct Placement {
  float left = 0;
  float top = 0;
  float right = 0;
  float bottom = 0;
  std::uint32_t hAlign = 0;

  bool operator==(const Placement&) const = default;
};

inline constexpr std::uint32_t kAlignLeft = 0;
inline constexpr std::uint32_t kAlignRight = 2;
inline constexpr std::uint32_t kAlignBottom = 2;

// Negative values keep the game's default margin.
struct Margins {
  int right = -1;
  int bottom = -1;

  bool operator==(const Margins&) const = default;
};

Placement toBottomRight(const Placement& original, const Margins& m, bool outer);
