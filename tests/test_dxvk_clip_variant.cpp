/* DXVK's D3D9 vertex shader compiler with and without clip distances (tools/build_dxvk.py: the
 * variant bound while D3DRS_CLIPPLANEENABLE is 0). A vs_3_0 shader is compiled by the built DXSO
 * compiler (build/dxvk/src/dxso/libdxso.a) both ways; the SPIR-V must keep its Position output
 * either way, and have a ClipDistance output only in the normal variant.
 * Built and run on a device by tests/test_dxvk_clip_variant.py. Prints one line per variant:
 * "<name>: position N clip N words N". */
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "dxso/dxso_module.h"
#include "dxso/dxso_reader.h"
#include "d3d9/d3d9_constant_layout.h"
#include "util/log/log.h"

namespace dxvk {
  Logger Logger::s_instance("dxvk-clip-variant.log");
}

namespace {

  // vs_3_0, as d3dcompiler emits it (without the constant table comment)
  //   dcl_position v0
  //   dcl_position o0
  //   mov o0, v0
  const uint32_t g_vs30[] = {
    0xfffe0300u,
    0x0200001fu, 0x80000000u, 0x900f0000u,
    0x0200001fu, 0x80000000u, 0xe00f0000u,
    0x02000001u, 0xe00f0000u, 0x90e40000u,
    0x0000ffffu,
  };

  struct Builtins { uint32_t position = 0, clip = 0, words = 0; };

  Builtins compile(bool noClipDistances) {
    dxvk::DxsoReader reader(reinterpret_cast<const char*>(g_vs30));
    dxvk::DxsoModule module(reader);
    dxvk::DxsoAnalysisInfo analysis = module.analyze();

    dxvk::DxsoModuleInfo info = { };
    info.options.strictConstantCopies = false;
    info.options.d3d9FloatEmulation = dxvk::D3D9FloatEmulation::Enabled;
    info.options.strictPow = true;
    info.options.shaderModel = 3;
    info.options.invariantPosition = true;
    info.options.noClipDistances = noClipDistances;
    info.options.forceSamplerTypeSpecConstants = false;
    info.options.forceSampleRateShading = false;
    info.options.vertexFloatConstantBufferAsSSBO = false;
    info.options.robustness2Supported = true;
    info.options.drefScaling = 0;

    dxvk::D3D9ConstantLayout layout = { };
    layout.floatCount = 256;
    layout.intCount = 16;
    layout.boolCount = 16;
    layout.bitmaskCount = 1;

    auto shader = module.compile(info, noClipDistances ? "vs_noclip" : "vs", analysis, layout);
    std::stringstream stream;
    shader->dump(stream);
    std::string bytes = stream.str();
    std::vector<uint32_t> code(bytes.size() / 4);
    std::memcpy(code.data(), bytes.data(), code.size() * 4);

    Builtins result;
    result.words = uint32_t(code.size());
    // OpDecorate %id BuiltIn <builtin>: opcode 71, decoration BuiltIn 11; Position 0, ClipDistance 3.
    for (size_t i = 5; i < code.size(); ) {
      uint32_t count = code[i] >> 16, op = code[i] & 0xffffu;
      if (!count)
        break;
      if (op == 71 && count == 4 && code[i + 2] == 11) {
        result.position += code[i + 3] == 0;
        result.clip += code[i + 3] == 3;
      }
      i += count;
    }
    return result;
  }

}

int main() {
  for (bool noClip : { false, true }) {
    Builtins b = compile(noClip);
    std::printf("%s: position %u clip %u words %u\n", noClip ? "noclip" : "normal", b.position, b.clip, b.words);
  }
  return 0;
}
