#pragma once
#include <cstdint>
#include <vector>

#include "core/shape_path.h"
#include "phone/app_drawing.h"

namespace phone_raster {

// Rasterizes a packed `Drawing` onto an RGBA8 buffer (width * height * 4 bytes, top row first).
// Drawing coordinates (twips = UI units * 20) map to pixels as:
//   px = offsetX + (twipsX / 20.0f) * scale
//   py = offsetY + (twipsY / 20.0f) * scale
void rasterizeDrawing(const Drawing& drawing, std::uint8_t* rgba, std::uint32_t width,
                      std::uint32_t height, float offsetX, float offsetY, float scale);

// Stateful renderer that reuses scratch buffers and caches static UI cards across frames so
// `signOut` slide animations only re-rasterize the minimap preview.
class ScreenRenderer {
 public:
  void render(const app_drawing::View& view, std::vector<std::uint8_t>& outRgba,
              std::uint32_t width, std::uint32_t height);
  void reset();

 private:
  struct CacheKey {
    Settings settings;
    Spot spot = Spot::mph;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool operator==(const CacheKey&) const = default;
  };

  void rasterize(const Drawing& drawing, std::uint8_t* rgba, std::uint32_t width,
                 std::uint32_t height, float offsetX, float offsetY, float scale);

  bool hasCache_ = false;
  CacheKey cacheKey_{};
  std::vector<std::uint8_t> cachedFg_;
  std::vector<float> covScratch_;
  std::vector<float> minD2Scratch_;
};

// Convenience wrapper for rendering a single frame into `outRgba`.
void renderPhoneScreen(const app_drawing::View& view, std::vector<std::uint8_t>& outRgba,
                       std::uint32_t width, std::uint32_t height);

// Renders the Speedometer app home-screen tile icon into a packed RGBA8 buffer (size x size).
void renderPhoneIcon(std::vector<std::uint8_t>& outRgba, std::uint32_t size);

}  // namespace phone_raster
