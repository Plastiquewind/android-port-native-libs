// HOST tests of the parts of the PanVK overlays that need no GPU. Built and run by test_dxvk_panvk.py.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <vector>
#include "../dxvk/panvk_tuning.h"
#include "../dxvk/shadow_volume_box.h"
#include "../dxvk/keep_awake.h"
#include "../dxvk/mali_formats.h"
#include "../dxvk/etc2_pool.h"

using namespace dxvk;
static int failures;
#define CHECK(x) do { if (!(x)) { std::printf("line %d: %s\n", __LINE__, #x); failures++; } } while (0)

static void tuning() {
  CHECK(DxvkPanvkTuning::parse(false, nullptr, "1").describe() == "nothing");   // any other driver, whatever is asked for
  CHECK(DxvkPanvkTuning::parse(true, nullptr, nullptr).describe() == "marking, join, etc2, later, gpu, uploads, chunks, awake, wait, ram, blank, copies, swaps, clears, colors, submits, areas");
  CHECK(!DxvkPanvkTuning::parse(false, nullptr, nullptr).ram && !DxvkPanvkTuning::parse(true, "-ram", nullptr).ram);
  CHECK(DxvkPanvkTuning::parse(true, nullptr, "1").shadowBoxes);
  CHECK(!DxvkPanvkTuning::parse(true, nullptr, "0").shadowBoxes);
  CHECK(!DxvkPanvkTuning::parse(true, "0", "1").active && DxvkPanvkTuning::parse(true, "0", "1").describe() == "nothing");
  CHECK(DxvkPanvkTuning::parse(true, "-etc2,-awake", nullptr).describe() == "marking, join, uploads, chunks, wait, ram, blank, copies, swaps, clears, colors, submits, areas");
  CHECK(!DxvkPanvkTuning::parse(true, "-marking", nullptr).join);
  CHECK(!DxvkPanvkTuning::parse(true, nullptr, nullptr).newer && !DxvkPanvkTuning::parse(true, "-newer", nullptr).newer);
  CHECK(DxvkPanvkTuning::parse(true, "-etc2,+newer", nullptr).newer && !DxvkPanvkTuning::parse(false, "+newer", nullptr).newer);
  CHECK(DxvkPanvkTuning::parse(true, "-joined", nullptr).join);
}

static void boxes() {
  // A camera at the origin looking along z, 90 degrees wide, on 1600x720.
  const float c[4][4] = { { 1, 0, 0, 0 }, { 0, 1600.0f / 720, 0, 0 }, { 0, 0, 1, 1 }, { 0, 0, -1, 0 } };
  const ShadowViewport vp = { 0, 0, 1600, 720 };
  auto cube = [] (float x, float y, float z, float r) {
    std::vector<float> v;
    for (int i = 0; i < 8; i++) { v.push_back(x + (i & 1 ? r : -r)); v.push_back(y + (i & 2 ? r : -r)); v.push_back(z + (i & 4 ? r : -r)); }
    return v;
  };
  PassRect b;
  CHECK(shadowVolumeBox(c, cube(0, 0, 11, 1).data(), 12, vp, 1600, 720, &b));   // near side at z = 10: 80 pixels each way
  CHECK(b.x0 <= 720 && b.x0 >= 688 && b.x1 >= 880 && b.x1 <= 912 && b.y0 <= 280 && b.y1 >= 440 && !(b.x0 & 15) && !(b.y0 & 15));
  CHECK(shadowVolumeBox(c, cube(0, 0, 0, 1).data(), 12, vp, 1600, 720, &b));    // the camera is inside: the whole screen
  CHECK(b.x0 == 0 && b.y0 == 0 && b.x1 == 1600 && b.y1 == 720);
  CHECK(!shadowVolumeBox(c, cube(0, 0, -11, 1).data(), 12, vp, 1600, 720, &b)); // behind it: unknown, so everything
  CHECK(!shadowVolumeBox(c, cube(NAN, 0, 11, 1).data(), 12, vp, 1600, 720, &b));
  const float other[4][4] = { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } };
  CHECK(!shadowVolumeBox(other, cube(0, 0, 0, 1).data(), 12, vp, 1600, 720, &b)); // not a view-projection

  // Every point of a volume that is on the screen lies inside its box.
  std::srand(2);
  auto f = [] (float a, float z) { return a + (z - a) * float(std::rand()) / RAND_MAX; };
  for (int n = 0; n < 20000; n++) {
    auto v = cube(f(-20, 20), f(-20, 20), f(-5, 40), f(0.1f, 10));
    const bool known = shadowVolumeBox(c, v.data(), 12, vp, 1600, 720, &b);
    for (int k = 0; k < 20; k++) {
      float w[8], sum = 0, p[3] = { };
      for (float& q : w) sum += q = f(0, 1);
      for (int i = 0; i < 24; i++) p[i % 3] += v[i] * w[i / 3] / sum;
      if (p[2] < 0.01f) continue;
      const float x = (p[0] / p[2] * 0.5f + 0.5f) * 1600, y = (0.5f - p[1] * (1600.0f / 720) / p[2] * 0.5f) * 720;
      if (x < 0 || y < 0 || x >= 1600 || y >= 720) continue;
      if (!known) continue;   // the pass covers everything then
      if (x < b.x0 || x >= b.x1 || y < b.y0 || y >= b.y1) { CHECK(!"a visible point outside its box"); return; }
    }
  }

  PassRect all, a = { 16, 16, 64, 64 }, e = { 32, 0, 96, 32 };
  CHECK(all.contains(a) && !a.contains(all) && !a.contains(e));
  a.add(e);
  CHECK(a.x0 == 16 && a.y0 == 0 && a.x1 == 96 && a.y1 == 64 && a.contains(e));
}

static void cores() {
  auto core = [] (const char* text) { std::istringstream s(text); return KeepAwake::busiestCore(s); };
  CHECK(core("           CPU0       CPU1       CPU4\n 10:  900  0  0  GICv3  arch_timer\n 95:  5  7  80  GICv3 mali-job\n 96: 1 90 2 GICv3 MALI-GPU\n") == 1);
  CHECK(core("  CPU0 CPU1 CPU4\n 95: 5 7 80 GICv3 Level mali\n") == 4);   // cores may be missing from the header
  CHECK(core("  CPU0 CPU1\n 95: 0 0 GICv3 mali\n") == -1);
  CHECK(core("  CPU0 CPU1\n 95: 5 7 GICv3 ufshcd\n") == -1);
  CHECK(core("") == -1);
  { KeepAwake idle; }                       // never started
  { KeepAwake k; for (int i = 0; i < 3; i++) k.frame(); }   // stops with its owner
}

static void formats() {
  auto stream = [] (uint32_t features) {
    std::vector<uint8_t> d;
    auto add = [&] (uint32_t id, uint32_t log, uint64_t v) {
      const uint32_t h = id << 2 | log;
      for (int i = 0; i < 4; i++) d.push_back(uint8_t(h >> 8 * i));
      for (int i = 0; i < 1 << log; i++) d.push_back(uint8_t(v >> 8 * i));
    };
    add(1, 1, 0x9002); add(3, 0, 1); add(25, 3, 0x770077); add(9, 2, features); add(10, 2, 0);
    return d;
  };
  auto yes = stream(0x380 | 0x16), no = stream(0x400016), some = stream(0x80);
  CHECK(MaliFormats::dxt(yes.data(), yes.size()) == MaliFormats::Yes);
  CHECK(MaliFormats::dxt(no.data(), no.size()) == MaliFormats::No);
  CHECK(MaliFormats::dxt(some.data(), some.size()) == MaliFormats::No);   // half of them is not enough
  CHECK(MaliFormats::dxt(yes.data(), 20) == MaliFormats::Unknown);        // cut off
  CHECK(MaliFormats::dxt(yes.data(), 0) == MaliFormats::Unknown);
}

// A decoder written from the format's bit fields, not from the encoder's helpers.
static int c8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static void decodeColor(const uint8_t* s, uint8_t out[16][4], bool punch) {
  const unsigned hi = unsigned(s[0]) << 24 | s[1] << 16 | s[2] << 8 | s[3], lo = unsigned(s[4]) << 24 | s[5] << 16 | s[6] << 8 | s[7];
  auto H = [&] (int p, int n) { return int(hi >> (p - 32) & ((1u << n) - 1)); };
  static const int M[8][4] = { {2,8,-2,-8},{5,17,-5,-17},{9,29,-9,-29},{13,42,-13,-42},{18,60,-18,-60},{24,80,-24,-80},{33,106,-33,-106},{47,183,-47,-183} };
  static const int D[8] = { 3,6,11,16,23,32,41,64 };
  if (!punch && !H(33, 1)) { std::printf("individual mode is not expected\n"); std::exit(1); }
  const bool opaque = !punch || H(33, 1);
  auto sg = [] (int v) { return v > 3 ? v - 8 : v; };
  const int r = H(59, 5), g = H(51, 5), b = H(43, 5), r2 = r + sg(H(56, 3)), g2 = g + sg(H(48, 3)), b2 = b + sg(H(40, 3));
  auto idx = [&] (int x, int y) { const int p = x * 4 + y; return int((lo >> (16 + p) & 1) * 2 + (lo >> p & 1)); };
  auto put = [&] (int x, int y, int R, int G, int B, int A) {
    uint8_t* o = out[y * 4 + x];
    o[0] = uint8_t(A ? c8(R) : 0); o[1] = uint8_t(A ? c8(G) : 0); o[2] = uint8_t(A ? c8(B) : 0); o[3] = uint8_t(A);
  };
  int paint[4][3]; bool th = false;
  if (r2 < 0 || r2 > 31) {          // T
    th = true;
    const int c1[3] = { (H(59, 2) << 2 | H(56, 2)) * 17, H(52, 4) * 17, H(48, 4) * 17 }, c2[3] = { H(44, 4) * 17, H(40, 4) * 17, H(36, 4) * 17 };
    const int d = D[H(34, 2) << 1 | H(32, 1)];
    for (int i = 0; i < 3; i++) { paint[0][i] = c1[i]; paint[1][i] = c2[i] + d; paint[2][i] = c2[i]; paint[3][i] = c2[i] - d; }
  } else if (g2 < 0 || g2 > 31) {   // H
    th = true;
    const int R1 = H(59, 4), G1 = H(56, 3) << 1 | H(52, 1), B1 = H(51, 1) << 3 | H(47, 3), R2 = H(43, 4), G2 = H(39, 4), B2 = H(35, 4);
    const int d = D[H(34, 1) << 2 | H(32, 1) << 1 | (R1 * 256 + G1 * 16 + B1 >= R2 * 256 + G2 * 16 + B2)];
    const int c1[3] = { R1 * 17, G1 * 17, B1 * 17 }, c2[3] = { R2 * 17, G2 * 17, B2 * 17 };
    for (int i = 0; i < 3; i++) { paint[0][i] = c1[i] + d; paint[1][i] = c1[i] - d; paint[2][i] = c2[i] + d; paint[3][i] = c2[i] - d; }
  } else if (b2 < 0 || b2 > 31) {   // planar
    auto e6 = [] (int v) { return v << 2 | v >> 4; }; auto e7 = [] (int v) { return v << 1 | v >> 6; };
    const int RO = e6(H(57, 6)), GO = e7(H(56, 1) << 6 | H(49, 6)), BO = e6(H(48, 1) << 5 | H(43, 2) << 3 | H(39, 3)), RH = e6(H(34, 5) << 1 | H(32, 1));
    const int GH = e7(lo >> 25 & 127), BH = e6(lo >> 19 & 63), RV = e6(lo >> 13 & 63), GV = e7(lo >> 6 & 127), BV = e6(lo & 63);
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++)
      put(x, y, (x * (RH - RO) + y * (RV - RO) + 4 * RO + 2) >> 2, (x * (GH - GO) + y * (GV - GO) + 4 * GO + 2) >> 2, (x * (BH - BO) + y * (BV - BO) + 4 * BO + 2) >> 2, 255);
    return;
  }
  const int B[2][3] = { { r, g, b }, { r2, g2, b2 } }, t[2] = { H(37, 3), H(34, 3) }; const bool flip = H(32, 1);
  for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
    const int i = idx(x, y), a = !opaque && i == 2 ? 0 : 255;
    if (th) { put(x, y, paint[i][0], paint[i][1], paint[i][2], a); continue; }
    const int q = flip ? y / 2 : x / 2, m = !opaque && i == 0 ? 0 : M[t[q]][i];
    int c[3]; for (int k = 0; k < 3; k++) c[k] = (B[q][k] << 3 | B[q][k] >> 2) + m;
    put(x, y, c[0], c[1], c[2], a);
  }
}
static void decodeAlpha(const uint8_t* s, uint8_t out[16]) {
  static const int T[16][8] = { {-3,-6,-9,-15,2,5,8,14},{-3,-7,-10,-13,2,6,9,12},{-2,-5,-8,-13,1,4,7,12},{-2,-4,-6,-13,1,3,5,12},{-3,-6,-8,-12,2,5,7,11},{-3,-7,-9,-11,2,6,8,10},{-4,-7,-8,-11,3,6,7,10},{-3,-5,-8,-11,2,4,7,10},
    {-2,-6,-8,-10,1,5,7,9},{-2,-5,-8,-10,1,4,7,9},{-2,-4,-8,-10,1,3,7,9},{-2,-5,-7,-10,1,4,6,9},{-3,-4,-7,-10,2,3,6,9},{-1,-2,-3,-10,0,1,2,9},{-4,-6,-8,-9,3,5,7,8},{-3,-5,-7,-9,2,4,6,8} };
  unsigned long long b = 0; for (int i = 2; i < 8; i++) b = b << 8 | s[i];
  for (int p = 0; p < 16; p++) out[(p & 3) * 4 + (p >> 2)] = uint8_t(c8(s[0] + T[s[1] & 15][b >> (45 - 3 * p) & 7] * (s[1] >> 4)));
}
static void dxtAlpha(const uint8_t* s, uint8_t out[16]) {
  const int a = s[0], b = s[1]; unsigned long long v = 0; for (int i = 7; i > 1; i--) v = v << 8 | s[i];
  for (int i = 0; i < 16; i++) {
    const int k = v >> (3 * i) & 7;
    const double r = k == 0 ? a : k == 1 ? b : a > b ? ((8 - k) * a + (k - 1) * b) / 7.0 : k == 6 ? 0 : k == 7 ? 255 : ((6 - k) * a + (k - 1) * b) / 5.0;
    out[i] = uint8_t(r + 0.5);
  }
}
static void dxtColor(const uint8_t* s, uint8_t out[16][4]) {
  const int e[2] = { s[0] | s[1] << 8, s[2] | s[3] << 8 }; double c[4][4];
  for (int i = 0; i < 2; i++) { const int r = e[i] >> 11, g = e[i] >> 5 & 63, l = e[i] & 31; c[i][0] = r << 3 | r >> 2; c[i][1] = g << 2 | g >> 4; c[i][2] = l << 3 | l >> 2; c[i][3] = 255; }
  for (int k = 0; k < 4; k++) { const bool four = e[0] > e[1]; c[2][k] = four ? (2 * c[0][k] + c[1][k]) / 3 : (c[0][k] + c[1][k]) / 2; c[3][k] = four ? (c[0][k] + 2 * c[1][k]) / 3 : 0; }
  for (int i = 0; i < 16; i++) for (int k = 0; k < 4; k++) out[i][k] = uint8_t(c[s[4 + i / 4] >> (2 * (i % 4)) & 3][k] + 0.5);
}

static void etc2() {
  std::srand(1);
  auto rnd = [] { return uint8_t(std::rand() >> 4); };
  auto run = [&] (const char* name, double least, auto fill) {
    double sum = 0; long n = 0; int wrongAlpha = 0;
    for (int i = 0; i < 65536; i++) {
      uint8_t b[8], d[8], x[16][4], y[16][4];
      for (auto& v : b) v = rnd();
      fill(b, i);
      Etc2::bc1(d, b); decodeColor(d, x, true); dxtColor(b, y);
      for (int p = 0; p < 16; p++) {
        wrongAlpha += x[p][3] != y[p][3];
        for (int k = 0; k < 3; k++) { const int e = x[p][k] - y[p][k]; sum += e * e; n++; }
      }
    }
    const double psnr = sum ? 10 * std::log10(255.0 * 255 * n / sum) : 99;
    std::printf("%s: %.1f dB, wrong alpha %d\n", name, psnr, wrongAlpha);
    CHECK(wrongAlpha == 0); CHECK(psnr >= least);
  };
  auto order = [] (uint8_t* b, bool four) { if (((b[0] | b[1] << 8) > (b[2] | b[3] << 8)) != four) { std::swap(b[0], b[2]); std::swap(b[1], b[3]); } };
  run("random blocks, four colours", 20, [&] (uint8_t* b, int) { order(b, true); });
  run("random blocks, 1-bit alpha", 15, [&] (uint8_t* b, int) { order(b, false); });
  run("solid colours", 40, [] (uint8_t* b, int i) { b[0] = b[2] = uint8_t(i); b[1] = b[3] = uint8_t(i >> 8); b[4] = b[5] = b[6] = b[7] = 0; });

  double sum = 0; long n = 0;
  for (int i = 0; i < 50000; i++) {
    uint8_t b[16], d[16], x[16], y[16]; for (auto& v : b) v = rnd();
    if (i % 4 == 0) b[1] = uint8_t(b[0] + i % 13);
    Etc2::bc3(d, b); decodeAlpha(d, x); dxtAlpha(b, y);
    for (int k = 0; k < 16; k++) { const int q = x[k] - y[k]; sum += q * q; n++; }
  }
  const double alpha = 10 * std::log10(255.0 * 255 * n / sum);
  std::printf("DXT5 alpha: %.1f dB\n", alpha);
  CHECK(alpha >= 30);

  // The pool gives what one thread gives, with a row pitch larger than the row.
  for (bool bc1 : { true, false }) {
    const uint32_t w = 67, h = 45, size = bc1 ? 8 : 16, pitch = w * size + 24;
    std::vector<uint8_t> src(size_t(pitch) * h * 2), a(size_t(w) * h * 2 * size), b(a.size());
    for (auto& v : src) v = rnd();
    for (int again = 0; again < 50; again++) {
      std::fill(a.begin(), a.end(), uint8_t(0));
      Etc2Pool::convert(a.data(), src.data(), w, h, 2, pitch, size_t(pitch) * h, bc1);
      for (uint32_t z = 0; z < 2; z++) for (uint32_t y = 0; y < h; y++)
        Etc2::image(&b[size_t(z * h + y) * w * size], &src[size_t(z * h + y) * pitch], w, 1, 1, pitch, 0, bc1);
      if (a != b) { CHECK(!"the pool's result differs"); break; }
      // In the background: several at once, finished in another order, their source gone right after the start.
      std::vector<uint8_t> out[6]; std::shared_ptr<Etc2Pool::Job> jobs[6];
      for (int i = 0; i < 6; i++) {
        std::vector<uint8_t> gone = src; out[i].assign(a.size(), uint8_t(0));
        jobs[i] = Etc2Pool::start(out[i].data(), gone.data(), w, h, 2, pitch, size_t(pitch) * h, bc1);
        std::fill(gone.begin(), gone.end(), uint8_t(0));
      }
      bool same = true;
      for (int i : { 3, 0, 5, 1, 4, 2 }) { if (jobs[i]) Etc2Pool::finish(*jobs[i]); same &= out[i] == b; }
      if (!same) { CHECK(!"a conversion in the background differs"); break; }
    }
  }
}

int main() {
  tuning(); boxes(); cores(); formats(); etc2();
  std::printf(failures ? "%d failed\n" : "ok\n", failures);
  return failures != 0;
}
