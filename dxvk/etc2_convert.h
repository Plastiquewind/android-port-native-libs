#pragma once
/* DXT blocks to ETC2 blocks of the same size, for GPUs without DXT textures: DXT1 to ETC2 RGB8A1, DXT4/5 to ETC2
 * RGBA8 (EAC alpha). A DXT block has at most four colours, so errors are computed per colour, not per pixel, where
 * possible. */
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif
struct Etc2 {
  static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
  static int exp5(int v) { return (v << 3) | (v >> 2); }
  static int exp6(int v) { return (v << 2) | (v >> 4); }
  static int exp7(int v) { return (v << 1) | (v >> 6); }
  static int quant(int v, int max) { return (clamp8(v) * max + 127) / 255; }
  static void store(uint8_t* out, uint64_t b) { for (int i = 0; i < 8; i++) out[i] = uint8_t(b >> (56 - 8 * i)); }

  // sets the free bits of one channel so that base + difference leaves the range 0..31
  static uint64_t overflow(uint64_t v, int base, int delta) {
    int a = v >> base & 3, d = v >> delta & 3;
    return a + d >= 4 ? v | 7ull << (base + 2) : v | 1ull << (delta + 2);
  }

  static uint64_t searchAlpha(const uint8_t* src) {
    static const int8_t T[16][8] = {
      {-3,-6,-9,-15,2,5,8,14},{-3,-7,-10,-13,2,6,9,12},{-2,-5,-8,-13,1,4,7,12},{-2,-4,-6,-13,1,3,5,12},
      {-3,-6,-8,-12,2,5,7,11},{-3,-7,-9,-11,2,6,8,10},{-4,-7,-8,-11,3,6,7,10},{-3,-5,-8,-11,2,4,7,10},
      {-2,-6,-8,-10,1,5,7,9},{-2,-5,-8,-10,1,4,7,9},{-2,-4,-8,-10,1,3,7,9},{-2,-5,-7,-10,1,4,6,9},
      {-3,-4,-7,-10,2,3,6,9},{-1,-2,-3,-10,0,1,2,9},{-4,-6,-8,-9,3,5,7,8},{-3,-5,-7,-9,2,4,6,8} };
    int a[8] = { src[0], src[1] }, n[8] = { }; uint8_t idx[16]; uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= uint64_t(src[2 + i]) << (8 * i);
    if (a[0] > a[1]) for (int i = 1; i < 7; i++) a[i + 1] = ((7 - i) * a[0] + i * a[1] + 3) / 7;
    else { for (int i = 1; i < 5; i++) a[i + 1] = ((5 - i) * a[0] + i * a[1] + 2) / 5; a[6] = 0; a[7] = 255; }
    int lo = 255, hi = 0;
    for (int i = 0; i < 16; i++) { idx[i] = bits >> (3 * i) & 7; n[idx[i]]++; lo = std::min(lo, a[idx[i]]); hi = std::max(hi, a[idx[i]]); }
    int bestErr = 0x7fffffff, base = lo, mult = 1, table = 13; uint8_t pick[8]; std::memset(pick, 4, 8);
    if (lo != hi) {
      for (int t = 0; t < 16 && bestErr; t++) {
        int span = T[t][7] - T[t][3], m0 = (hi - lo + span / 2) / span;
        for (int m = std::max(1, m0); m <= std::min(15, std::max(1, m0) + 1); m++) {
          int c = clamp8((lo - T[t][3] * m + hi - T[t][7] * m + 1) / 2), err = 0; uint8_t cand[8] = { };
          for (int k = 0; k < 8 && err < bestErr; k++) {
            if (!n[k]) continue;
            int low = 0x7fffffff;
            for (int j = 0; j < 8; j++) { int e = a[k] - clamp8(c + T[t][j] * m); e *= e; if (e < low) { low = e; cand[k] = uint8_t(j); } }
            err += low * n[k];
          }
          if (err < bestErr) { bestErr = err; base = c; mult = m; table = t; std::memcpy(pick, cand, 8); }
        }
      }
    }
    uint64_t v = uint64_t(base) << 56 | uint64_t(mult) << 52 | uint64_t(table) << 48;
    for (int i = 0; i < 16; i++) { int p = (i & 3) * 4 + (i >> 2); v |= uint64_t(pick[idx[i]]) << (45 - 3 * p); }
    return v;
  }

  typedef int32_t i32;
  struct Block { int c[4][3]; uint32_t bits; bool punch; };

  static uint32_t half(uint32_t nibble) {   // how often each index occurs in two pixels, a byte each
    static const uint32_t t[16] = { 2, 0x101, 0x10001, 0x1000001, 0x101, 0x200, 0x10100, 0x1000100, 0x10001, 0x10100, 0x20000, 0x1010000,
                                    0x1000001, 0x1000100, 0x1010000, 0x2000000 };
    return t[nibble & 15];
  }

  static Block read(const uint8_t* src, bool bc1) {
    Block b; uint32_t a = src[0] | src[1] << 8, d = src[2] | src[3] << 8;
    std::memcpy(&b.bits, src + 4, 4);
    auto put = [&] (int* c, uint32_t v) { c[0] = exp5(v >> 11); c[1] = exp6(v >> 5 & 63); c[2] = exp5(v & 31); };
    put(b.c[0], a); put(b.c[1], d); bool four = !bc1 || a > d;
    for (int i = 0; i < 3; i++) {
      b.c[2][i] = four ? (2 * b.c[0][i] + b.c[1][i] + 1) / 3 : (b.c[0][i] + b.c[1][i] + 1) / 2;
      b.c[3][i] = four ? (b.c[0][i] + 2 * b.c[1][i] + 1) / 3 : 0;
    }
    b.punch = !four && (b.bits & b.bits >> 1 & 0x55555555);
    return b;
  }

  /* The error over 8 distances: sum of n * min(m0 * (3 * m0 - proj), m1 * (3 * m1 - proj)). Returns the best one. */
  static int search(const i32* m0, const i32* m1, const i32* n, const i32* proj, int colors, i32& low) {
    i32 e[8];
#if defined(__ARM_NEON)
    int32x4_t s0 = vdupq_n_s32(0), s1 = s0; const int32x4_t a0 = vld1q_s32(m0), a1 = vld1q_s32(m0 + 4), b0 = vld1q_s32(m1), b1 = vld1q_s32(m1 + 4);
    const int32x4_t a03 = vmulq_n_s32(a0, 3), a13 = vmulq_n_s32(a1, 3), b03 = vmulq_n_s32(b0, 3), b13 = vmulq_n_s32(b1, 3);
    for (int k = 0; k < colors; k++) {
      if (!n[k]) continue;
      const int32x4_t p = vdupq_n_s32(proj[k]);
      s0 = vmlaq_n_s32(s0, vminq_s32(vmulq_s32(a0, vsubq_s32(a03, p)), vmulq_s32(b0, vsubq_s32(b03, p))), n[k]);
      s1 = vmlaq_n_s32(s1, vminq_s32(vmulq_s32(a1, vsubq_s32(a13, p)), vmulq_s32(b1, vsubq_s32(b13, p))), n[k]);
    }
    vst1q_s32(e, s0); vst1q_s32(e + 4, s1);
#else
    for (int t = 0; t < 8; t++) {
      e[t] = 0;
      for (int k = 0; k < colors; k++) e[t] += n[k] * std::min(m0[t] * (3 * m0[t] - proj[k]), m1[t] * (3 * m1[t] - proj[k]));
    }
#endif
    int best = 0;
    for (int t = 1; t < 8; t++) if (e[t] < e[best]) best = t;
    low = e[best];
    return best;
  }

  // pixels (bit pairs in rows) to ETC's two planes (columns)
  static uint32_t plane(uint32_t v) {
    v &= 0x55555555; v = (v | v >> 1) & 0x33333333; v = (v | v >> 2) & 0x0f0f0f0f; v = (v | v >> 4) & 0x00ff00ff; v = (v | v >> 8) & 0xffff;
    uint32_t t = (v ^ v >> 3) & 0x0a0a; v ^= t ^ t << 3;
    t = (v ^ v >> 6) & 0x00cc; return v ^ t ^ t << 6;
  }

  static const i32* zero() { static const i32 t[8] = { }; return t; }
  static const i32* mod(int i) { static const i32 t[2][8] = { { 2, 5, 9, 13, 18, 24, 33, 47 }, { 8, 17, 29, 42, 60, 80, 106, 183 } }; return t[i]; }
  static const i32* dist() { static const i32 t[8] = { 3, 6, 11, 16, 23, 32, 41, 64 }; return t; }

  static uint64_t color(const Block& b) {
    const int colors = b.punch ? 3 : 4;
    const uint32_t lo = b.bits & 0x55555555, hi = b.bits >> 1 & 0x55555555;
    const uint32_t where[4] = { ~(lo | hi) & 0x55555555, lo & ~hi, hi & ~lo, lo & hi };   // the pixels of each colour
    uint32_t h[2][4];   // by row: left and right two pixels
    for (int y = 0; y < 4; y++) { h[0][y] = half(b.bits >> (8 * y)); h[1][y] = half(b.bits >> (8 * y + 4)); }
    const uint32_t count[2][2] = { { h[0][0] + h[0][1] + h[0][2] + h[0][3], h[1][0] + h[1][1] + h[1][2] + h[1][3] },
                                   { h[0][0] + h[1][0] + h[0][1] + h[1][1], h[0][2] + h[1][2] + h[0][3] + h[1][3] } };
    int bestErr = 0x7fffffff, flipped = 0, table[2] = { }, base[2][3] = { }; i32 side[2][4] = { };

    for (int flip = 0; flip < 2; flip++) {
      i32 n[2][4]; int base5[2][3], total[2];
      for (int s = 0; s < 2; s++) {
        for (int k = 0; k < 4; k++) n[s][k] = count[flip][s] >> (8 * k) & 255;
        total[s] = 8 - (b.punch ? n[s][3] : 0);
        for (int i = 0; i < 3 && total[s]; i++) {
          int sum = n[s][0] * b.c[0][i] + n[s][1] * b.c[1][i] + n[s][2] * b.c[2][i] + (b.punch ? 0 : n[s][3] * b.c[3][i]);
          base5[s][i] = (sum * 31 + total[s] * 127) / (total[s] * 255);
        }
      }
      for (int s = 0; s < 2; s++) if (!total[s]) for (int i = 0; i < 3; i++) base5[s][i] = total[!s] ? base5[!s][i] : 0;
      for (int i = 0; i < 3; i++) {
        int d = base5[1][i] - base5[0][i];
        if (d > 3) { base5[0][i] += (d - 3) / 2; base5[1][i] = base5[0][i] + 3; }
        else if (d < -4) { base5[0][i] -= (-4 - d) / 2; base5[1][i] = base5[0][i] - 4; }
      }
      int err = 0, tab[2] = { }; i32 sum[2][4];
      for (int s = 0; s < 2 && err < bestErr; s++) {
        i32 proj[4]; const int r = exp5(base5[s][0]), g = exp5(base5[s][1]), bl = exp5(base5[s][2]);
        for (int k = 0; k < colors; k++) {
          int x = b.c[k][0] - r, y = b.c[k][1] - g, z = b.c[k][2] - bl;
          err += n[s][k] * (x * x + y * y + z * z); sum[s][k] = x + y + z; proj[k] = 2 * std::abs(x + y + z);
        }
        i32 low; tab[s] = search(b.punch ? zero() : mod(0), mod(1), n[s], proj, colors, low);
        err += low;
      }
      if (err >= bestErr) continue;
      bestErr = err; flipped = flip; std::memcpy(table, tab, sizeof tab); std::memcpy(base, base5, sizeof base); std::memcpy(side, sum, sizeof side);
    }

    uint64_t planar = 0;
    if (!b.punch && bestErr > 64) {
      int o[3], hh[3], w[3], err = 0; static const int max[3] = { 63, 127, 63 };
      // how often each colour occurs in each column and row, for the slopes
      int gx[4], gy[4], all[4];
      for (int k = 0; k < 4; k++) {
        auto at = [&] (uint32_t v) { return int(v >> (8 * k) & 255); };
        uint32_t m = where[k];
        auto col = [&] (int x) { uint32_t c = m >> (2 * x) & 0x01010101; return int(c * 0x01010101u >> 24); };
        gx[k] = 3 * (col(3) - col(0)) + col(2) - col(1);
        gy[k] = 3 * (at(h[0][3] + h[1][3]) - at(h[0][0] + h[1][0])) + at(h[0][2] + h[1][2]) - at(h[0][1] + h[1][1]);
        all[k] = at(count[0][0] + count[0][1]);
      }
      uint8_t idx[16]; for (int i = 0; i < 16; i++) idx[i] = b.bits >> (2 * i) & 3;
      for (int i = 0; i < 3; i++) {
        int sum = 0, x = 0, y = 0;
        for (int k = 0; k < 4; k++) { sum += all[k] * b.c[k][i]; x += gx[k] * b.c[k][i]; y += gy[k] * b.c[k][i]; }
        // in 1/80: mean = sum/16, slopes = x/40 and y/40, origin = mean - 1.5 * both slopes
        int z = 5 * sum - 3 * (x + y);
        auto q = [&] (int v) { return quant(v < 0 ? 0 : (v + 40) / 80, max[i]); };
        o[i] = q(z); hh[i] = q(z + 8 * x); w[i] = q(z + 8 * y);
        auto e = [&] (int v) { return i == 1 ? exp7(v) : exp6(v); };
        const int O = e(o[i]), H = e(hh[i]) - O, W = e(w[i]) - O;
        int16_t c[4] = { int16_t(b.c[0][i]), int16_t(b.c[1][i]), int16_t(b.c[2][i]), int16_t(b.c[3][i]) }, p[16];
        for (int j = 0; j < 16; j++) p[j] = c[idx[j]];
#if defined(__ARM_NEON)
        static const int16_t ramp[4] = { 0, 1, 2, 3 }; int32x4_t s = vdupq_n_s32(0); const int16x4_t xs = vmul_n_s16(vld1_s16(ramp), int16_t(H));
        for (int j = 0; j < 4; j++) {
          int16x4_t v = vshr_n_s16(vadd_s16(xs, vdup_n_s16(int16_t(j * W + 4 * O + 2))), 2);
          v = vsub_s16(vld1_s16(p + 4 * j), vmin_s16(vmax_s16(v, vdup_n_s16(0)), vdup_n_s16(255))); s = vmlal_s16(s, v, v);
        }
        err += vaddvq_s32(s);
#else
        for (int j = 0; j < 16; j++) { int v = p[j] - clamp8(((j & 3) * H + (j >> 2) * W + 4 * O + 2) >> 2); err += v * v; }
#endif
        if (err >= bestErr) break;
      }
      if (err < bestErr) {
        bestErr = err;
        uint64_t v = uint64_t(o[0]) << 57 | uint64_t(o[1] >> 6) << 56 | uint64_t(o[1] & 63) << 49 | uint64_t(o[2] >> 5) << 48
          | uint64_t(o[2] >> 3 & 3) << 43 | uint64_t(o[2] & 7) << 39 | uint64_t(hh[0] >> 1) << 34 | 1ull << 33 | uint64_t(hh[0] & 1) << 32
          | uint64_t(hh[1]) << 25 | uint64_t(hh[2]) << 19 | uint64_t(w[0]) << 13 | uint64_t(w[1]) << 6 | uint64_t(w[2]);
        if (v >> 58 & 1) v |= 1ull << 63;
        if (v >> 50 & 1) v |= 1ull << 55;
        planar = overflow(v, 43, 40);
      }
      if (bestErr > 256) {
        uint64_t two = pair(b, where, all, bestErr);
        if (two) return two;
      }
      if (planar) return planar;
    }

    uint64_t v = 0; static const int shift[3] = { 59, 51, 43 };
    for (int i = 0; i < 3; i++) v |= uint64_t(base[0][i]) << shift[i] | uint64_t((base[1][i] - base[0][i]) & 7) << (shift[i] - 3);
    v |= uint64_t(table[0]) << 37 | uint64_t(table[1]) << 34 | uint64_t(!b.punch) << 33 | uint64_t(flipped) << 32;
    uint32_t l = 0, m = 0; static const uint32_t part[2][2] = { { 0x0f0f0f0f, 0xf0f0f0f0 }, { 0xffff, 0xffff0000 } };
    for (int s = 0; s < 2; s++) {
      const int m0 = b.punch ? 0 : mod(0)[table[s]], m1 = mod(1)[table[s]];
      for (int k = 0; k < colors; k++) {
        const int a = std::abs(side[s][k]); const uint32_t px = where[k] & part[flipped][s];
        const bool far = 2 * a > 3 * (m0 + m1);                       // m1 fits better than m0
        if (far) l |= px;
        if (side[s][k] < 0 && (far || !b.punch)) m |= px;
      }
    }
    if (b.punch) { m |= where[3]; }
    return v | plane(l) | uint64_t(plane(m)) << 16;
  }

  /* T and H modes: two base colours, the block's colours split along their line (0, 2, 3, 1). 0 if none is better. */
  static uint64_t pair(const Block& b, const uint32_t* where, const int* n, int& bestErr) {
    static const uint8_t split[3] = { 1, 1 | 4, 1 | 4 | 8 };
    uint64_t best = 0;
    for (int mode = 0; mode < 3; mode++) {
      int q[2][3], count[2] = { };
      for (int k = 0; k < 4; k++) count[!(split[mode] >> k & 1)] += n[k];
      if (!count[0] || !count[1]) continue;
      const bool isT = mode != 1; const int single = mode == 2;       // T mode: which group has the single colour
      int err = 0, sum[4]; i32 proj[4], used[4];
      for (int g = 0; g < 2; g++) {
        for (int i = 0; i < 3; i++) {
          int s = 0; for (int k = 0; k < 4; k++) if (!(split[mode] >> k & 1) == bool(g)) s += n[k] * b.c[k][i];
          q[g][i] = (s * 15 + count[g] * 127) / (count[g] * 255);
        }
        for (int k = 0; k < 4; k++) if (!(split[mode] >> k & 1) == bool(g)) {
          int x = b.c[k][0] - q[g][0] * 17, y = b.c[k][1] - q[g][1] * 17, z = b.c[k][2] - q[g][2] * 17;
          err += n[k] * (x * x + y * y + z * z); sum[k] = x + y + z; proj[k] = 2 * std::abs(sum[k]);
          used[k] = isT && g == single ? 0 : n[k];
        }
      }
      i32 low; const int d = search(isT ? zero() : dist(), dist(), used, proj, 4, low), D = dist()[d];
      err += low;
      if (err >= bestErr) continue;
      uint32_t v0 = q[0][0] << 8 | q[0][1] << 4 | q[0][2], v1 = q[1][0] << 8 | q[1][1] << 4 | q[1][2];
      if (!isT && v0 == v1 && !(d & 1)) continue;
      bestErr = err;
      uint32_t l = 0, m = 0;
      if (isT) {
        const int* a = q[single]; const int* c = q[!single];
        for (int k = 0; k < 4; k++) {
          if (!(split[mode] >> k & 1) == bool(single)) continue;      // paint 0
          if (2 * std::abs(sum[k]) > 3 * D) { l |= where[k]; if (sum[k] < 0) m |= where[k]; } else m |= where[k];   // 1: +D, 3: -D, 2: as it is
        }
        uint64_t v = uint64_t(a[0] >> 2) << 59 | uint64_t(a[0] & 3) << 56 | uint64_t(a[1]) << 52 | uint64_t(a[2]) << 48
          | uint64_t(c[0]) << 44 | uint64_t(c[1]) << 40 | uint64_t(c[2]) << 36 | uint64_t(d >> 1) << 34 | 1ull << 33 | uint64_t(d & 1) << 32;
        best = overflow(v, 59, 56) | plane(l) | uint64_t(plane(m)) << 16;
      } else {
        const bool swap = (v0 >= v1) != bool(d & 1);
        for (int k = 0; k < 4; k++) {
          if (sum[k] < 0) l |= where[k];
          if (bool(!(split[mode] >> k & 1)) != swap) m |= where[k];
        }
        const int* a = q[swap]; const int* c = q[!swap];
        uint64_t v = uint64_t(a[0]) << 59 | uint64_t(a[1] >> 1) << 56 | uint64_t(a[1] & 1) << 52 | uint64_t(a[2] >> 3) << 51 | uint64_t(a[2] & 7) << 47
          | uint64_t(c[0]) << 43 | uint64_t(c[1]) << 39 | uint64_t(c[2]) << 35 | uint64_t(d >> 2) << 34 | 1ull << 33 | uint64_t(d >> 1 & 1) << 32;
        if (v >> 58 & 1) v |= 1ull << 63;
        best = overflow(v, 51, 48) | plane(l) | uint64_t(plane(m)) << 16;
      }
    }
    return best;
  }

  /* Eight evenly spaced alpha values: the best choice depends only on how far apart the two ends are. An entry holds the
   * distance from the lower end to the base plus 256 (bits 0 to 9), multiplier and table (10 to 17), and in the second
   * word the pick of each index. The compute shader has the same table (etc2_alpha.glsl). */
  static const uint32_t (*spans())[2] {
    struct Table {
      uint32_t t[256][2] = { };
      Table() {
        for (int d = 1; d < 256; d++) {   // a block with every value twice; its picks sit at pixels 0 to 7
          const int lo = (255 - d) / 2; uint64_t bits = 0;
          for (int i = 0; i < 16; i++) bits |= uint64_t(i & 7) << (3 * i);
          uint8_t s[8] = { uint8_t(lo + d), uint8_t(lo) };
          for (int i = 0; i < 6; i++) s[2 + i] = uint8_t(bits >> (8 * i));
          const uint64_t v = searchAlpha(s);
          t[d][0] = uint32_t(int(v >> 56) - lo + 256) | uint32_t(v >> 48 & 255) << 10;
          for (int i = 0; i < 8; i++) t[d][1] |= uint32_t(v >> (45 - 3 * ((i & 3) * 4 + (i >> 2))) & 7) << (3 * i);
        }
      }
    };
    static const Table table;
    return table.t;
  }

  static uint64_t alpha(const uint8_t* src) {
    if (src[0] <= src[1]) return searchAlpha(src);
    const uint32_t* k = spans()[src[0] - src[1]];
    uint64_t bits; std::memcpy(&bits, src, 8); bits >>= 16;
    uint64_t v = uint64_t(clamp8(src[1] + int(k[0] & 1023) - 256)) << 56 | uint64_t(k[0] >> 10) << 48;
    for (int i = 0; i < 16; i++) v |= uint64_t(k[1] >> (3 * (bits >> (3 * i) & 7)) & 7) << (45 - 3 * ((i & 3) * 4 + (i >> 2)));
    return v;
  }

  static void put(uint8_t* out, uint64_t v) {
#if defined(__GNUC__)
    v = __builtin_bswap64(v); std::memcpy(out, &v, 8);
#else
    store(out, v);
#endif
  }
  static void bc1(uint8_t* dst, const uint8_t* src) { put(dst, color(read(src, true))); }
  static void bc3(uint8_t* dst, const uint8_t* src) { put(dst, alpha(src)); put(dst + 8, color(read(src + 8, false))); }

  // rows of blocks from a pitched source to a packed destination; equal neighbours are converted once
  static void image(uint8_t* dst, const uint8_t* src, uint32_t w, uint32_t h, uint32_t d, size_t rowPitch, size_t slicePitch, bool isBc1) {
    size_t size = isBc1 ? 8 : 16;
    for (uint32_t z = 0; z < d; z++) for (uint32_t y = 0; y < h; y++) {
      const uint8_t* s = src + z * slicePitch + y * rowPitch; uint8_t last[16], out[16]; bool have = false;
      for (uint32_t x = 0; x < w; x++, s += size, dst += size) {
        if (!have || std::memcmp(last, s, size)) { std::memcpy(last, s, size); if (isBc1) bc1(out, last); else bc3(out, last); have = true; }
        std::memcpy(dst, out, size);
      }
    }
  }
};
