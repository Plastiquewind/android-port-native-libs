#pragma once
/* The part of the screen a shadow volume can touch. Unreal Engine 3 draws a light's volume as 8 corners (positions
 * only) with the view-projection matrix in vertex shader constants c0 to c3. A render pass limited to that box
 * spares a tiler from loading and storing the rest of the depth buffer. */
#include <algorithm>
#include <cstdint>
#include <cstring>

namespace dxvk {

  /* An empty rectangle stands for the whole surface. */
  struct PassRect {
    int32_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool full() const { return x1 <= x0 || y1 <= y0; }
    bool contains(const PassRect& r) const {
      return full() || (!r.full() && r.x0 >= x0 && r.y0 >= y0 && r.x1 <= x1 && r.y1 <= y1);
    }
    bool operator == (const PassRect& r) const { return x0 == r.x0 && y0 == r.y0 && x1 == r.x1 && y1 == r.y1; }
    void add(const PassRect& r) {
      if (full()) { *this = r; return; }
      x0 = std::min(x0, r.x0); y0 = std::min(y0, r.y0); x1 = std::max(x1, r.x1); y1 = std::max(y1, r.y1);
    }
  };

  struct ShadowViewport { float x, y, width, height; };

  /* c: the four constants, one row each. False when the box is unknown and the pass has to cover everything. */
  inline bool shadowVolumeBox(const float c[4][4], const void* corners, uint32_t stride, const ShadowViewport& vp,
                              uint32_t width, uint32_t height, PassRect* box) {
    // The column that gives w is a unit vector in a view-projection matrix, and hardly ever in anything else.
    const float n = c[0][3] * c[0][3] + c[1][3] * c[1][3] + c[2][3] * c[2][3];
    if (!(n > 0.98f && n < 1.02f))
      return false;

    float p[8][4];
    for (uint32_t i = 0; i < 8; i++) {
      float q[3];
      std::memcpy(q, static_cast<const char*>(corners) + i * stride, sizeof(q));
      for (uint32_t j = 0; j < 4; j++) {
        p[i][j] = q[0] * c[0][j] + q[1] * c[1][j] + q[2] * c[2][j] + c[3][j];
        if (!(p[i][j] > -1e30f && p[i][j] < 1e30f)) return false;   // also when it is not a number
      }
    }

    const float nearW = 1e-3f;
    float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
    auto add = [&] (float x, float y, float w) {
      const float sx = (x / w * 0.5f + 0.5f) * vp.width + vp.x, sy = (0.5f - y / w * 0.5f) * vp.height + vp.y;
      x0 = std::min(x0, sx); x1 = std::max(x1, sx); y0 = std::min(y0, sy); y1 = std::max(y1, sy);
    };
    for (uint32_t i = 0; i < 8; i++) {
      if (p[i][3] > nearW) add(p[i][0], p[i][1], p[i][3]);
      for (uint32_t k = i + 1; k < 8; k++) {   // where an edge, or a diagonal, crosses the camera plane
        if ((p[i][3] > nearW) == (p[k][3] > nearW)) continue;
        const float t = (nearW - p[i][3]) / (p[k][3] - p[i][3]);
        add(p[i][0] + (p[k][0] - p[i][0]) * t, p[i][1] + (p[k][1] - p[i][1]) * t, nearW);
      }
    }
    if (!(x1 > x0) || !(y1 > y0))
      return false;

    // Two pixels of slack, then whole 16-pixel tiles.
    auto clamp = [] (float f, uint32_t hi) { return int32_t(std::min(std::max(f, 0.0f), float(hi))); };
    PassRect r;
    r.x0 = clamp(x0 - 2.0f, width) & ~15;
    r.y0 = clamp(y0 - 2.0f, height) & ~15;
    r.x1 = std::min<int32_t>((clamp(x1 + 2.0f, width) + 16) & ~15, int32_t(width));
    r.y1 = std::min<int32_t>((clamp(y1 + 2.0f, height) + 16) & ~15, int32_t(height));
    if (r.full())
      return false;
    *box = r;
    return true;
  }

}
