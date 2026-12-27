/* The 64-bit bridge's texture lock: a managed or system-memory surface locked D3DLOCK_READONLY still takes the
 * guest's writes back on unlock, and its native lock is not read-only, as on Windows (whose lock hands out the
 * texture's own memory); a default-pool surface locked read-only keeps its contents. Built with the NDK clang++ for
 * aarch64 against DXVK's headers and the generated bridge_metadata.inc (build/dxvk), run on a device:
 *   clang++ --target=aarch64-linux-android29 -std=c++17 -I build/src/dxvk/include/native/windows
 *     -I build/src/dxvk/include/native/directx -I build/src/dxvk/include/vulkan/include -I build/dxvk
 *     tests/test_dxvk_bridge64_texture_lock.cpp -landroid -o test_dxvk_bridge64_texture_lock */
#include "../dxvk/bridge64.cpp"
#include <cassert>

static std::vector<uint8_t> fixture_memory(1u << 20, 0xa5);
static uint64_t fixture_next = 4096;
extern "C" void *void_dxvk64_guest_memory(uint64_t va, uint64_t n, int) {
  if (!va || va + n > fixture_memory.size()) throw std::runtime_error("fixture guest bounds");
  return fixture_memory.data() + va;
}
extern "C" uint64_t void_dxvk64_guest_alloc(uint64_t n) { uint64_t v = fixture_next; fixture_next = (fixture_next + n + 15) & ~15ull; return v; }
static uint64_t fixture_freed;
extern "C" void void_dxvk64_guest_free(uint64_t va) { fixture_freed = va; }
extern "C" void void_dxvk64_host_log(const char *s) { puts(s); }
extern "C" void *void_dxvk64_unwrap_guest(uint64_t) { return nullptr; }
extern "C" uint64_t void_dxvk64_wrap_native(unsigned, void *) { return 0; }
extern "C" void *void_dxvk_native_window() { return nullptr; }
extern "C" void void_android_frame_presented() {}
extern "C" void void_perf_frame_end(uint32_t) {}
extern "C" void void_input_set_screen_size(int, int) {}
extern "C" int void_android_render_ready() { return 1; }
extern "C" void void_android_window_ack(uint32_t) {}
extern "C" void *void_android_window_current(uint32_t *serial, int) { *serial = 1; return nullptr; }
extern "C" uint64_t void_lock_wait_ns() { return 0; }
extern "C" void void_native_worker_affinity_begin() {}
extern "C" void void_native_worker_affinity_end() {}
extern "C" int void_native_worker_affinity_apply() { return 1; }

class FixtureSurface final : public IDirect3DSurface9 {
public:
  D3DPOOL pool; DWORD lock_flags = 0; bool locked = false; std::array<uint8_t, 4 * 4 * 4> data{};
  explicit FixtureSurface(D3DPOOL p) : pool(p) { for (unsigned i = 0; i < data.size(); i++) data[i] = uint8_t(i); }
  HRESULT QueryInterface(REFIID, void **out) override { if (out) *out = nullptr; return E_NOINTERFACE; }
  ULONG AddRef() override { return 2; }
  ULONG Release() override { return 1; }
  HRESULT GetDevice(IDirect3DDevice9 **) override { return E_FAIL; }
  HRESULT SetPrivateData(REFGUID, const void *, DWORD, DWORD) override { return E_NOTIMPL; }
  HRESULT GetPrivateData(REFGUID, void *, DWORD *) override { return E_NOTIMPL; }
  HRESULT FreePrivateData(REFGUID) override { return E_NOTIMPL; }
  DWORD SetPriority(DWORD) override { return 0; }
  DWORD GetPriority() override { return 0; }
  void PreLoad() override {}
  D3DRESOURCETYPE GetType() override { return D3DRTYPE_SURFACE; }
  HRESULT GetContainer(REFIID, void **) override { return E_NOINTERFACE; }
  HRESULT GetDesc(D3DSURFACE_DESC *d) override {
    memset(d, 0, sizeof *d); d->Format = D3DFMT_A8R8G8B8; d->Type = D3DRTYPE_SURFACE; d->Pool = pool; d->Width = 4; d->Height = 4; return 0;
  }
  HRESULT LockRect(D3DLOCKED_RECT *out, const RECT *, DWORD flags) override {
    if (locked) return D3DERR_INVALIDCALL;
    locked = true; lock_flags = flags; out->Pitch = 16; out->pBits = data.data(); return 0;
  }
  HRESULT UnlockRect() override { if (!locked) return D3DERR_INVALIDCALL; locked = false; return 0; }
  HRESULT GetDC(HDC *) override { return E_NOTIMPL; }
  HRESULT ReleaseDC(HDC) override { return E_NOTIMPL; }
};

/* Lock read-only, overwrite every byte the guest sees, unlock: returns whether the native pixels changed. */
static bool writes_stick(FixtureSurface &s) {
  uint64_t out = void_dxvk64_guest_alloc(sizeof(GuestLockedRect));
  const uint64_t lock[] = { out, 0, D3DLOCK_READONLY };
  Context c{ Kind::IDirect3DSurface9, &s, 13, lock };
  assert(!texture_lock(c, false) && s.locked);
  auto &r = *memory<GuestLockedRect>(out, 1, true);
  assert(r.pitch == 16 && memory<uint8_t>(r.bits, 64)[5] == 5);              /* the current pixels are copied in */
  memset(memory<uint8_t>(r.bits, 64, true), 0x77, 64);
  const uint64_t unlock[] = { 0 };
  Context u{ Kind::IDirect3DSurface9, &s, 14, unlock };
  assert(!texture_lock(u, true) && !s.locked && mappings.empty());
  return s.data[5] == 0x77;
}

/* The guest may write a texel past the locked rect, in the row and the column after it (a glyph's border): those
 * bytes fall inside the lock's own allocation and never reach the surface; unlock frees the allocation's start. */
static void border_writes_stay_inside() {
  FixtureSurface s(D3DPOOL_MANAGED);
  uint64_t out = void_dxvk64_guest_alloc(sizeof(GuestLockedRect));
  const uint64_t lock[] = { out, 0, 0 };
  Context c{ Kind::IDirect3DSurface9, &s, 13, lock };
  uint64_t base = fixture_next;
  assert(!texture_lock(c, false));
  auto &r = *memory<GuestLockedRect>(out, 1, true);
  uint64_t margin = r.bits - base, length = 16 * 3 + 16, end = fixture_next;
  assert(margin >= 16 + 16 && r.bits + length + 16 + 16 <= end);       /* a pitch and a texel on each side */
  assert(r.bits - 16 - 4 >= base && r.bits % 16 == 0);
  assert(memory<uint8_t>(r.bits - 1, 1)[0] == 0 && memory<uint8_t>(r.bits + length, 1)[0] == 0);   /* margins zeroed */
  memory<uint8_t>(r.bits + 16 * 4 + 4, 1, true)[0] = 0x55;              /* the corner past the last texel */
  memory<uint8_t>(r.bits - 16 - 4, 1, true)[0] = 0x55;                  /* the corner before the first */
  const uint64_t unlock[] = { 0 };
  Context u{ Kind::IDirect3DSurface9, &s, 14, unlock };
  assert(!texture_lock(u, true) && fixture_freed == base && mappings.empty());
  assert(s.data[63] == 63 && s.data[0] == 0);                            /* the surface is unchanged */
}

int main() {
  border_writes_stay_inside();
  FixtureSurface managed(D3DPOOL_MANAGED), sysmem(D3DPOOL_SYSTEMMEM), gpu(D3DPOOL_DEFAULT);
  assert(writes_stick(managed) && !(managed.lock_flags & D3DLOCK_READONLY));
  assert(writes_stick(sysmem) && !(sysmem.lock_flags & D3DLOCK_READONLY));
  assert(!writes_stick(gpu) && (gpu.lock_flags & D3DLOCK_READONLY));
  puts("PASS read-only texture locks: managed and system-memory writes kept, default pool untouched");
  return 0;
}
