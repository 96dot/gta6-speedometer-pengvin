#include "phone/rasterizer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <vector>

namespace phone_raster {
namespace {

using shape_path::kEndPath;
using shape_path::kLine;
using shape_path::kMove;
using shape_path::kNewLayer;
using shape_path::kNewPath;
using shape_path::kQuad;
using shape_path::kTwips;

constexpr std::uint32_t kMaxDim = 4096u;

struct Pt {
  float x = 0;
  float y = 0;
};

struct Edge {
  float x0, y0, x1, y1;
  int dir;  // +1 downward, -1 upward
};

struct Seg {
  float x0, y0, x1, y1;
};

struct LayerGeom {
  std::uint32_t fillArgb = 0;
  std::uint32_t strokeArgb = 0;
  float strokeWidthPx = 0;
  std::vector<std::vector<Pt>> subpaths;
};

inline bool readFloats(const std::vector<std::uint8_t>& bytes, std::size_t& pos, float* out,
                       std::size_t count) {
  const std::size_t need = count * sizeof(float);
  if (pos > bytes.size() || bytes.size() - pos < need) return false;
  std::memcpy(out, bytes.data() + pos, need);
  pos += need;
  for (std::size_t i = 0; i < count; ++i) {
    if (!std::isfinite(out[i])) return false;
  }
  return true;
}

void flattenQuad(std::vector<Pt>& pts, float x0, float y0, float cx, float cy, float x1, float y1,
                 int depth) {
  const float mx = (x0 + x1) * 0.5f;
  const float my = (y0 + y1) * 0.5f;
  const float dx = cx - mx;
  const float dy = cy - my;
  if (depth >= 7 || (dx * dx + dy * dy) <= 0.04f) {
    pts.push_back({x1, y1});
    return;
  }
  const float ax = (x0 + cx) * 0.5f;
  const float ay = (y0 + cy) * 0.5f;
  const float bx = (cx + x1) * 0.5f;
  const float by = (cy + y1) * 0.5f;
  const float qx = (ax + bx) * 0.5f;
  const float qy = (ay + by) * 0.5f;
  flattenQuad(pts, x0, y0, ax, ay, qx, qy, depth + 1);
  flattenQuad(pts, qx, qy, bx, by, x1, y1, depth + 1);
}

inline void blendPixel(std::uint8_t* dst, std::uint8_t sr, std::uint8_t sg, std::uint8_t sb,
                       float sa) {
  if (sa <= 0.0f) return;
  if (sa >= 0.999f) {
    dst[0] = sr;
    dst[1] = sg;
    dst[2] = sb;
    dst[3] = 255;
    return;
  }
  const float da = static_cast<float>(dst[3]) / 255.0f;
  const float invSa = 1.0f - sa;
  const float outA = sa + da * invSa;
  if (outA <= 1e-6f) {
    dst[0] = dst[1] = dst[2] = dst[3] = 0;
    return;
  }
  const float kDst = da * invSa;
  const float invOutA = 1.0f / outA;
  const auto ch = [&](std::uint8_t s, std::uint8_t d) -> std::uint8_t {
    const float v = (static_cast<float>(s) * sa + static_cast<float>(d) * kDst) * invOutA;
    return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L));
  };
  dst[0] = ch(sr, dst[0]);
  dst[1] = ch(sg, dst[1]);
  dst[2] = ch(sb, dst[2]);
  dst[3] = static_cast<std::uint8_t>(std::clamp(std::lround(outA * 255.0f), 0L, 255L));
}

void fillLayer(const LayerGeom& layer, std::uint8_t* rgba, std::uint32_t width,
               std::uint32_t height, std::vector<float>& cov) {
  const std::uint8_t fa = static_cast<std::uint8_t>((layer.fillArgb >> 24) & 0xFFu);
  if (fa == 0 || layer.subpaths.empty()) return;
  const std::uint8_t fr = static_cast<std::uint8_t>((layer.fillArgb >> 16) & 0xFFu);
  const std::uint8_t fg = static_cast<std::uint8_t>((layer.fillArgb >> 8) & 0xFFu);
  const std::uint8_t fb = static_cast<std::uint8_t>(layer.fillArgb & 0xFFu);
  const float baseAlpha = static_cast<float>(fa) / 255.0f;

  std::vector<Edge> edges;
  float minY = std::numeric_limits<float>::max();
  float maxY = std::numeric_limits<float>::lowest();
  float minX = std::numeric_limits<float>::max();
  float maxX = std::numeric_limits<float>::lowest();

  for (const auto& sp : layer.subpaths) {
    if (sp.size() < 2) continue;
    const std::size_t n = sp.size();
    for (std::size_t i = 0; i < n; ++i) {
      const Pt a = sp[i];
      const Pt b = sp[(i + 1) % n];
      if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y))
        continue;
      if (std::abs(a.y - b.y) < 1e-6f) continue;
      Edge e{};
      if (a.y < b.y) {
        e = {a.x, a.y, b.x, b.y, +1};
      } else {
        e = {b.x, b.y, a.x, a.y, -1};
      }
      edges.push_back(e);
      minY = std::min(minY, e.y0);
      maxY = std::max(maxY, e.y1);
      minX = std::min({minX, e.x0, e.x1});
      maxX = std::max({maxX, e.x0, e.x1});
    }
  }
  if (edges.empty()) return;

  const float wf = static_cast<float>(width);
  const float hf = static_cast<float>(height);
  const int y0 = static_cast<int>(std::floor(std::clamp(minY, 0.0f, hf)));
  const int y1 =
      std::min(static_cast<int>(height) - 1, static_cast<int>(std::ceil(std::clamp(maxY, 0.0f, hf))));
  const int x0 = static_cast<int>(std::floor(std::clamp(minX, 0.0f, wf)));
  const int x1 =
      std::min(static_cast<int>(width) - 1, static_cast<int>(std::ceil(std::clamp(maxX, 0.0f, wf))));
  if (y0 > y1 || x0 > x1) return;

  constexpr int kSubY = 4;
  constexpr float kInvSubY = 1.0f / static_cast<float>(kSubY);
  const std::size_t rowW = static_cast<std::size_t>(x1 - x0 + 1);
  cov.resize(rowW);

  struct Cross {
    float x;
    int dir;
  };
  std::vector<Cross> crossings;
  crossings.reserve(64);

  for (int y = y0; y <= y1; ++y) {
    std::fill(cov.begin(), cov.end(), 0.0f);
    for (int s = 0; s < kSubY; ++s) {
      const float sy = static_cast<float>(y) + (static_cast<float>(s) + 0.5f) * kInvSubY;
      crossings.clear();
      for (const Edge& e : edges) {
        if (sy >= e.y0 && sy < e.y1) {
          const float t = (sy - e.y0) / (e.y1 - e.y0);
          crossings.push_back({e.x0 + t * (e.x1 - e.x0), e.dir});
        }
      }
      if (crossings.size() < 2) continue;
      std::sort(crossings.begin(), crossings.end(),
                [](const Cross& a, const Cross& b) { return a.x < b.x; });

      int winding = 0;
      float spanStart = 0.0f;
      for (const Cross& c : crossings) {
        const int prev = winding;
        winding += c.dir;
        if (prev == 0 && winding != 0) {
          spanStart = c.x;
        } else if (prev != 0 && winding == 0) {
          const float a = std::max(spanStart, static_cast<float>(x0));
          const float b = std::min(c.x, static_cast<float>(x1 + 1));
          if (b <= a) continue;
          const int ia = static_cast<int>(std::floor(a));
          const int ib = static_cast<int>(std::floor(b - 1e-6f));
          for (int px = ia; px <= ib; ++px) {
            if (px < x0 || px > x1) continue;
            const float segA = std::max(a, static_cast<float>(px));
            const float segB = std::min(b, static_cast<float>(px + 1));
            cov[static_cast<std::size_t>(px - x0)] += (segB - segA) * kInvSubY;
          }
        }
      }
    }

    std::uint8_t* rowPtr = rgba + static_cast<std::size_t>(y) * width * 4u;
    for (int px = x0; px <= x1; ++px) {
      const float c = cov[static_cast<std::size_t>(px - x0)];
      if (c > 0.0f) {
        blendPixel(rowPtr + static_cast<std::size_t>(px) * 4u, fr, fg, fb,
                   std::min(c, 1.0f) * baseAlpha);
      }
    }
  }
}

void strokeLayer(const LayerGeom& layer, std::uint8_t* rgba, std::uint32_t width,
                 std::uint32_t height, std::vector<float>& minD2) {
  const std::uint8_t sa = static_cast<std::uint8_t>((layer.strokeArgb >> 24) & 0xFFu);
  if (sa == 0 || !std::isfinite(layer.strokeWidthPx) || layer.strokeWidthPx <= 0.0f ||
      layer.subpaths.empty()) {
    return;
  }
  const std::uint8_t sr = static_cast<std::uint8_t>((layer.strokeArgb >> 16) & 0xFFu);
  const std::uint8_t sg = static_cast<std::uint8_t>((layer.strokeArgb >> 8) & 0xFFu);
  const std::uint8_t sb = static_cast<std::uint8_t>(layer.strokeArgb & 0xFFu);
  const float baseAlpha = static_cast<float>(sa) / 255.0f;

  const float hw = layer.strokeWidthPx * 0.5f;
  const float pad = hw + 1.0f;

  std::vector<Seg> segs;
  float minX = std::numeric_limits<float>::max();
  float maxX = std::numeric_limits<float>::lowest();
  float minY = std::numeric_limits<float>::max();
  float maxY = std::numeric_limits<float>::lowest();

  for (const auto& sp : layer.subpaths) {
    if (sp.empty()) continue;
    if (sp.size() == 1) {
      if (!std::isfinite(sp[0].x) || !std::isfinite(sp[0].y)) continue;
      segs.push_back({sp[0].x, sp[0].y, sp[0].x, sp[0].y});
      minX = std::min(minX, sp[0].x);
      maxX = std::max(maxX, sp[0].x);
      minY = std::min(minY, sp[0].y);
      maxY = std::max(maxY, sp[0].y);
      continue;
    }
    for (std::size_t i = 0; i + 1 < sp.size(); ++i) {
      const Pt a = sp[i];
      const Pt b = sp[i + 1];
      if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(b.x) || !std::isfinite(b.y))
        continue;
      segs.push_back({a.x, a.y, b.x, b.y});
      minX = std::min({minX, a.x, b.x});
      maxX = std::max({maxX, a.x, b.x});
      minY = std::min({minY, a.y, b.y});
      maxY = std::max({maxY, a.y, b.y});
    }
  }
  if (segs.empty()) return;

  const float wf = static_cast<float>(width);
  const float hf = static_cast<float>(height);
  const int bx0 = static_cast<int>(std::floor(std::clamp(minX - pad, 0.0f, wf)));
  const int bx1 = std::min(static_cast<int>(width) - 1,
                           static_cast<int>(std::ceil(std::clamp(maxX + pad, 0.0f, wf))));
  const int by0 = static_cast<int>(std::floor(std::clamp(minY - pad, 0.0f, hf)));
  const int by1 = std::min(static_cast<int>(height) - 1,
                           static_cast<int>(std::ceil(std::clamp(maxY + pad, 0.0f, hf))));
  if (bx0 > bx1 || by0 > by1) return;

  const std::size_t bw = static_cast<std::size_t>(bx1 - bx0 + 1);
  const std::size_t bh = static_cast<std::size_t>(by1 - by0 + 1);
  const float maxD2 = (hw + 0.6f) * (hw + 0.6f);
  minD2.assign(bw * bh, maxD2 + 1.0f);

  for (const Seg& s : segs) {
    const int sx0 = std::max(bx0, static_cast<int>(std::floor(std::min(s.x0, s.x1) - pad)));
    const int sx1 = std::min(bx1, static_cast<int>(std::ceil(std::max(s.x0, s.x1) + pad)));
    const int sy0 = std::max(by0, static_cast<int>(std::floor(std::min(s.y0, s.y1) - pad)));
    const int sy1 = std::min(by1, static_cast<int>(std::ceil(std::max(s.y0, s.y1) + pad)));
    const float vx = s.x1 - s.x0;
    const float vy = s.y1 - s.y0;
    const float len2 = vx * vx + vy * vy;

    for (int y = sy0; y <= sy1; ++y) {
      const float py = static_cast<float>(y) + 0.5f;
      const std::size_t rowOff = static_cast<std::size_t>(y - by0) * bw;
      for (int x = sx0; x <= sx1; ++x) {
        const float px = static_cast<float>(x) + 0.5f;
        const float wx = px - s.x0;
        const float wy = py - s.y0;
        float t = 0.0f;
        if (len2 > 1e-8f) {
          t = std::clamp((wx * vx + wy * vy) / len2, 0.0f, 1.0f);
        }
        const float dx = wx - t * vx;
        const float dy = wy - t * vy;
        const float d2 = dx * dx + dy * dy;
        float& cell = minD2[rowOff + static_cast<std::size_t>(x - bx0)];
        if (d2 < cell) cell = d2;
      }
    }
  }

  for (int y = by0; y <= by1; ++y) {
    const std::size_t rowOff = static_cast<std::size_t>(y - by0) * bw;
    std::uint8_t* rowPtr = rgba + static_cast<std::size_t>(y) * width * 4u;
    for (int x = bx0; x <= bx1; ++x) {
      const float d2 = minD2[rowOff + static_cast<std::size_t>(x - bx0)];
      if (d2 <= maxD2) {
        const float cov = std::clamp(hw + 0.5f - std::sqrt(d2), 0.0f, 1.0f);
        if (cov > 0.0f) {
          blendPixel(rowPtr + static_cast<std::size_t>(x) * 4u, sr, sg, sb, cov * baseAlpha);
        }
      }
    }
  }
}

void compositeOver(std::uint8_t* dst, const std::uint8_t* fg, std::size_t bytes) {
  for (std::size_t i = 0; i < bytes; i += 4u) {
    const std::uint8_t a = fg[i + 3];
    if (a == 0u) continue;
    if (a == 255u) {
      dst[i + 0] = fg[i + 0];
      dst[i + 1] = fg[i + 1];
      dst[i + 2] = fg[i + 2];
      dst[i + 3] = 255u;
    } else {
      blendPixel(dst + i, fg[i + 0], fg[i + 1], fg[i + 2], static_cast<float>(a) / 255.0f);
    }
  }
}

void rasterizeImpl(const Drawing& drawing, std::uint8_t* rgba, std::uint32_t width,
                   std::uint32_t height, float offsetX, float offsetY, float scale,
                   std::vector<float>& covScratch, std::vector<float>& minD2Scratch) {
  if (!rgba || width == 0 || height == 0 || width > kMaxDim || height > kMaxDim ||
      !std::isfinite(offsetX) || !std::isfinite(offsetY) || !std::isfinite(scale) ||
      scale <= 0.0f || drawing.bytes.empty()) {
    return;
  }

  std::vector<LayerGeom> layers;
  LayerGeom current{};
  bool hasLayer = false;
  std::vector<Pt> subpath;
  bool inPath = false;

  const auto flushSubpath = [&] {
    if (inPath && !subpath.empty()) {
      current.subpaths.push_back(std::move(subpath));
    }
    subpath.clear();
    inPath = false;
  };
  const auto flushLayer = [&] {
    flushSubpath();
    if (hasLayer && !current.subpaths.empty()) {
      layers.push_back(std::move(current));
    }
    current = {};
    hasLayer = false;
  };

  const auto mapX = [&](float tx) { return offsetX + (tx / kTwips) * scale; };
  const auto mapY = [&](float ty) { return offsetY + (ty / kTwips) * scale; };

  std::size_t pos = 0;
  const auto& b = drawing.bytes;
  while (pos < b.size()) {
    const std::uint8_t op = b[pos++];
    if (op == kNewLayer) {
      flushLayer();
      hasLayer = true;
    } else if (op == kNewPath) {
      flushSubpath();
      if (pos + 3 > b.size()) break;
      const std::size_t fillIdx = static_cast<std::size_t>(b[pos] >> 2);
      const std::size_t strokeIdx = static_cast<std::size_t>(b[pos + 2] >> 2);
      pos += 3;
      const std::uint32_t nextFill =
          (fillIdx > 0 && fillIdx <= drawing.fills.size()) ? drawing.fills[fillIdx - 1] : 0u;
      std::uint32_t nextStroke = 0u;
      float nextStrokeW = 0.0f;
      if (strokeIdx > 0 && strokeIdx <= drawing.strokes.size()) {
        const auto& st = drawing.strokes[strokeIdx - 1];
        nextStroke = st.argb;
        nextStrokeW = (st.width / kTwips) * scale;
      }
      if (hasLayer && !current.subpaths.empty() &&
          (current.fillArgb != nextFill || current.strokeArgb != nextStroke ||
           current.strokeWidthPx != nextStrokeW)) {
        flushLayer();
      }
      hasLayer = true;
      current.fillArgb = nextFill;
      current.strokeArgb = nextStroke;
      current.strokeWidthPx = nextStrokeW;
      inPath = true;
    } else if (op == kMove) {
      float v[2];
      if (!readFloats(b, pos, v, 2)) break;
      if (!subpath.empty()) {
        current.subpaths.push_back(std::move(subpath));
        subpath.clear();
      }
      subpath.push_back({mapX(v[0]), mapY(v[1])});
    } else if (op == kLine) {
      float v[2];
      if (!readFloats(b, pos, v, 2)) break;
      subpath.push_back({mapX(v[0]), mapY(v[1])});
    } else if (op == kQuad) {
      float v[4];
      if (!readFloats(b, pos, v, 4)) break;
      const Pt start = subpath.empty() ? Pt{mapX(v[0]), mapY(v[1])} : subpath.back();
      flattenQuad(subpath, start.x, start.y, mapX(v[0]), mapY(v[1]), mapX(v[2]), mapY(v[3]), 0);
    } else if (op == kEndPath) {
      flushSubpath();
    } else {
      break;
    }
  }
  flushLayer();

  for (const LayerGeom& layer : layers) {
    if (layer.fillArgb != 0) fillLayer(layer, rgba, width, height, covScratch);
    if (layer.strokeArgb != 0 && layer.strokeWidthPx > 0.0f) {
      strokeLayer(layer, rgba, width, height, minD2Scratch);
    }
  }
}

}  // namespace

void rasterizeDrawing(const Drawing& drawing, std::uint8_t* rgba, std::uint32_t width,
                      std::uint32_t height, float offsetX, float offsetY, float scale) {
  std::vector<float> covScratch;
  std::vector<float> minD2Scratch;
  rasterizeImpl(drawing, rgba, width, height, offsetX, offsetY, scale, covScratch, minD2Scratch);
}

void ScreenRenderer::reset() {
  hasCache_ = false;
  cacheKey_ = {};
  cachedFg_.clear();
}

void ScreenRenderer::rasterize(const Drawing& drawing, std::uint8_t* rgba, std::uint32_t width,
                               std::uint32_t height, float offsetX, float offsetY, float scale) {
  rasterizeImpl(drawing, rgba, width, height, offsetX, offsetY, scale, covScratch_, minD2Scratch_);
}

void ScreenRenderer::render(const app_drawing::View& view, std::vector<std::uint8_t>& outRgba,
                            std::uint32_t width, std::uint32_t height) {
  if (width == 0 || height == 0 || width > kMaxDim || height > kMaxDim) return;
  const std::size_t bytes = static_cast<std::size_t>(width) * height * 4u;
  outRgba.resize(bytes);

  const float scale = std::min(static_cast<float>(width) / app_drawing::kWidth,
                               static_cast<float>(height) / app_drawing::kHeight);
  const float offX = (static_cast<float>(width) - app_drawing::kWidth * scale) * 0.5f;
  const float offY = (static_cast<float>(height) - app_drawing::kHeight * scale) * 0.5f;

  // Rebuild cached foreground cards only when non-animation state changes.
  const CacheKey key{view.settings, view.spot, width, height};
  if (!hasCache_ || !(cacheKey_ == key)) {
    cachedFg_.assign(bytes, 0u);
    constexpr app_drawing::Piece kStatic[]{app_drawing::Piece::header, app_drawing::Piece::units,
                                           app_drawing::Piece::popup, app_drawing::Piece::simple,
                                           app_drawing::Piece::rate};
    for (const app_drawing::Piece piece : kStatic) {
      rasterize(app_drawing::draw(piece, view), cachedFg_.data(), width, height, offX, offY, scale);
    }
    cacheKey_ = key;
    hasCache_ = true;
  }

  // Clear background to opaque page colour (#0C0A0F), skipping redundant Piece::background fill.
  for (std::size_t i = 0; i < bytes; i += 4u) {
    outRgba[i + 0] = 0x0Cu;
    outRgba[i + 1] = 0x0Au;
    outRgba[i + 2] = 0x0Fu;
    outRgba[i + 3] = 0xFFu;
  }

  // Draw the dynamic minimap preview behind the static foreground cards.
  rasterize(app_drawing::draw(app_drawing::Piece::preview, view), outRgba.data(), width, height,
            offX, offY, scale);
  compositeOver(outRgba.data(), cachedFg_.data(), bytes);

  // Uniformly dim the entire framebuffer (no letterbox seam) before drawing the dialog card.
  if (view.warning) {
    constexpr float kDimA = 204.0f / 255.0f;
    for (std::size_t i = 0; i < bytes; i += 4u) {
      blendPixel(&outRgba[i], 0x08u, 0x07u, 0x0Bu, kDimA);
    }
    rasterize(app_drawing::drawDialogCard(view), outRgba.data(), width, height, offX, offY, scale);
  }
}

void renderPhoneScreen(const app_drawing::View& view, std::vector<std::uint8_t>& outRgba,
                       std::uint32_t width, std::uint32_t height) {
  ScreenRenderer renderer;
  renderer.render(view, outRgba, width, height);
}

void renderPhoneIcon(std::vector<std::uint8_t>& outRgba, std::uint32_t size) {
  if (size == 0 || size > kMaxDim) return;
  const std::size_t bytes = static_cast<std::size_t>(size) * size * 4u;
  outRgba.assign(bytes, 0u);
  const float scale = static_cast<float>(size) / app_drawing::kIconSize;
  rasterizeDrawing(app_drawing::drawIcon(), outRgba.data(), size, size, 0.0f, 0.0f, scale);
}

}  // namespace phone_raster
