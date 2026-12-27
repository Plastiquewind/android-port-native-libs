/* Runs the Direct3D 8 bridge's own shader_code and effective_flags (actual.inc, cut from bridge8.cpp). */
#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <vector>
typedef unsigned long DWORD;
enum { D3DSIO_DEF = 81, D3DUSAGE_DYNAMIC = 0x200, D3DLOCK_DISCARD = 0x2000 };
static std::vector<uint32_t> code;
static size_t counted;
template<class T> T &ref(uint32_t va) { return *reinterpret_cast<T *>(&code.at((va - 0x1000) / 4)); }
template<class T> T *memory(uint32_t va, size_t count) { counted = count; return reinterpret_cast<T *>(&code.at((va - 0x1000) / 4)); }
#include "actual.inc"
static int failures;
static void length(const char *name, std::vector<uint32_t> tokens) {
    code = tokens; counted = 0;
    try { shader_code(0x1000); } catch (const std::exception &e) { printf("%s: %s\n", name, e.what()); }
    if (counted != tokens.size()) { printf("%s: %zu tokens, expected %zu\n", name, counted, tokens.size()); ++failures; }
}
int main() {
    const uint32_t ps = 0xffff0104u, vs = 0xfffe0101u, end = 0x0000ffffu, reg = 0xa00f0000u;
    length("plain", {ps, 1, 0x800f0000u, 0x80e40000u, end});
    length("comment holding an end marker", {vs, 0x0002fffeu, end, end, 1, 0x800f0000u, 0x90e40000u, end});
    length("constant that looks like a comment", {ps, 81, reg, 0x3f7ffffeu, 0, 0, 0x3f800000u, end});
    length("constant that looks like an end marker", {ps, 81, reg, end, end, 0, 0, end});
    const uint32_t discard = D3DLOCK_DISCARD;
    if (effective_flags(discard | 1, D3DUSAGE_DYNAMIC) != (discard | 1) || effective_flags(discard | 1, 0) != 1) { puts("lock flags"); ++failures; }
    return failures != 0;
}
