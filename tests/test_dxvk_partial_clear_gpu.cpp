/* Random clears of parts of targets, draws, copies, fills and reads on a real GPU through native DXVK, every pixel
 * compared with a model on the CPU. Clears may wait for the next draw on PanVK (ClearHold in dxvk/panvk_device.inc);
 * whatever uses a target in between has to find it cleared. No window. Arguments: driver library or "", seed, steps. */
#include <d3d9.h>
#include <dlfcn.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

static const int S = 128, Colors = 3, Depths = 2;
static int failures;
static void ok(HRESULT hr, const char* what) { if (FAILED(hr)) { printf("FAIL %s %08x\n", what, unsigned(hr)); if (++failures > 20) exit(1); } }

int main(int argc, char** argv) {
  setenv("DXVK_WSI_DRIVER", "Android", 1); setenv("DXVK_FORCE_WINDOWED", "1", 1);
  // The pipelines DXVK links quickly for the first draws write zero on some PanVK builds. Not what this tests.
  setenv("DXVK_CONFIG", "dxvk.enableGraphicsPipelineLibrary=False", 0);
  void* library = dlopen("libdxvk_d3d9.so", RTLD_NOW | RTLD_LOCAL);
  if (!library) { puts(dlerror()); return 2; }
  if (argc > 1 && *argv[1]) {
    void* driver = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    void* get = driver ? dlsym(driver, "vk_icdGetInstanceProcAddr") : nullptr;
    if (driver && !get) {   // Android's driver interface: module "HMI", its open method, then a device with the entry point
      struct Module; struct Methods { int (*open)(const Module*, const char*, void**); };
      struct Module { uint32_t tag; uint16_t api, hal; const char *id, *name, *author; Methods* methods; };
      struct Device { uint32_t tag, version; void* module; uint64_t reserved[12]; int (*close)(void*); void *extensions, *create, *get; };
      auto* module = static_cast<Module*>(dlsym(driver, "HMI")); void* device = nullptr;
      if (module && !module->methods->open(module, "vk0", &device) && device) get = static_cast<Device*>(device)->get;
    }
    auto set = reinterpret_cast<void (*)(void*)>(dlsym(library, "void_dxvk_set_vulkan_loader"));
    if (!get || !set) { printf("FAIL driver %s\n", driver ? "entry point" : dlerror()); return 2; }
    set(get);
  }
  auto create = reinterpret_cast<IDirect3D9* (*)(UINT)>(dlsym(library, "Direct3DCreate9"));
  IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
  if (!d3d) { puts("FAIL Direct3DCreate9"); return 2; }
  D3DADAPTER_IDENTIFIER9 id{}; d3d->GetAdapterIdentifier(0, 0, &id); printf("%s\n", id.Description);
  D3DPRESENT_PARAMETERS pp{}; pp.BackBufferWidth = pp.BackBufferHeight = S; pp.BackBufferFormat = D3DFMT_A8R8G8B8; pp.BackBufferCount = 1;
  pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.Windowed = TRUE; pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
  IDirect3DDevice9* dev = nullptr;
  ok(d3d->CreateDevice(0, D3DDEVTYPE_HAL, nullptr, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev), "CreateDevice"); if (!dev) return 2;

  IDirect3DTexture9* tex[Colors]; IDirect3DSurface9 *color[Colors], *depth[Depths], *back;
  std::vector<DWORD> c[Colors]; std::vector<float> z[Depths];
  for (int i = 0; i < Colors; i++) {
    ok(dev->CreateTexture(S, S, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &tex[i], nullptr), "CreateTexture");
    ok(tex[i]->GetSurfaceLevel(0, &color[i]), "GetSurfaceLevel"); ok(dev->ColorFill(color[i], nullptr, 0), "ColorFill"); c[i].assign(S * S, 0);
  }
  D3DVIEWPORT9 all{0, 0, DWORD(S), DWORD(S), 0, 1};
  for (int i = 0; i < Depths; i++) {
    ok(dev->CreateDepthStencilSurface(S, S, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, TRUE, &depth[i], nullptr), "CreateDepth"); z[i].assign(S * S, 1);
    ok(dev->SetRenderTarget(0, color[0]), "SetRenderTarget"); ok(dev->SetDepthStencilSurface(depth[i]), "SetDepth");
    ok(dev->Clear(0, nullptr, D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, 0, 1, 0), "Clear");
  }
  ok(dev->CreateOffscreenPlainSurface(S, S, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &back, nullptr), "CreateReadback");
  dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); dev->SetRenderState(D3DRS_LIGHTING, FALSE); dev->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
  dev->SetRenderState(D3DRS_ZENABLE, TRUE); dev->SetRenderState(D3DRS_ZWRITEENABLE, TRUE); dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
  for (auto s : { D3DSAMP_MINFILTER, D3DSAMP_MAGFILTER }) dev->SetSamplerState(0, s, D3DTEXF_POINT);

  const unsigned seed = argc > 2 ? atoi(argv[2]) : 1; const int steps = argc > 3 ? atoi(argv[3]) : 20000;
  struct Vertex { float x, y, z, w; DWORD c; float u, v; };
  auto draw = [&] (const RECT& q, float d, DWORD col, int from) {
    dev->SetTexture(0, from < 0 ? nullptr : tex[from]);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1); dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, from < 0 ? D3DTA_DIFFUSE : D3DTA_TEXTURE); dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, from < 0 ? D3DTA_DIFFUSE : D3DTA_TEXTURE);
    Vertex v[4];
    for (int i = 0; i < 4; i++) { float x = float(i & 1 ? q.right : q.left), y = float(i & 2 ? q.bottom : q.top); v[i] = { x - 0.5f, y - 0.5f, d, 1, col, x / S, y / S }; }
    ok(dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vertex)), "Draw"); dev->SetTexture(0, nullptr);
  };
  dev->SetRenderTarget(0, color[0]); dev->SetDepthStencilSurface(depth[0]); dev->BeginScene();
  std::mt19937 r(seed); auto n = [&] (int k) { return int(r() % unsigned(k)); };
  auto rect = [&] { int a = n(S), b = n(S), x = 1 + n(S - a), y = 1 + n(S - b); if (!n(6)) a = b = 0, x = y = S; return RECT{ a, b, a + x, b + y }; };
  int rt = 0, ds = 0, count[8] = {}; size_t compared = 0;
  auto compare = [&] (int i, int step) {
    ok(dev->GetRenderTargetData(color[i], back), "GetRenderTargetData"); D3DLOCKED_RECT l{}; ok(back->LockRect(&l, nullptr, D3DLOCK_READONLY), "LockRect");
    int wrong = 0, at = 0;
    for (int y = 0; l.pBits && y < S; y++) for (int x = 0; x < S; x++) if (reinterpret_cast<DWORD*>(static_cast<char*>(l.pBits) + y * l.Pitch)[x] != c[i][y * S + x]) { wrong++; at = y * S + x; }
    if (wrong && failures++ < 20) printf("FAIL step %d target %d: %d wrong pixels, one at %d,%d is %08x, not %08x\n", step, i, wrong, at % S, at / S,
      unsigned(reinterpret_cast<DWORD*>(static_cast<char*>(l.pBits) + at / S * l.Pitch)[at % S]), unsigned(c[i][at]));
    back->UnlockRect(); compared++; if (wrong) exit((printf("FAIL seed %u\n", seed), 1));
  };
  IDirect3DQuery9* event = nullptr; ok(dev->CreateQuery(D3DQUERYTYPE_EVENT, &event), "CreateQuery");
  auto flush = [&] { event->Issue(D3DISSUE_END); BOOL done = FALSE; event->GetData(&done, sizeof done, D3DGETDATA_FLUSH); };
  dev->SetRenderTarget(0, color[rt]); dev->SetDepthStencilSurface(depth[ds]);
  for (int step = 0; step < steps; step++) {
    const int op = n(20); const RECT q = rect(); const DWORD col = (r() & 0xffffffu) | 0xff000000u;
    if (op < 7) {                                   // clear a part: colour, depth or both
      const int what = n(3); const float v = n(9) / 8.0f; count[0]++;
      D3DVIEWPORT9 vp{ DWORD(q.left), DWORD(q.top), DWORD(q.right - q.left), DWORD(q.bottom - q.top), 0, 1 };
      ok(dev->SetViewport(&vp), "SetViewport");
      ok(dev->Clear(0, nullptr, what == 0 ? D3DCLEAR_TARGET : what == 1 ? D3DCLEAR_ZBUFFER : D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL, col, v, 0), "Clear part");
      for (int y = q.top; y < q.bottom; y++) for (int x = q.left; x < q.right; x++) { if (what != 1) c[rt][y * S + x] = col; if (what) z[ds][y * S + x] = v; }
      if (n(2)) dev->SetViewport(&all);
    } else if (op < 13) {                           // draw a rectangle, plain or with the picture of another target
      const int from = n(3) ? -1 : (rt + 1 + n(Colors - 1)) % Colors; const float d = (1 + 2 * n(8)) / 16.0f; const bool test = n(3); count[1]++;
      dev->SetRenderState(D3DRS_ZENABLE, test); dev->SetRenderState(D3DRS_ZWRITEENABLE, test);
      D3DVIEWPORT9 vp = all; if (n(2)) vp = { DWORD(q.left), DWORD(q.top), DWORD(q.right - q.left), DWORD(q.bottom - q.top), 0, 1 };
      ok(dev->SetViewport(&vp), "SetViewport"); draw(q, d, col, from);
      for (int y = q.top; y < q.bottom; y++) for (int x = q.left; x < q.right; x++) { const int p = y * S + x; if (!test || d <= z[ds][p]) { if (test) z[ds][p] = d; c[rt][p] = from < 0 ? col : c[from][p]; } }
    } else if (op < 16) {                           // other targets
      rt = n(Colors); ds = n(Depths); dev->SetRenderTarget(0, color[rt]); dev->SetDepthStencilSurface(depth[ds]); count[2]++;
    } else if (op == 16) {                          // copy, whole or a part
      const int a = n(Colors), b = (a + 1 + n(Colors - 1)) % Colors; ok(dev->StretchRect(color[a], &q, color[b], &q, D3DTEXF_NONE), "StretchRect"); count[3]++;
      for (int y = q.top; y < q.bottom; y++) for (int x = q.left; x < q.right; x++) c[b][y * S + x] = c[a][y * S + x];
    } else if (op == 17) {                          // fill
      const int a = n(Colors); ok(dev->ColorFill(color[a], &q, col), "ColorFill"); count[4]++;
      for (int y = q.top; y < q.bottom; y++) for (int x = q.left; x < q.right; x++) c[a][y * S + x] = col;
    } else if (op == 18) { if (!n(4)) compare(n(Colors), step), count[5]++; }
    else if (!n(8)) { dev->EndScene(); flush(); dev->BeginScene(); count[6]++; }
  }
  for (int i = 0; i < Colors; i++) compare(i, steps);
  printf("%s seed %u: %d part clears, %d draws, %d target changes, %d copies, %d fills, %zu pictures compared, %d submissions\n",
    failures ? "FAIL" : "PASS", seed, count[0], count[1], count[2], count[3], count[4], compared, count[6]);
  fflush(stdout); _exit(failures ? 1 : 0);
}
