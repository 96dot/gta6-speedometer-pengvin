#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

// Shared packed path bytecode constants (used by both ShapePainter and phone_raster).
namespace shape_path {
inline constexpr float kTwips = 20.0f;
inline constexpr std::uint8_t kNewLayer = 0;
inline constexpr std::uint8_t kNewPath = 1;
inline constexpr std::uint8_t kMove = 2;
inline constexpr std::uint8_t kLine = 3;
inline constexpr std::uint8_t kQuad = 4;
inline constexpr std::uint8_t kEndPath = 6;
}  // namespace shape_path

// Vector drawing in the title UI's packed path format: layers painted in order, each holding
// a fill and/or stroke. Input is in UI units; packed coordinates are twentieths of a unit (twips).
struct Drawing {
  struct Stroke {
    float width = 0;  // twips
    std::uint32_t argb = 0;
    bool operator==(const Stroke&) const = default;
  };
  std::vector<std::uint32_t> fills;
  std::vector<Stroke> strokes;
  std::vector<std::uint8_t> bytes;

  bool operator==(const Drawing&) const = default;
};

class ShapePainter {
 public:
  // Single-byte style index encoding supports 1..63 (shifted left by 2).
  static constexpr std::size_t kMaxStyles = 63;

  void place(float x, float y, float scale) {
    originX_ = x;
    originY_ = y;
    scale_ = scale;
  }

  // Starts a new layer over everything drawn so far. Colours are ARGB; 0 = none.
  void layer(std::uint32_t fillArgb, std::uint32_t strokeArgb = 0, float strokeWidth = 0);

  void move(float x, float y);
  void line(float x, float y);
  void quad(float cx, float cy, float x, float y);
  void cubic(float ax, float ay, float bx, float by, float x, float y);
  void arc(float cx, float cy, float rx, float ry, float fromDeg, float toDeg);
  void circle(float cx, float cy, float r) {
    move(cx + r, cy);
    arc(cx, cy, r, r, 0, 360);
  }
  void roundedRect(float x, float y, float w, float h, float r);
  void text(std::string_view s, float centreX, float top, float height, float gap);

  Drawing finish();

 private:
  void endPath();
  void op(std::uint8_t code);
  void coords(float x, float y);

  Drawing d_;
  std::uint8_t style_[3]{};
  bool filled_ = false;
  bool newLayer_ = false;
  bool open_ = false;
  bool layerDropped_ = false;
  float originX_ = 0, originY_ = 0, scale_ = 1;
  float startX_ = 0, startY_ = 0, x_ = 0, y_ = 0;
};
