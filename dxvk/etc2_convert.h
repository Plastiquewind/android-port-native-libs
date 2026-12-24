#pragma once
/* DXT blocks to ETC2 blocks of the same size, for GPUs without DXT textures: DXT1 to ETC2 RGB8A1, DXT4/5 to ETC2
 * RGBA8 (EAC alpha). A DXT block has at most four colours, so errors are computed per colour, not per pixel, where
 * possible. */
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
struct Etc2 {
  static int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
  static int exp4(int v) { return v * 17; }
  static int exp5(int v) { return (v << 3) | (v >> 2); }
  static int exp6(int v) { return (v << 2) | (v >> 4); }
  static int exp7(int v) { return (v << 1) | (v >> 6); }
  static int quant(int v, int max) { return (clamp8(v) * max + 127) / 255; }
  static const int (*mods())[2] { static const int t[8][2] = { {2,8},{5,17},{9,29},{13,42},{18,60},{24,80},{33,106},{47,183} }; return t; }
  static const int* dist() { static const int t[8] = { 3, 6, 11, 16, 23, 32, 41, 64 }; return t; }
  static void store(uint8_t* out, uint64_t b) { for (int i = 0; i < 8; i++) out[i] = uint8_t(b >> (56 - 8 * i)); }

  struct Block { int c[4][3]; uint8_t idx[16]; bool punch; }; // idx in raster order, colour 3 is transparent if punch

  static Block read(const uint8_t* src, bool bc1) {
    Block b; uint32_t a = src[0] | src[1] << 8, d = src[2] | src[3] << 8;
    uint32_t bits = src[4] | src[5] << 8 | src[6] << 16 | uint32_t(src[7]) << 24;
    auto put = [&] (int* c, uint32_t v) { c[0] = exp5(v >> 11); c[1] = exp6(v >> 5 & 63); c[2] = exp5(v & 31); };
    put(b.c[0], a); put(b.c[1], d); bool four = !bc1 || a > d;
    for (int i = 0; i < 3; i++) {
      b.c[2][i] = four ? (2 * b.c[0][i] + b.c[1][i] + 1) / 3 : (b.c[0][i] + b.c[1][i] + 1) / 2;
      b.c[3][i] = four ? (b.c[0][i] + 2 * b.c[1][i] + 1) / 3 : 0;
    }
    b.punch = false;
    for (int i = 0; i < 16; i++) { b.idx[i] = bits >> (2 * i) & 3; b.punch |= !four && b.idx[i] == 3; }
    return b;
  }

  static int colorError(const int* a, int r, int g, int b) { int x = a[0] - clamp8(r), y = a[1] - clamp8(g), z = a[2] - clamp8(b); return x * x + y * y + z * z; }

  // rgba8: the colour half of an RGBA8 block, where bit 33 only selects the differential mode
  static uint64_t color(const Block& b) {
    const int colors = b.punch ? 3 : 4;
    int bestErr = 0x7fffffff; uint64_t best = 0;
    // differential mode, both directions
    for (int flip = 0; flip < 2; flip++) {
      int n[2][4] = { }, base5[2][3] = { }, total[2] = { };
      for (int i = 0; i < 16; i++) n[flip ? i >> 3 : (i >> 1 & 1)][b.idx[i]]++;
      for (int s = 0; s < 2; s++) {
        for (int k = 0; k < colors; k++) total[s] += n[s][k];
        for (int i = 0; i < 3 && total[s]; i++) {
          int sum = 0; for (int k = 0; k < colors; k++) sum += n[s][k] * b.c[k][i];
          base5[s][i] = quant((sum + total[s] / 2) / total[s], 31);
        }
      }
      for (int s = 0; s < 2; s++) if (!total[s]) for (int i = 0; i < 3; i++) base5[s][i] = base5[!s][i];
      for (int i = 0; i < 3; i++) { // spread the part that does not fit in the difference over both halves
        int d = base5[1][i] - base5[0][i];
        if (d > 3) { int o = d - 3; base5[0][i] += o / 2; base5[1][i] = base5[0][i] + 3; }
        else if (d < -4) { int o = -4 - d; base5[0][i] -= o / 2; base5[1][i] = base5[0][i] - 4; }
      }
      int err = 0, table[2] = { };
      for (int s = 0; s < 2 && err < bestErr; s++) {
        int e0 = 0, proj[4] = { };
        for (int k = 0; k < colors; k++) {
          if (!n[s][k]) continue;
          int x = b.c[k][0] - exp5(base5[s][0]), y = b.c[k][1] - exp5(base5[s][1]), z = b.c[k][2] - exp5(base5[s][2]);
          e0 += n[s][k] * (x * x + y * y + z * z); proj[k] = 2 * std::abs(x + y + z);
        }
        int low = 0x7fffffff;
        for (int t = 0; t < 8; t++) {
          int m0 = b.punch ? 0 : mods()[t][0], m1 = mods()[t][1], e = 0;
          for (int k = 0; k < colors; k++) e += n[s][k] * std::min(m0 * (3 * m0 - proj[k]), m1 * (3 * m1 - proj[k]));
          if (e < low) { low = e; table[s] = t; }
        }
        err += e0 + low;
      }
      if (err >= bestErr) continue;
      bestErr = err;
      uint64_t v = 0; int shift[3] = { 59, 51, 43 };
      for (int i = 0; i < 3; i++) v |= uint64_t(base5[0][i]) << shift[i] | uint64_t((base5[1][i] - base5[0][i]) & 7) << (shift[i] - 3);
      v |= uint64_t(table[0]) << 37 | uint64_t(table[1]) << 34 | uint64_t(!b.punch) << 33 | uint64_t(flip) << 32;
      uint8_t pick[2][4] = { };
      for (int s = 0; s < 2; s++) for (int k = 0; k < colors; k++) {
        if (!n[s][k]) continue;
        int low = 0x7fffffff, r = exp5(base5[s][0]), g = exp5(base5[s][1]), bl = exp5(base5[s][2]);
        for (int j = 0; j < 4; j++) {
          if (b.punch && j == 2) continue;
          int m = mods()[table[s]][j & 1]; if (b.punch && j == 0) m = 0; if (j & 2) m = -m;
          int e = colorError(b.c[k], r + m, g + m, bl + m); if (e < low) { low = e; pick[s][k] = uint8_t(j); }
        }
      }
      if (b.punch) pick[0][3] = pick[1][3] = 2;
      best = v | indices(b, [&] (int i) { return pick[flip ? i >> 3 : (i >> 1 & 1)][b.idx[i]]; });
    }
    if (b.punch || bestErr <= 64) return best;

    // planar mode
    {
      int o[3], h[3], w[3], err = 0; static const int max[3] = { 63, 127, 63 };
      for (int i = 0; i < 3; i++) {
        int sum = 0, gx = 0, gy = 0;
        for (int p = 0; p < 16; p++) { int c = b.c[b.idx[p]][i]; sum += c; gx += (2 * (p & 3) - 3) * c; gy += (2 * (p >> 2) - 3) * c; }
        float m = sum / 16.0f, x = gx / 40.0f, y = gy / 40.0f, z = m - 1.5f * (x + y);
        o[i] = quant(int(z + 0.5f), max[i]); h[i] = quant(int(z + 4 * x + 0.5f), max[i]); w[i] = quant(int(z + 4 * y + 0.5f), max[i]);
        int O = i == 1 ? exp7(o[i]) : exp6(o[i]), H = i == 1 ? exp7(h[i]) : exp6(h[i]), W = i == 1 ? exp7(w[i]) : exp6(w[i]);
        for (int p = 0; p < 16; p++) { int e = b.c[b.idx[p]][i] - clamp8(((p & 3) * (H - O) + (p >> 2) * (W - O) + 4 * O + 2) >> 2); err += e * e; }
      }
      if (err < bestErr) {
        bestErr = err;
        uint64_t v = uint64_t(o[0]) << 57 | uint64_t(o[1] >> 6) << 56 | uint64_t(o[1] & 63) << 49 | uint64_t(o[2] >> 5) << 48
          | uint64_t(o[2] >> 3 & 3) << 43 | uint64_t(o[2] & 7) << 39 | uint64_t(h[0] >> 1) << 34 | 1ull << 33 | uint64_t(h[0] & 1) << 32
          | uint64_t(h[1]) << 25 | uint64_t(h[2]) << 19 | uint64_t(w[0]) << 13 | uint64_t(w[1]) << 6 | uint64_t(w[2]);
        if (v >> 58 & 1) v |= 1ull << 63; // red and green must stay in range
        if (v >> 50 & 1) v |= 1ull << 55;
        best = overflow(v, 43, 40);       // blue must not
      }
    }
    if (bestErr <= 256) return best;

    // T and H modes: two base colours, split along the line of the block's colours (0, 2, 3, 1)
    int n[4] = { }; for (int i = 0; i < 16; i++) n[b.idx[i]]++;
    static const uint8_t split[3] = { 1, 1 | 4, 1 | 4 | 8 }; // colours in the first group
    for (int mode = 0; mode < 3; mode++) {
      int q[2][3], count[2] = { };
      for (int k = 0; k < 4; k++) count[!(split[mode] >> k & 1)] += n[k];
      if (!count[0] || !count[1]) continue;
      for (int g = 0; g < 2; g++) for (int i = 0; i < 3; i++) {
        int sum = 0; for (int k = 0; k < 4; k++) if (!(split[mode] >> k & 1) == bool(g)) sum += n[k] * b.c[k][i];
        q[g][i] = quant((sum + count[g] / 2) / count[g], 15);
      }
      bool isT = mode != 1;
      if (mode == 2) std::swap(q[0], q[1]); // T mode: the single colour comes first
      uint32_t v0 = q[0][0] << 8 | q[0][1] << 4 | q[0][2], v1 = q[1][0] << 8 | q[1][1] << 4 | q[1][2];
      int low = bestErr, dsel = -1; uint8_t pick[4] = { };
      for (int d = 0; d < 8; d++) {
        int D = dist()[d], err = 0; uint8_t cand[4] = { };
        int paint[4][3];
        for (int i = 0; i < 3; i++) {
          int x = exp4(q[0][i]), y = exp4(q[1][i]);
          if (isT) { paint[0][i] = x; paint[1][i] = y + D; paint[2][i] = y; paint[3][i] = y - D; }
          else { paint[0][i] = x + D; paint[1][i] = x - D; paint[2][i] = y + D; paint[3][i] = y - D; }
        }
        for (int k = 0; k < 4 && err < low; k++) {
          if (!n[k]) continue;
          int m = 0x7fffffff;
          for (int j = 0; j < 4; j++) { int e = colorError(b.c[k], paint[j][0], paint[j][1], paint[j][2]); if (e < m) { m = e; cand[k] = uint8_t(j); } }
          err += m * n[k];
        }
        if (err < low && (isT || v0 != v1 || (d & 1))) { low = err; dsel = d; std::memcpy(pick, cand, 4); }
      }
      if (dsel < 0) continue;
      bestErr = low;
      if (isT) {
        uint64_t v = uint64_t(q[0][0] >> 2) << 59 | uint64_t(q[0][0] & 3) << 56 | uint64_t(q[0][1]) << 52 | uint64_t(q[0][2]) << 48
          | uint64_t(q[1][0]) << 44 | uint64_t(q[1][1]) << 40 | uint64_t(q[1][2]) << 36 | uint64_t(dsel >> 1) << 34 | 1ull << 33 | uint64_t(dsel & 1) << 32;
        best = overflow(v, 59, 56) | indices(b, [&] (int i) { return pick[b.idx[i]]; });
      } else {
        // the order of the two colours holds the lowest bit of the distance
        if ((v0 >= v1) != bool(dsel & 1)) { std::swap(q[0], q[1]); for (auto& p : pick) p ^= 2; }
        uint64_t v = uint64_t(q[0][0]) << 59 | uint64_t(q[0][1] >> 1) << 56 | uint64_t(q[0][1] & 1) << 52 | uint64_t(q[0][2] >> 3) << 51 | uint64_t(q[0][2] & 7) << 47
          | uint64_t(q[1][0]) << 43 | uint64_t(q[1][1]) << 39 | uint64_t(q[1][2]) << 35 | uint64_t(dsel >> 2) << 34 | 1ull << 33 | uint64_t(dsel >> 1 & 1) << 32;
        if (v >> 58 & 1) v |= 1ull << 63;
        best = overflow(v, 51, 48) | indices(b, [&] (int i) { return pick[b.idx[i]]; });
      }
    }
    return best;
  }

  // sets the free bits of one channel so that base + difference leaves the range 0..31
  static uint64_t overflow(uint64_t v, int base, int delta) {
    int a = v >> base & 3, d = v >> delta & 3;
    return a + d >= 4 ? v | 7ull << (base + 2) : v | 1ull << (delta + 2);
  }

  template<typename F> static uint64_t indices(const Block& b, F pick) {
    uint64_t v = 0;
    for (int i = 0; i < 16; i++) { int p = (i & 3) * 4 + (i >> 2), j = pick(i); v |= uint64_t(j & 1) << p | uint64_t(j >> 1) << (16 + p); }
    return v;
  }

  static uint64_t alpha(const uint8_t* src) {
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

  static void bc1(uint8_t* dst, const uint8_t* src) { store(dst, color(read(src, true))); }
  static void bc3(uint8_t* dst, const uint8_t* src) { store(dst, alpha(src)); store(dst + 8, color(read(src + 8, false))); }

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
