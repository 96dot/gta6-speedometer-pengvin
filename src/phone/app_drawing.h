#pragma once
#include <cstdint>

#include "core/shape_path.h"
#include "phone/phone_app.h"

namespace app_drawing {

inline constexpr float kWidth = 864, kHeight = 1536;
inline constexpr float kIconSize = 144;

enum class Piece : std::uint8_t { background, preview, header, units, popup, simple, rate, dialog };

struct View {
  Settings settings;
  Spot spot = Spot::mph;
  bool warning = false;
  float signOut = 0;

  bool operator==(const View&) const = default;
};

Drawing draw(Piece piece, const View& view);
// Draws the Battery Drain dialog card without a full-screen dim backdrop (for callers that dim
// the entire target framebuffer uniformly before compositing).
Drawing drawDialogCard(const View& view);
Drawing drawIcon();

}  // namespace app_drawing
