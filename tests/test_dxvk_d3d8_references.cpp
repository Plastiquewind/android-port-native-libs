/* Runs CreatePixelShader, DeletePixelShader, CreateStateBlock and DeleteStateBlock of DXVK's Direct3D 8 device (actual.inc, cut
 * from the source that is built) with DXVK's own Com pointer, on objects that count their references. */
#include <cstdio>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
typedef unsigned long DWORD;
typedef long HRESULT;
#define STDMETHODCALLTYPE
#define likely(x) (x)
#define unlikely(x) (x)
#define SUCCEEDED(x) ((x) >= 0)
enum : long { D3D_OK = 0, D3DERR_INVALIDCALL = -1 };
enum D3DSTATEBLOCKTYPE { D3DSBT_ALL = 1 };
static int alive;                                          /* objects with a reference: each holds the Direct3D 9 device */
struct Counted {
    int references = 1;
    Counted() { ++alive; }
    void AddRef() { ++references; }
    void Release() { if (!--references) { --alive; delete this; } }
    void AddRefPrivate() { }
    void ReleasePrivate() { }
};
#include "com.inc"
namespace d3d9 {
    struct IDirect3DPixelShader9 : Counted { };
    struct IDirect3DStateBlock9 : Counted { };
    enum D3DSTATEBLOCKTYPE { };
    struct Device {
        HRESULT CreatePixelShader(const DWORD *, IDirect3DPixelShader9 **out) { *out = new IDirect3DPixelShader9; return D3D_OK; }
        HRESULT CreateStateBlock(D3DSTATEBLOCKTYPE, IDirect3DStateBlock9 **out) { *out = new IDirect3DStateBlock9; return D3D_OK; }
    };
}
using dxvk::Com;
struct Logger { static void err(const char *) { } };
struct D3D8DeviceLock { };
struct D3D8Device;
struct D3D8StateBlock {
    Com<d3d9::IDirect3DStateBlock9> block;
    D3D8StateBlock(D3D8Device *, D3DSTATEBLOCKTYPE, Com<d3d9::IDirect3DStateBlock9> &&b) : block(std::move(b)) { }
};
static DWORD getShaderHandle(size_t index) { return DWORD(index * 2 + 1); }
static DWORD getShaderIndex(DWORD handle) { return handle / 2; }
struct D3D8Device {
    d3d9::Device device;
    std::vector<Com<d3d9::IDirect3DPixelShader9>> m_pixelShaders;
    std::unordered_map<DWORD, D3D8StateBlock> m_stateBlocks;
    DWORD m_token = 0;
    d3d9::Device *GetD3D9() { return &device; }
    D3D8DeviceLock LockDevice() { return {}; }
    bool ShouldRecord() { return false; }
    HRESULT CreatePixelShader(const DWORD *, DWORD *);
    HRESULT DeletePixelShader(DWORD);
    HRESULT CreateStateBlock(D3DSTATEBLOCKTYPE, DWORD *);
    HRESULT DeleteStateBlock(DWORD);
};
static d3d9::IDirect3DPixelShader9 *getPixelShaderPtr(D3D8Device *d, DWORD handle) { return d->m_pixelShaders[getShaderIndex(handle)].ptr(); }
#include "actual.inc"
static int failures;
static void expect(const char *what, int objects) {
    if (alive != objects) { printf("%s: %d objects alive, expected %d\n", what, alive, objects); ++failures; }
}
int main() {
    const DWORD code = 0;
    DWORD shader, block;
    {
        D3D8Device d;
        d.CreatePixelShader(&code, &shader); expect("pixel shader made", 1);
        d.DeletePixelShader(shader); expect("pixel shader deleted", 0);
        d.CreateStateBlock(D3DSBT_ALL, &block); expect("state block made", 1);
        d.DeleteStateBlock(block); expect("state block deleted", 0);
        d.CreatePixelShader(&code, &shader);
        d.CreateStateBlock(D3DSBT_ALL, &block); expect("both made", 2);
    }
    expect("device gone", 0);
    return failures != 0;
}
