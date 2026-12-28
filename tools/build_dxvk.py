"""DXVK Native D3D9 with the port's Android WSI, and the port's x86 ABI adapter (the bridge).

DXVK is built from upstream REVISION (fetched by tools/fetch_sources.py into build/src/dxvk, every file checked
against dependencies-dxvk.json) with the overlays below and dxvk/wsi_android.cpp, using meson and glslang
from build/host-tools (python/ with mesonbuild, glslang/bin; also fetched). The bridge is compiled with the NDK."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import panvk_overlay
import toolchain as local_paths

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "build/src/dxvk"   # fetched at the pinned revision (tools/fetch_sources.py)
WORK = ROOT / "build/dxvk-source"
OUT = ROOT / "build/dxvk"
REVISION = "0cf05780abd7250c2cd713b7749cf32180157cf5"
SDK = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk"))
NDK = SDK / "ndk/27.2.12479018"
LLVM = NDK / "toolchains/llvm/prebuilt/windows-x86_64/bin"
OVERLAY_TEXT = {}

def direct3d8():
    """Whether the game that holds this repository draws with Direct3D 8: "direct3d8": true in its android/game/build.json."""
    path = local_paths.GAME / "android/game/build.json"
    return path.is_file() and json.loads(path.read_text(encoding="utf-8")).get("direct3d8", False) is True

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def write(path, value):
    data = value.encode() if isinstance(value, str) else value
    path.parent.mkdir(parents=True, exist_ok=True)
    if not path.exists() or path.read_bytes() != data:
        path.write_bytes(data)

def replace(path, before, after):
    value = OVERLAY_TEXT.get(path)
    if value is None:
        value = (SOURCE / path.relative_to(WORK)).read_text(encoding="utf-8")
    if value.count(before) != 1:
        raise ValueError(f"DXVK overlay context mismatch: {path}: {before[:80]}")
    OVERLAY_TEXT[path] = value.replace(before, after)

def replace_all(path, before, after, count):
    value = OVERLAY_TEXT.get(path)
    if value is None:
        value = (SOURCE / path.relative_to(WORK)).read_text(encoding="utf-8")
    if value.count(before) != count:
        raise ValueError(f"DXVK overlay context mismatch: {path}: {before[:80]}")
    OVERLAY_TEXT[path] = value.replace(before, after)

def run(args, **kwargs):
    print(subprocess.list2cmdline([str(x) for x in args]), flush=True)
    subprocess.run([str(x) for x in args], check=True, **kwargs)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=6)
    parser.add_argument("--host-tools", type=Path, default=ROOT / "build/host-tools",
                        help="a folder with python/ (mesonbuild) and glslang/bin (tools/fetch_sources.py makes it)")
    args = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    pins = json.loads((ROOT / "dependencies-dxvk.json").read_text())
    if True:
        if not (SOURCE / "meson.build").is_file():
            raise SystemExit("DXVK sources missing: run python tools/fetch_sources.py")
        pristine = {}
        for name, expected in pins["source_files"].items():
            path = SOURCE / name
            if sha(path) != expected:
                raise ValueError("DXVK source hash mismatch: " + name)
            pristine[WORK / name] = path.read_bytes()
        replace(WORK / "meson.build", "  if (not lib_sdl2.found() and not lib_glfw.found())",
                "  if platform == 'android'\n    compiler_args += ['-DDXVK_WSI_ANDROID']\n    link_args += ['-landroid', '-ldl', '-Wl,-z,max-page-size=16384']\n  endif\n  if platform != 'android' and (not lib_sdl2.found() and not lib_glfw.found())")
        replace(WORK / "src/wsi/meson.build", "  'wsi_platform.cpp',", "  'wsi_platform.cpp',\n  'wsi_android.cpp',")
        replace(WORK / "src/wsi/meson.build", "if platform != 'windows'", "if platform != 'windows' and platform != 'android'")
        write(WORK / "src/wsi/wsi_android.cpp", (ROOT / "dxvk/wsi_android.cpp").read_bytes())
        replace(WORK / "src/wsi/wsi_platform.h", "  void init();", "#if defined(DXVK_WSI_ANDROID)\n  extern WsiBootstrap AndroidWSI;\n#endif\n\n  void init();")
        replace(WORK / "src/wsi/wsi_platform.cpp", "  static const WsiBootstrap *wsiBootstrap[] = {", "  static const WsiBootstrap *wsiBootstrap[] = {\n#if defined(DXVK_WSI_ANDROID)\n    &AndroidWSI,\n#endif")
        replace(WORK / "src/d3d9/d3d9.sym", "    Direct3DCreate9;", "    Direct3DCreate9;\n    void_dxvk_set_callbacks_v2;\n    void_dxvk_set_vulkan_loader;\n    void_dxvk_set_frame_rate;")
        # DXVK reads DXVK_FRAME_RATE once per presenter. A value set later through the export replaces it, in every
        # presenter from its next frame on; without one the limiter is upstream's.
        replace(WORK / "src/util/util_fps_limiter.cpp", "namespace dxvk {\n  \n  FpsLimiter::FpsLimiter() {",
                "static std::atomic<double> voidFrameRate { 0.0 };\n"
                "extern \"C\" __attribute__((visibility(\"default\"))) void void_dxvk_set_frame_rate(double frameRate) {\n"
                "  voidFrameRate.store(frameRate, std::memory_order_relaxed);\n}\n\n"
                "namespace dxvk {\n  \n  FpsLimiter::FpsLimiter() {")
        replace(WORK / "src/util/util_fps_limiter.cpp", "#include <thread>\n", "#include <atomic>\n#include <thread>\n")
        replace(WORK / "src/util/util_fps_limiter.cpp", "    auto interval = m_targetInterval;\n",
                "    if (double live = voidFrameRate.load(std::memory_order_relaxed); live > 0.0)\n"
                "      m_targetInterval = TimerDuration(int64_t(double(TimerDuration::period::den) / live));\n\n"
                "    auto interval = m_targetInterval;\n")
        replace(WORK / "src/vulkan/vulkan_loader.cpp", "namespace dxvk::vk {",
                "#if defined(DXVK_WSI_ANDROID)\nextern \"C\" PFN_vkGetInstanceProcAddr void_dxvk_native_vulkan_loader();\n#endif\n\nnamespace dxvk::vk {")
        replace(WORK / "src/vulkan/vulkan_loader.cpp", "  LibraryLoader::LibraryLoader() {\n",
                "  LibraryLoader::LibraryLoader() {\n#if defined(DXVK_WSI_ANDROID)\n"
                "    if (auto loader = void_dxvk_native_vulkan_loader()) {\n"
                "      m_getInstanceProcAddr = loader;\n      return;\n    }\n#endif\n")
        # textureCompressionBC guarantees the entire BC family, including BC6/7.
        # Android GPUs may support D3D9's BC1-5 individually without that aggregate
        # feature. Keep native CheckDeviceFormat's Vulkan format checks unchanged.
        replace(WORK / "src/d3d9/d3d9_device.cpp",
                "    enabled.core.features.textureCompressionBC = VK_TRUE;",
                "#if defined(DXVK_WSI_ANDROID)\n"
                "    enabled.core.features.textureCompressionBC = supported.core.features.textureCompressionBC;\n"
                "#else\n    enabled.core.features.textureCompressionBC = VK_TRUE;\n#endif")
        # Every D3D9 vertex shader writes six clip distances, enabled or not, and on tilers each
        # vertex output costs bandwidth: a geometry-heavy pass took twice as long with them. Each
        # vertex shader is also compiled without them, and that variant is bound while
        # D3DRS_CLIPPLANEENABLE is 0 (disabled planes give a distance of 0, which clips nothing).
        replace(WORK / "src/dxso/dxso_options.h", "    bool invariantPosition;\n",
                "    bool invariantPosition;\n\n"
                "    /// No clip distance outputs: the variant bound while no user clip plane is enabled\n"
                "    bool noClipDistances = false;\n")
        replace(WORK / "src/dxso/dxso_compiler.cpp", "  void DxsoCompiler::emitVsClipping() {\n",
                "  void DxsoCompiler::emitVsClipping() {\n"
                "    if (m_moduleInfo.options.noClipDistances) {\n"
                "      if (m_moduleInfo.options.invariantPosition && m_vs.oPos.id)\n"
                "        m_module.decorate(m_vs.oPos.id, spv::DecorationInvariant);\n"
                "      return;\n    }\n\n")
        replace(WORK / "src/d3d9/d3d9_shader.h", "    Rc<DxvkShader> GetShader() const {\n      return m_shader;\n    }\n",
                "    Rc<DxvkShader> GetShader() const {\n      return m_shader;\n    }\n\n"
                "    Rc<DxvkShader> GetShader(bool clipping) const {\n"
                "      return clipping || m_shaderNoClip == nullptr ? m_shader : m_shaderNoClip;\n    }\n")
        replace(WORK / "src/d3d9/d3d9_shader.h", "    Rc<DxvkShader>        m_shader;\n",
                "    Rc<DxvkShader>        m_shader;\n    Rc<DxvkShader>        m_shaderNoClip;\n")
        replace(WORK / "src/d3d9/d3d9_shader.cpp", "    m_shader->setShaderKey(Key);\n",
                "    m_shader->setShaderKey(Key);\n\n"
                "    if (ShaderStage == VK_SHADER_STAGE_VERTEX_BIT) {\n"
                "      DxsoModuleInfo noClipInfo = *pDxsoModuleInfo;\n"
                "      noClipInfo.options.noClipDistances = true;\n"
                "      m_shaderNoClip = pModule->compile(noClipInfo, name + \"_noclip\", AnalysisInfo, constantLayout);\n"
                "      // A key of its own, so caches keyed by shader never hand out the other variant.\n"
                "      std::vector<uint8_t> keyData(reinterpret_cast<const uint8_t*>(pShaderBytecode),\n"
                "        reinterpret_cast<const uint8_t*>(pShaderBytecode) + bytecodeLength);\n"
                "      keyData.push_back(uint8_t('N'));\n"
                "      m_shaderNoClip->setShaderKey(DxvkShaderKey(ShaderStage, Sha1Hash::compute(keyData.data(), keyData.size())));\n"
                "    }\n")
        replace(WORK / "src/d3d9/d3d9_shader.cpp", "    pDevice->GetDXVKDevice()->registerShader(m_shader);\n",
                "    pDevice->GetDXVKDevice()->registerShader(m_shader);\n"
                "    if (m_shaderNoClip != nullptr)\n      pDevice->GetDXVKDevice()->registerShader(m_shaderNoClip);\n")
        replace(WORK / "src/d3d9/d3d9_device.cpp",
                "  const D3D9CommonShader*                 pShaderModule) {\n    auto shader = pShaderModule->GetShader();\n",
                "  const D3D9CommonShader*                 pShaderModule) {\n"
                "    auto shader = ShaderStage == DxsoProgramType::VertexShader\n"
                "      ? pShaderModule->GetShader(IsClipPlaneEnabled())\n"
                "      : pShaderModule->GetShader();\n")
        replace(WORK / "src/d3d9/d3d9_device.cpp",
                "          if (clipPlaneEnabled != oldClipPlaneEnabled)\n            m_flags.set(D3D9DeviceFlag::DirtyFFVertexShader);\n",
                "          if (clipPlaneEnabled != oldClipPlaneEnabled) {\n"
                "            m_flags.set(D3D9DeviceFlag::DirtyFFVertexShader);\n"
                "            m_flags.set(D3D9DeviceFlag::DirtyProgVertexShader);\n"
                "            static std::atomic<bool> reported = { false };\n"
                "            if (clipPlaneEnabled && !reported.exchange(true))\n"
                "              Logger::info(\"D3D9: user clip planes enabled; vertex shaders with clip distances in use\");\n"
                "          }\n")
        # Android stops an app by killing its process, so a buffered log file loses everything after
        # its first block. Each line goes to the file at once.
        replace(WORK / "src/util/log/log.cpp", "        if (m_fileStream)\n          m_fileStream << adjusted;\n",
                "        if (m_fileStream) {\n          m_fileStream << adjusted;\n          m_fileStream.flush();\n        }\n")
        # GetData with D3DGETDATA_FLUSH leaves the flush to the flush tracker, which holds back while two or more
        # submissions look pending. A game that spins on one query then waits for work that is never submitted,
        # with the GPU idle, until something else happens to flush. Windows flushes on every such call; here,
        # after 32 polls of the same query in a row without a result, recorded work that was not submitted yet
        # is submitted regardless (an explicit flush type, which still does nothing when there is no new work).
        replace(WORK / "src/d3d9/d3d9_query.cpp",
                "      this->NotifyStall();\n      m_parent->ConsiderFlush(GpuFlushType::ImplicitSynchronization);\n    }\n",
                "      this->NotifyStall();\n"
                "      static thread_local const D3D9Query* stalledQuery = nullptr;\n"
                "      static thread_local uint32_t stalledPolls = 0;\n"
                "      stalledPolls = stalledQuery == this ? stalledPolls + 1 : 1;\n"
                "      stalledQuery = this;\n"
                "      if (stalledPolls >= 32) {\n"
                "        stalledPolls = 0;\n"
                "        m_parent->ConsiderFlush(GpuFlushType::ExplicitFlush);\n"
                "      } else {\n"
                "        m_parent->ConsiderFlush(GpuFlushType::ImplicitSynchronization);\n"
                "      }\n"
                "    }\n")
        # Occlusion query pools: PowerVR's proprietary driver loses sample counts in a 16384-entry pool
        # and starts a new render (store and reload of every attachment) whenever a query uses another
        # pool than the query before it. 4096-entry pools there, and handles come from one pool until it
        # is used up instead of upstream's LIFO list over all pools: dxvk/query_pools.inc.
        write(WORK / "src/dxvk/dxvk_query_pools.inc", (ROOT / "dxvk/query_pools.inc").read_bytes())
        replace(WORK / "src/dxvk/dxvk_gpu_query.h",
                "    dxvk::mutex                     m_mutex;\n    std::vector<DxvkGpuQueryHandle> m_handles;\n    std::vector<VkQueryPool>        m_pools;\n",
                "    dxvk::mutex                     m_mutex;\n"
                "    // Free handles of each pool (parallel to m_pools), see dxvk_query_pools.inc\n"
                "    std::vector<std::vector<DxvkGpuQueryHandle>> m_handles;\n"
                "    std::vector<VkQueryPool>        m_pools;\n"
                "    size_t                          m_currentPool = 0;\n")
        replace(WORK / "src/dxvk/dxvk_gpu_query.cpp",
                "  DxvkGpuQueryHandle DxvkGpuQueryAllocator::allocQuery() {\n    std::lock_guard<dxvk::mutex> lock(m_mutex);\n\n"
                "    if (m_handles.size() == 0)\n      this->createQueryPool();\n\n    if (m_handles.size() == 0)\n      return DxvkGpuQueryHandle();\n    \n"
                "    DxvkGpuQueryHandle result = m_handles.back();\n    m_handles.pop_back();\n    return result;\n  }\n\n\n"
                "  void DxvkGpuQueryAllocator::freeQuery(DxvkGpuQueryHandle handle) {\n    std::lock_guard<dxvk::mutex> lock(m_mutex);\n"
                "    m_handles.push_back(handle);\n  }\n",
                "#include \"dxvk_query_pools.inc\"\n")
        replace(WORK / "src/dxvk/dxvk_gpu_query.cpp",
                "    m_pools.push_back(queryPool);\n\n    for (uint32_t i = 0; i < m_queryPoolSize; i++)\n      m_handles.push_back({ this, queryPool, i });\n",
                "    m_pools.push_back(queryPool);\n    m_handles.emplace_back();\n    m_handles.back().reserve(m_queryPoolSize);\n\n"
                "    for (uint32_t i = 0; i < m_queryPoolSize; i++)\n      m_handles.back().push_back({ this, queryPool, i });\n")
        replace(WORK / "src/dxvk/dxvk_gpu_query.cpp",
                "  : m_occlusion(device, VK_QUERY_TYPE_OCCLUSION,                     16384),",
                "  : m_occlusion(device, VK_QUERY_TYPE_OCCLUSION,                     occlusionQueryPoolSize(device)),")
        # Qualcomm's proprietary Adreno driver has no *_SCALED vertex buffer formats (D3D9 UBYTE4,
        # SHORT2/4, UDEC3); DXVK then drops those draws (UE3 terrain). Fetch the mandatory UINT/SINT
        # formats instead and convert in the vertex shader: dxvk/scaled_vertex_formats.inc.
        write(WORK / "src/dxvk/dxvk_scaled_vertex.h", (ROOT / "dxvk/scaled_vertex_formats.inc").read_bytes())
        write(WORK / "src/dxvk/dxvk_scaled_vertex_spirv.inc", (ROOT / "dxvk/scaled_vertex_spirv.inc").read_bytes())
        replace(WORK / "src/dxvk/dxvk_shader.h", "    uint32_t  undefinedInputs = 0;\n",
                "    uint32_t  undefinedInputs = 0;\n    uint32_t  vsUintInputs    = 0;\n    uint32_t  vsSintInputs    = 0;\n")
        replace(WORK / "src/dxvk/dxvk_shader.h", "    static void eliminateInput(\n",
                "    static void convertIntegerInput(\n            SpirvCodeBuffer&          code,\n"
                "            uint32_t                  location,\n            bool                      isSigned);\n\n"
                "    static void eliminateInput(\n")
        replace(WORK / "src/dxvk/dxvk_shader.cpp", "           && undefinedInputs == other.undefinedInputs;",
                "           && undefinedInputs == other.undefinedInputs\n"
                "           && vsUintInputs    == other.vsUintInputs\n"
                "           && vsSintInputs    == other.vsSintInputs;")
        replace(WORK / "src/dxvk/dxvk_shader.cpp", "    hash.add(undefinedInputs);\n",
                "    hash.add(undefinedInputs);\n    hash.add(vsUintInputs);\n    hash.add(vsSintInputs);\n")
        replace(WORK / "src/dxvk/dxvk_shader.cpp", "      eliminateInput(spirvCode, u);\n",
                "      eliminateInput(spirvCode, u);\n\n"
                "    // Integer fetch of SCALED vertex formats, see dxvk_scaled_vertex.h\n"
                "    for (uint32_t u : bit::BitMask(state.vsUintInputs))\n"
                "      convertIntegerInput(spirvCode, u, false);\n"
                "    for (uint32_t u : bit::BitMask(state.vsSintInputs))\n"
                "      convertIntegerInput(spirvCode, u, true);\n"
                "    if (bit::popcnt(state.vsUintInputs) > 1 || bit::popcnt(state.vsSintInputs) > 1) {\n"
                "      static std::atomic<bool> reported = { false };\n"
                "      if (!reported.exchange(true))\n"
                "        Logger::info(str::format(\"DXVK: SCALED vertex fallback: a shader converts \",\n"
                "          bit::popcnt(state.vsUintInputs), \" unsigned and \", bit::popcnt(state.vsSintInputs), \" signed inputs\"));\n"
                "    }\n")
        replace(WORK / "src/dxvk/dxvk_shader.cpp", "  void DxvkShader::eliminateInput(SpirvCodeBuffer& code, uint32_t location) {\n",
                "#include \"dxvk_scaled_vertex_spirv.inc\"\n\n  void DxvkShader::eliminateInput(SpirvCodeBuffer& code, uint32_t location) {\n")
        replace(WORK / "src/dxvk/dxvk_graphics.h",
                "    DxvkGraphicsPipelineShaderState(\n      const DxvkGraphicsPipelineShaders&    shaders,\n",
                "    DxvkGraphicsPipelineShaderState(\n      const DxvkDevice*                     device,\n      const DxvkGraphicsPipelineShaders&    shaders,\n")
        replace(WORK / "src/dxvk/dxvk_graphics.h",
                "    DxvkShaderModuleCreateInfo getCreateInfo(\n      const DxvkGraphicsPipelineShaders&    shaders,\n",
                "    DxvkShaderModuleCreateInfo getCreateInfo(\n      const DxvkDevice*                     device,\n      const DxvkGraphicsPipelineShaders&    shaders,\n")
        replace(WORK / "src/dxvk/dxvk_graphics.h", "    : shState(shaders, state),", "    : shState(device, shaders, state),")
        replace(WORK / "src/dxvk/dxvk_graphics.cpp", "#include \"dxvk_pipemanager.h\"\n",
                "#include \"dxvk_pipemanager.h\"\n#include \"dxvk_scaled_vertex.h\"\n")
        replace(WORK / "src/dxvk/dxvk_graphics.cpp", "        attr.format = state.ilAttributes[i].format();\n",
                "        uint32_t conversion = 0;\n"
                "        attr.format = scaledVertexFetchFormat(device, state.ilAttributes[i].format(), &conversion);\n")
        replace(WORK / "src/dxvk/dxvk_graphics.cpp",
                "  DxvkGraphicsPipelineShaderState::DxvkGraphicsPipelineShaderState(\n    const DxvkGraphicsPipelineShaders&    shaders,\n    const DxvkGraphicsPipelineStateInfo&  state)\n"
                "  : vsInfo  (getCreateInfo(shaders, shaders.vs, state)),\n    tcsInfo (getCreateInfo(shaders, shaders.tcs, state)),\n"
                "    tesInfo (getCreateInfo(shaders, shaders.tes, state)),\n    gsInfo  (getCreateInfo(shaders, shaders.gs, state)),\n"
                "    fsInfo  (getCreateInfo(shaders, shaders.fs, state)) {",
                "  DxvkGraphicsPipelineShaderState::DxvkGraphicsPipelineShaderState(\n    const DxvkDevice*                     device,\n"
                "    const DxvkGraphicsPipelineShaders&    shaders,\n    const DxvkGraphicsPipelineStateInfo&  state)\n"
                "  : vsInfo  (getCreateInfo(device, shaders, shaders.vs, state)),\n    tcsInfo (getCreateInfo(device, shaders, shaders.tcs, state)),\n"
                "    tesInfo (getCreateInfo(device, shaders, shaders.tes, state)),\n    gsInfo  (getCreateInfo(device, shaders, shaders.gs, state)),\n"
                "    fsInfo  (getCreateInfo(device, shaders, shaders.fs, state)) {")
        replace(WORK / "src/dxvk/dxvk_graphics.cpp",
                "  DxvkShaderModuleCreateInfo DxvkGraphicsPipelineShaderState::getCreateInfo(\n    const DxvkGraphicsPipelineShaders&    shaders,\n",
                "  DxvkShaderModuleCreateInfo DxvkGraphicsPipelineShaderState::getCreateInfo(\n    const DxvkDevice*                     device,\n    const DxvkGraphicsPipelineShaders&    shaders,\n")
        replace(WORK / "src/dxvk/dxvk_graphics.cpp",
                "      for (uint32_t i = 0; i < state.il.attributeCount(); i++)\n        providedInputs |= 1u << state.ilAttributes[i].location();\n",
                "      for (uint32_t i = 0; i < state.il.attributeCount(); i++) {\n"
                "        uint32_t location = state.ilAttributes[i].location();\n"
                "        uint32_t conversion = 0;\n"
                "        providedInputs |= 1u << location;\n"
                "        if (consumedInputs & (1u << location)) {\n"
                "          scaledVertexFetchFormat(device, state.ilAttributes[i].format(), &conversion);\n"
                "          if (conversion == 1) info.vsUintInputs |= 1u << location;\n"
                "          if (conversion == 2) info.vsSintInputs |= 1u << location;\n"
                "        }\n"
                "      }\n")
        # Base (GPL fast-link) pipelines use the unpatched vertex shader library.
        replace(WORK / "src/dxvk/dxvk_graphics.cpp",
                "    if (m_shaders.tcs != nullptr) {\n      // If tessellation shaders are present, the input patch\n",
                "    for (uint32_t i = 0; i < state.il.attributeCount(); i++) {\n"
                "      uint32_t conversion = 0;\n"
                "      if (m_shaders.vs->info().inputMask & (1u << state.ilAttributes[i].location()))\n"
                "        scaledVertexFetchFormat(m_device, state.ilAttributes[i].format(), &conversion);\n"
                "      if (conversion)\n        return false;\n    }\n\n"
                "    if (m_shaders.tcs != nullptr) {\n      // If tessellation shaders are present, the input patch\n")
        replace(WORK / "src/dxvk/dxvk_graphics.cpp",
                "      DxvkFormatFeatures formatInfo = m_device->getFormatFeatures(attribute.format());\n",
                "      uint32_t conversion = 0;\n"
                "      DxvkFormatFeatures formatInfo = m_device->getFormatFeatures(\n"
                "        scaledVertexFetchFormat(m_device, attribute.format(), &conversion));\n")
        # Persistent VkPipelineCache shared by all pipeline creation: dxvk/pipeline_cache.inc.
        write(WORK / "src/dxvk/dxvk_pipecache_file.h", (ROOT / "dxvk/pipeline_cache.inc").read_bytes())
        replace(WORK / "src/dxvk/dxvk_device.h", "#include \"dxvk_options.h\"\n",
                "#include \"dxvk_options.h\"\n#include \"dxvk_pipecache_file.h\"\n")
        replace(WORK / "src/dxvk/dxvk_device.h", "    DxvkObjects                 m_objects;\n",
                "    DxvkPipelineCacheFile       m_pipelineCache;\n    DxvkObjects                 m_objects;\n")
        replace(WORK / "src/dxvk/dxvk_device.h", "    const DxvkDeviceFeatures& features() const {\n",
                "    /**\n     * \\brief Pipeline cache for one pipeline creation call\n     */\n"
                "    VkPipelineCache usePipelineCache() const {\n      return m_pipelineCache.use();\n    }\n\n"
                "    const DxvkDeviceFeatures& features() const {\n")
        replace(WORK / "src/dxvk/dxvk_device.cpp", "    m_perfHints         (getPerfHints()),\n",
                "    m_perfHints         (getPerfHints()),\n    m_pipelineCache     (vkd, adapter->devicePropertiesExt()),\n")
        replace_all(WORK / "src/dxvk/dxvk_graphics.cpp", "vk->vkCreateGraphicsPipelines(vk->device(),\n      VK_NULL_HANDLE,",
                    "vk->vkCreateGraphicsPipelines(vk->device(),\n      m_device->usePipelineCache(),", 2)
        replace_all(WORK / "src/dxvk/dxvk_graphics.cpp", "vk->vkCreateGraphicsPipelines(vk->device(), VK_NULL_HANDLE,",
                    "vk->vkCreateGraphicsPipelines(vk->device(), m_device->usePipelineCache(),", 2)
        replace_all(WORK / "src/dxvk/dxvk_shader.cpp", "vk->vkCreateGraphicsPipelines(vk->device(), VK_NULL_HANDLE,",
                    "vk->vkCreateGraphicsPipelines(vk->device(), m_device->usePipelineCache(),", 2)
        replace_all(WORK / "src/dxvk/dxvk_shader.cpp", "vk->vkCreateComputePipelines(vk->device(), VK_NULL_HANDLE,",
                    "vk->vkCreateComputePipelines(vk->device(), m_device->usePipelineCache(),", 1)
        replace_all(WORK / "src/dxvk/dxvk_compute.cpp", "vk->vkCreateComputePipelines(vk->device(),\n          VK_NULL_HANDLE,",
                    "vk->vkCreateComputePipelines(vk->device(),\n          m_device->usePipelineCache(),", 1)
        replace(WORK / "src/util/thread.h", "namespace dxvk {", "#if defined(__ANDROID__)\nextern \"C\" void void_dxvk_native_worker_enter();\n#endif\n\nnamespace dxvk {")
        replace(WORK / "src/util/thread.h", "  class thread : public std::thread {\n  public:\n    using std::thread::thread;", """  class thread : public std::thread {
  public:
#if defined(__ANDROID__)
    thread() = default;
    thread(thread&&) noexcept = default;
    thread& operator = (thread&&) noexcept = default;
    template<typename Function>
    explicit thread(Function&& function)
    : std::thread([proc = std::forward<Function>(function)]() mutable {
        void_dxvk_native_worker_enter();
        proc();
      }) { }
#else
    using std::thread::thread;
#endif""")
        replace(WORK / "src/dxvk/dxvk_presenter.cpp", "namespace dxvk {", "#if defined(__ANDROID__)\nextern \"C\" void void_dxvk_native_present_notify(const void*, uint64_t, int32_t);\n#endif\nnamespace dxvk {")
        replace(WORK / "src/dxvk/dxvk_presenter.cpp", "  Presenter::~Presenter() {\n", "  Presenter::~Presenter() {\n#if defined(__ANDROID__)\n    void_dxvk_native_present_notify(this, 0, VK_NOT_READY);\n#endif\n")
        replace(WORK / "src/dxvk/dxvk_presenter.cpp", "    // Try to acquire next image already", "#if defined(__ANDROID__)\n    if (frameId) void_dxvk_native_present_notify(this, frameId, status);\n#endif\n\n    // Try to acquire next image already")
        replace(WORK / "src/d3d9/d3d9_swapchain.cpp", "    if (status != VK_SUCCESS)\n      RecreateSwapChain();\n  }\n\n  void D3D9SwapChainEx::RecreateSwapChain()", "#if defined(DXVK_WSI_ANDROID)\n    if (status != VK_SUCCESS && status != VK_SUBOPTIMAL_KHR)\n#else\n    if (status != VK_SUCCESS)\n#endif\n      RecreateSwapChain();\n  }\n\n  void D3D9SwapChainEx::RecreateSwapChain()")
        # DXVK 2.4.1's Direct3D 8 device takes one reference too many on every pixel shader and state block it creates. One
        # of them is enough to keep the Direct3D 9 device alive after the game's last Release, and with it the swap chain on the
        # Android window: the game's next CreateDevice (a new resolution) then fails, VK_ERROR_NATIVE_WINDOW_IN_USE_KHR.
        replace(WORK / "src/d3d8/d3d8_device.cpp", "    d3d9::IDirect3DPixelShader9* pPixelShader;\n    \n", "    Com<d3d9::IDirect3DPixelShader9> pPixelShader;\n    \n")
        replace(WORK / "src/d3d8/d3d8_device.cpp", "m_pixelShaders.push_back(pPixelShader);", "m_pixelShaders.push_back(std::move(pPixelShader));")
        replace(WORK / "src/d3d8/d3d8_device.cpp", "std::forward_as_tuple(this, Type, pStateBlock9.ref())", "std::forward_as_tuple(this, Type, std::move(pStateBlock9))")
        panvk_overlay.apply(WORK, ROOT, replace, write)   # Mali with PanVK only: dxvk/panvk_tuning.h
        # Compare only final composed bytes; restoring a pristine shared header
        # before patching would unnecessarily invalidate every native DXVK TU.
        for path, data in pristine.items():
            write(path, OVERLAY_TEXT.get(path, data))
        cross = OUT / "aarch64-android.ini"
        # Keep the builder's home folder out of the binary (NDK header paths in libc++ assertions).
        prefix_map = f"-ffile-prefix-map={Path.home().as_posix()}=C:/Users/builder"
        write(cross, f"""[binaries]
c = ['{LLVM.as_posix()}/clang.exe', '--target=aarch64-linux-android29']
cpp = ['{LLVM.as_posix()}/clang++.exe', '--target=aarch64-linux-android29']
ar = '{LLVM.as_posix()}/llvm-ar.exe'
strip = '{LLVM.as_posix()}/llvm-strip.exe'
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'armv8-a'
endian = 'little'
[built-in options]
c_args = ['-fPIC', '{prefix_map}']
cpp_args = ['-fPIC', '{prefix_map}']
""")
        # The host tools are used in place; no project or system installation is changed.
        host_tools = args.host_tools.resolve()
        env = os.environ.copy()
        env["PYTHONPATH"] = str(host_tools / "python")
        # vcs_tag runs git describe in the source copy; stop it from finding this project's
        # repository so the version stays DXVK's own (meson project version fallback).
        env["GIT_CEILING_DIRECTORIES"] = str(WORK.parent)
        ninja = local_paths.ninja()
        env["PATH"] = os.pathsep.join([str(host_tools / "glslang/bin"), str(ninja.parent), local_paths.git_usr_bin(), env["PATH"]])
        d3d8 = direct3d8()
        if (OUT / "build.ninja").exists() and ("libdxvk_d3d8.so" in (OUT / "build.ninja").read_text(encoding="utf-8")) != d3d8:
            run([sys.executable, "-m", "mesonbuild.mesonmain", "configure", OUT, f"-Denable_d3d8={str(d3d8).lower()}"], env=env)
        if not (OUT / "build.ninja").exists():
            run([sys.executable, "-m", "mesonbuild.mesonmain", "setup", OUT, WORK, "--cross-file", cross, "--buildtype", "release",
                 "-Denable_dxgi=false", "-Denable_d3d11=false", "-Denable_d3d10=false", "-Denable_d3d9=true", f"-Denable_d3d8={str(d3d8).lower()}"], env=env)
        run([ninja, "-C", OUT, "-j", args.jobs], env=env)
        write(OUT / "libdxvk_d3d9.so", (OUT / "src/d3d9/libdxvk_d3d9.so").read_bytes())
        if d3d8:
            write(OUT / "libdxvk_d3d8.so", (OUT / "src/d3d8/libdxvk_d3d8.so").read_bytes())
    # Bridge compilation is independent of the large static game compilation.
    bridge = ROOT / "dxvk/bridge.cpp"
    if bridge.exists():
        import generate_dxvk_bridge
        generate_dxvk_bridge.main()
        includes = [SOURCE / "include/native/windows", SOURCE / "include/native/directx", SOURCE / "include/vulkan/include", OUT]
        command = [LLVM / "clang++.exe", "--target=aarch64-linux-android29", "-march=armv8.2-a", "-std=c++17", "-O2", "-fPIC", "-Wall", "-Wextra", "-Wno-extern-c-compat", "-Wno-missing-field-initializers"]
        for path in includes:
            command.extend(["-I", path])
        run([*command, "-c", bridge, "-o", OUT / "bridge.o"])
        objects = [OUT / "bridge.o"]
        bridge64 = ROOT / "dxvk/bridge64.cpp"                      # the same boundary for a 64-bit guest
        if bridge64.exists():
            run([*command, "-c", bridge64, "-o", OUT / "bridge64.o"])
            objects.append(OUT / "bridge64.o")
        if d3d8:                                                   # Direct3D 8 for a 32-bit guest
            generate_dxvk_bridge.direct3d8()
            run([*command, "-c", ROOT / "dxvk/bridge8.cpp", "-o", OUT / "bridge8.o"])
            objects.append(OUT / "bridge8.o")
        (OUT / "libport_dxvk.a").unlink(missing_ok=True)           # ar keeps the members of an earlier build otherwise
        run([LLVM / "llvm-ar.exe", "rcs", OUT / "libport_dxvk.a", *objects])
    write(OUT / "libc++_shared.so", (NDK / "toolchains/llvm/prebuilt/windows-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so").read_bytes())
    outputs = [p for p in [OUT / "libdxvk_d3d9.so", OUT / "libport_dxvk.a", OUT / "libc++_shared.so"] if p.exists()]
    if d3d8:
        outputs.append(OUT / "libdxvk_d3d8.so")
    receipt = {"upstream": "https://github.com/doitsujin/dxvk", "revision": REVISION, "target": "aarch64-linux-android29", "ndk": "27.2.12479018",
               "build_tool_sha256": sha(Path(__file__)), "compiler_sha256": sha(LLVM / "clang++.exe"), "wsi_sha256": sha(ROOT / "dxvk/wsi_android.cpp"),
               "worker_entry_callback_abi": 2,
               "outputs": [{"path": str(p.relative_to(ROOT)), "bytes": p.stat().st_size, "sha256": sha(p)} for p in outputs], "game_rendered": False}
    write(OUT / "build-receipt.json", json.dumps(receipt, indent=2) + "\n")

if __name__ == "__main__":
    main()
