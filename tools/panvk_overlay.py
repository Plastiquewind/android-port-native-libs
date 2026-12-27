"""DXVK overlays for PanVK, Mesa's Vulkan driver for Arm Mali GPUs. Called by build_dxvk.py.

Every change here sits behind DxvkPanvkTuning (dxvk/panvk_tuning.h), whose switches are all false on any other driver,
so other GPUs keep upstream's behaviour. Each function below is one change; tests/test_dxvk_panvk.py covers them."""

FILES = {   # overlay file: its place in the DXVK source
    "panvk_tuning.h": "src/util/panvk_tuning.h",
    "shadow_volume_box.h": "src/util/shadow_volume_box.h",
    "keep_awake.h": "src/util/keep_awake.h",
    "mali_formats.h": "src/util/mali_formats.h",
    "etc2_convert.h": "src/util/etc2_convert.h",
    "etc2_pool.h": "src/util/etc2_pool.h",
    "panvk_device.inc": "src/d3d9/d3d9_panvk.inc",
    "panvk_etc2.inc": "src/d3d9/d3d9_panvk_etc2.inc",
    "panvk_etc2_pipelines.h": "src/dxvk/dxvk_panvk_etc2.h",
    "panvk_uploads.inc": "src/dxvk/dxvk_panvk_uploads.inc",
    "panvk_uploads_d3d9.inc": "src/d3d9/d3d9_panvk_uploads.inc",
    "copy_gate.h": "src/util/copy_gate.h",
    "panvk_copies.inc": "src/d3d9/d3d9_panvk_copies.inc",
    "panvk_swap.inc": "src/dxvk/dxvk_panvk_swap.inc",
    "panvk_preload.frag": "src/dxvk/shaders/dxvk_panvk_preload.frag",
}


def switches(replace, dxvk, d3d9):
    """The driver check, one log line, and the driver's own switches before the Vulkan device exists."""
    replace(dxvk / "dxvk_adapter.h", "#include \"dxvk_device_info.h\"\n",
            "#include \"dxvk_device_info.h\"\n#include \"../util/panvk_tuning.h\"\n")
    replace(dxvk / "dxvk_adapter.h",
            "    /**\n     * \\brief Logs DXVK adapter info\n",
            "    /**\n     * \\brief What to do differently on PanVK; nothing on other drivers\n     */\n"
            "    DxvkPanvkTuning panvkTuning() const {\n"
            "      return DxvkPanvkTuning::get(matchesDriver(VK_DRIVER_ID_MESA_PANVK));\n    }\n\n"
            "    /**\n     * \\brief Logs DXVK adapter info\n")
    replace(dxvk / "dxvk_adapter.cpp", "    VkDevice device = VK_NULL_HANDLE;\n    VkResult vr = m_vki->vkCreateDevice(",
            "    if (const DxvkPanvkTuning tuning = panvkTuning(); tuning.active) {\n"
            "      Logger::info(\"PanVK: in use: \" + tuning.describe());\n"
            "#if defined(__ANDROID__)\n      tuning.setEnvironment();\n#endif\n    }\n\n"
            "    VkDevice device = VK_NULL_HANDLE;\n    VkResult vr = m_vki->vkCreateDevice(")


def memory_blocks(replace, dxvk):
    """Blocks of 32 MiB: with larger ones much of a phone's shared memory stays reserved and unused."""
    before = "    while (chunkSize * 15 > heap.size)\n      chunkSize >>= 1;\n"
    replace(dxvk / "dxvk_memory.cpp", before, before +
            "\n    if (m_device->adapter()->panvkTuning().chunks)\n"
            "      chunkSize = std::min<VkDeviceSize>(chunkSize, 32 << 20);\n")


def whole_passes(replace, dxvk, d3d9):
    """Stencil marking and drawing in one pass, passes that go on, and small passes for shadow volumes."""
    header, device = d3d9 / "d3d9_device.h", d3d9 / "d3d9_device.cpp"
    replace(header, "#include <vector>\n", "#include <unordered_map>\n#include <vector>\n")
    replace(header, "    void BindFramebuffer();\n", """    void BindFramebuffer();

    // PanVK, see d3d9_panvk.inc
    struct PassState {
      const void* rt = nullptr;
      const void* ds = nullptr;
      bool color = false, depth = false, hadColor = false, hadDepth = false;
    };
    static bool PassPairFits(D3D9Surface* rt, D3D9Surface* ds);
    uint32_t PassKeepsColor() const;
    bool PassKeepsDepth() const;
    void PassDecide();
    struct HeldClear { Rc<DxvkImageView> view; VkOffset3D offset; VkExtent3D extent; VkImageAspectFlags aspect; VkClearValue value; };
    std::vector<HeldClear> m_clearHeld;
    bool ClearHold(DWORD flags, bool rects, VkOffset3D offset, VkExtent3D extent, D3DCOLOR color, float z, DWORD stencil);
    bool ClearHoldColor(DWORD flags, VkOffset3D offset, VkExtent3D extent, D3DCOLOR color, float z, DWORD stencil);
    bool ClearHoldDepth(DWORD flags, VkOffset3D offset, VkExtent3D extent, float z, DWORD stencil);
    void ClearRelease();
    std::vector<const D3D9Query*> m_queriesOpen;   // begun and not ended; only compared
    bool BlankDraw() const;
    GpuFlushType m_submitHint  = GpuFlushType::ImplicitWeakHint;
    uint64_t     m_submitSince = 0;
    bool SubmitLater(GpuFlushType type);
    void SubmitNow();
    void ShadowVolume(const void* corners, uint32_t count, uint32_t stride, D3DPRIMITIVETYPE type, uint32_t primitives);
    void ShadowPassDraw();
    PassRect PassViewport() const;
    bool ShadowPassClear(DWORD flags, bool rects, VkOffset3D offset, VkExtent3D extent, DWORD stencil);
""")
    # In the class body rather than the constructor's list: the tuning is read once m_dxvkDevice is set.
    replace(header, "    Rc<DxvkDevice>                  m_dxvkDevice;\n", """    Rc<DxvkDevice>                  m_dxvkDevice;

    const DxvkPanvkTuning           m_panvk = m_dxvkDevice->adapter()->panvkTuning();
    PassState                       m_pass;
    bool                            m_passBroken    = true;
    bool                            m_passWantColor = false;
    bool                            m_passWantDepth = false;
    uint32_t                        m_passKeptColor = 0;
    bool                            m_passKeptDepth = false;
    uint64_t                        m_passStep      = 0;
    std::unordered_map<uint64_t, bool>     m_passGuess;
    std::unordered_map<uint64_t, uint32_t> m_passSeen;
    Rc<DxvkImage>                   m_stencilZero;
    PassRect                        m_stencilMarked, m_volume, m_area;
    bool                            m_volumeKnown = false;
    bool                            m_areaKnown   = false;
    const void*                     m_areaImage   = nullptr;
    KeepAwake                       m_keepAwake;
""")
    replace(header, "#include \"../dxvk/dxvk_device.h\"\n",
            "#include \"../dxvk/dxvk_device.h\"\n#include \"../util/keep_awake.h\"\n#include \"../util/shadow_volume_box.h\"\n")
    replace(header, "    void ResolveZ();\n", "    void ResolveZ();\n\n    void PanvkFrame();\n")
    replace(d3d9 / "d3d9_swapchain.cpp",
            "    const RGNDATA* pDirtyRegion,\n          DWORD    dwFlags) {\n    D3D9DeviceLock lock = m_parent->LockDevice();\n",
            "    const RGNDATA* pDirtyRegion,\n          DWORD    dwFlags) {\n    D3D9DeviceLock lock = m_parent->LockDevice();\n"
            "    m_parent->PanvkFrame();\n")
    replace(device, "  void D3D9DeviceEx::BindFramebuffer() {\n    m_flags.clr(D3D9DeviceFlag::DirtyFramebuffer);\n",
            "#include \"d3d9_panvk.inc\"\n\n"
            "  void D3D9DeviceEx::BindFramebuffer() {\n    m_flags.clr(D3D9DeviceFlag::DirtyFramebuffer);\n\n"
            "    if (m_panvk.join)\n      PassDecide();\n"
            "    m_passKeptColor = PassKeepsColor();\n"
            "    m_passKeptDepth = PassKeepsDepth();\n"
            "    m_pass.hadColor = m_pass.color || m_passKeptColor;\n"
            "    m_pass.hadDepth = m_pass.depth || m_passKeptDepth;\n")
    replace(device, "      if (!(m_anyColorWrites & (1 << i)))\n        continue;\n\n      if (!(m_psShaderMasks.rtMask & (1 << i)))\n        continue;\n",
            "      if (!((m_passKeptColor | (m_anyColorWrites & m_psShaderMasks.rtMask)) & (1 << i)))\n        continue;\n")
    replace(device, "        || m_state.renderStates[D3DRS_STENCILENABLE]\n        || m_state.renderStates[D3DRS_ADAPTIVETESS_X] == uint32_t(D3D9Format::NVDB))) {\n      const DxvkImageCreateInfo& dsImageInfo",
            "        || m_state.renderStates[D3DRS_STENCILENABLE]\n        || m_passKeptDepth\n"
            "        || m_state.renderStates[D3DRS_ADAPTIVETESS_X] == uint32_t(D3D9Format::NVDB))) {\n      const DxvkImageCreateInfo& dsImageInfo")
    replace(device, "    if (m_flags.test(D3D9DeviceFlag::DirtyFramebuffer))\n      BindFramebuffer();\n",
            "    if (m_flags.test(D3D9DeviceFlag::DirtyFramebuffer)\n"
            "     || (m_panvk.marking && (m_passKeptColor != PassKeepsColor() || m_passKeptDepth != PassKeepsDepth())))\n"
            "      BindFramebuffer();\n")
    replace(device, "    if (unlikely(m_activeHazardsRT != 0 || m_activeHazardsDS != 0))\n      MarkRenderHazards();\n\n    if (unlikely((!m_lastHazardsDS)",
            "    ShadowPassDraw();\n\n"
            "    if (unlikely(m_activeHazardsRT != 0 || m_activeHazardsDS != 0))\n      MarkRenderHazards();\n\n    if (unlikely((!m_lastHazardsDS)")
    before = "    PrepareDraw(PrimitiveType, false, false);\n\n    uint32_t vertexCount = GetVertexCount(PrimitiveType, PrimitiveCount);\n\n    const uint32_t vertexDataSize"
    replace(device, before,
            "    if (m_panvk.shadowBoxes)\n"
            "      ShadowVolume(static_cast<const char*>(pVertexStreamZeroData) + MinVertexIndex * VertexStreamZeroStride,\n"
            "        NumVertices, VertexStreamZeroStride, PrimitiveType, PrimitiveCount);\n" + before)
    before = "    // This becomes pretty unreadable in one singular if statement...\n"
    replace(device, before, "    if (ShadowPassClear(Flags, Count != 0, offset, extent, Stencil))\n      return D3D_OK;\n\n" + before)
    # A copy between two draws ends the pass; one into the depth image may also change its stencil.
    before = "    dstTextureInfo->SetNeedsReadback(dst->GetSubresource(), true);\n\n    if (dstTextureInfo->IsAutomaticMip())\n      MarkTextureMipsDirty(dstTextureInfo);\n\n    return D3D_OK;\n  }\n\n\n  HRESULT STDMETHODCALLTYPE D3D9DeviceEx::ColorFill("
    replace(device, before, "    m_passBroken = true;\n    if (dstImage == m_stencilZero)\n      m_stencilZero = nullptr;\n\n" + before)
    replace(device, "    D3D9CommonTexture* srcTextureInfo = GetCommonTexture(src);\n    D3D9CommonTexture* dstTextureInfo = GetCommonTexture(dst);\n\n    const D3D9_COMMON_TEXTURE_DESC* srcDesc = srcTextureInfo->Desc();\n    const D3D9_COMMON_TEXTURE_DESC* dstDesc",
            "    D3D9CommonTexture* srcTextureInfo = GetCommonTexture(src);\n    D3D9CommonTexture* dstTextureInfo = GetCommonTexture(dst);\n\n"
            "    m_passBroken = true;\n    m_stencilZero = nullptr;\n\n"
            "    const D3D9_COMMON_TEXTURE_DESC* srcDesc = srcTextureInfo->Desc();\n    const D3D9_COMMON_TEXTURE_DESC* dstDesc")

    context, source = dxvk / "dxvk_context.h", dxvk / "dxvk_context.cpp"
    replace(context, "#include \"dxvk_util.h\"\n", "#include \"dxvk_util.h\"\n#include \"../util/shadow_volume_box.h\"\n")
    replace(context, "    void bindRenderTargets(\n            DxvkRenderTargets&&   targets,", """    void setPassArea(const PassRect& area, const Rc<DxvkImage>& image) {
      m_passWant = area;
      m_passWantImage = image;
      passNeeds(area);
    }

    void bindRenderTargets(
            DxvkRenderTargets&&   targets,""")
    replace(context, "    void spillRenderPass(bool suspend);\n", """    void spillRenderPass(bool suspend);

    // The area the next draws can touch while m_passWantImage is the depth target, and that of the pass in
    // progress. Empty means everything, which is all that other drivers than PanVK ever see.
    PassRect      m_passWant, m_passArea;
    Rc<DxvkImage> m_passWantImage;

    void passNeeds(const PassRect& area) {
      if (m_flags.test(DxvkContextFlag::GpRenderPassBound) && !m_passArea.contains(area))
        this->spillRenderPass(true);
    }

    void passClears(const PassRect& area) {
      if (!m_passWant.contains(area)) {
        m_passWant = PassRect();
        m_passWantImage = nullptr;
      }
      passNeeds(area);
    }
""")
    before = "    // Make sure the color components are ordered correctly\n    if (clearAspects & VK_IMAGE_ASPECT_COLOR_BIT) {\n"
    replace(source, before, "    this->passClears(PassRect());\n\n" + before)
    before = "          VkImageAspectFlags    aspect,\n          VkClearValue          value) {\n    this->updateFramebuffer();\n"
    replace(source, before, before.replace("    this->updateFramebuffer();\n",
            "    this->passClears({ offset.x, offset.y, offset.x + int32_t(extent.width), offset.y + int32_t(extent.height) });\n"
            "    this->updateFramebuffer();\n"))
    before = "    renderingInfo.renderArea.extent = VkExtent2D { fbSize.width, fbSize.height };\n"
    replace(source, before, before + """
    m_passArea = PassRect();
    if (!m_passWant.full() && !lateClearCount && (m_passWantImage == nullptr
     || (framebufferInfo.getDepthTarget().view != nullptr && framebufferInfo.getDepthTarget().view->image() == m_passWantImage))) {
      // What lies outside the area must survive, so only attachments that are loaded and stored qualify.
      bool keep = framebufferInfo.getDepthTarget().view == nullptr
        || (depthInfo.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && stencilInfo.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD);
      for (uint32_t i = 0; i < colorInfoCount; i++)
        keep &= colorInfos[i].imageView == VK_NULL_HANDLE || colorInfos[i].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD;
      PassRect r = m_passWant;
      r.x1 = std::min<int32_t>(r.x1, fbSize.width);
      r.y1 = std::min<int32_t>(r.y1, fbSize.height);
      if (keep && !r.full()) {
        m_passArea = r;
        renderingInfo.renderArea.offset = VkOffset2D { r.x0, r.y0 };
        renderingInfo.renderArea.extent = VkExtent2D { uint32_t(r.x1 - r.x0), uint32_t(r.y1 - r.y0) };
      }
    }
""")


def etc2_textures(replace, dxvk, d3d9):
    """DXT textures as ETC2 of the same size where the GPU does not read DXT itself. PanVK stores them larger there."""
    replace(dxvk / "dxvk_format.cpp", "  const DxvkFormatInfo* lookupFormatInfoSlow(VkFormat format) {\n",
            "  const DxvkFormatInfo* lookupFormatInfoSlow(VkFormat format) {\n"
            "    switch (format) {   // the block layout of the DXT formats they stand in for\n"
            "      case VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK: return &g_formatInfos[VK_FORMAT_BC1_RGBA_UNORM_BLOCK];\n"
            "      case VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK:  return &g_formatInfos[VK_FORMAT_BC1_RGBA_SRGB_BLOCK];\n"
            "      case VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK: return &g_formatInfos[VK_FORMAT_BC3_UNORM_BLOCK];\n"
            "      case VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK:  return &g_formatInfos[VK_FORMAT_BC3_SRGB_BLOCK];\n"
            "      default: break;\n    }\n\n")
    header, source = d3d9 / "d3d9_format.h", d3d9 / "d3d9_format.cpp"
    replace(source, "#include \"d3d9_format.h\"\n", "#include \"d3d9_format.h\"\n#include \"../util/mali_formats.h\"\n")
    replace(header, "    bool m_d24s8Support;\n", "    bool m_d24s8Support;\n    bool m_etc2 = false;\n")
    replace(source, "    if (!m_d24s8Support)\n      Logger::info(", """    if (const auto dxt = adapter->panvkTuning().etc2 ? MaliFormats::dxt() : MaliFormats::Yes; dxt != MaliFormats::Yes) {
      m_etc2 = true;
      for (VkFormat f : { VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK,
                          VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK })
        m_etc2 &= CheckImageFormatSupport(adapter, f, VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_BIT
          | VK_FORMAT_FEATURE_2_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_2_TRANSFER_DST_BIT);
      Logger::info(str::format("PanVK: the GPU ", dxt == MaliFormats::No ? "does not read DXT textures" : "does not tell whether it reads DXT textures",
        m_etc2 ? ", they are stored as ETC2" : " and has no ETC2, they stay as they are"));
    } else if (adapter->panvkTuning().etc2) {
      Logger::info("PanVK: the GPU reads DXT textures, they stay as they are");
    }

    if (!m_d24s8Support)
      Logger::info(""")
    replace(source, "    if (Format == D3D9Format::X4R4G4B4 && !m_x4r4g4b4Support)\n", """    if (m_etc2 && mapping.FormatColor == VK_FORMAT_BC1_RGBA_UNORM_BLOCK) {
      mapping.FormatColor = VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK;
      mapping.FormatSrgb  = VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK;
    } else if (m_etc2 && mapping.FormatColor == VK_FORMAT_BC3_UNORM_BLOCK) {
      mapping.FormatColor = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
      mapping.FormatSrgb  = VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK;
    }

    if (Format == D3D9Format::X4R4G4B4 && !m_x4r4g4b4Support)
""")
    # ETC2 has no 3D images. And where the game can lock what the GPU holds, it must get DXT blocks back.
    before = "    m_mapping = pDevice->LookupFormat(m_desc.Format);\n"
    replace(d3d9 / "d3d9_common_texture.cpp", before, before + """
    if ((m_mapping.FormatColor == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK || m_mapping.FormatColor == VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK)
     && ((ResourceType != D3DRTYPE_TEXTURE && ResourceType != D3DRTYPE_CUBETEXTURE)
      || (m_desc.Pool == D3DPOOL_DEFAULT && (m_desc.Usage & D3DUSAGE_DYNAMIC))))
      m_mapping = ConvertFormatUnfixed(m_desc.Format);
""")
    device = d3d9 / "d3d9_device.cpp"
    replace(device, "#include \"d3d9_annotation.h\"\n", "#include \"d3d9_annotation.h\"\n#include \"../util/etc2_pool.h\"\n")
    before = """      util::packImageData(
        slice.mapPtr, srcData, extentBlockCount, formatInfo->elementSize,
        pitch, pitch * srcTexLevelExtentBlockCount.height);
"""
    replace(device, before, """      PanvkUpload upload;
      const VkFormat stored = pDestTexture->GetFormatMapping().FormatColor;
      if (stored == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK || stored == VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK) {
        const uint32_t blocks = extentBlockCount.width * extentBlockCount.height * extentBlockCount.depth;
        if (Etc2FitsGpu(blocks)) {
          util::packImageData(slice.mapPtr, srcData, extentBlockCount, formatInfo->elementSize, pitch, pitch * srcTexLevelExtentBlockCount.height);
          upload.data.convert = m_etc2Pipelines.get();
          upload.data.dxt1    = stored == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK;
          upload.data.groups  = (blocks + 63u) / 64u;
        } else if (!m_panvk.later) {
          Etc2Pool::convert(slice.mapPtr, srcData, extentBlockCount.width, extentBlockCount.height, extentBlockCount.depth,
            pitch, pitch * srcTexLevelExtentBlockCount.height, stored == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK);
        } else {   // the copy waits for it, and the slice keeps the memory that is written
          upload.job = Etc2Pool::start(slice.mapPtr, srcData, extentBlockCount.width, extentBlockCount.height, extentBlockCount.depth,
            pitch, pitch * srcTexLevelExtentBlockCount.height, stored == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK);
        }
      } else
""" + "".join("  " + line for line in before.splitlines(True)))


def etc2_on_gpu(replace, write, root, d3d9):
    """The same conversion in a compute shader for large textures (dxvk/etc2_convert.comp, dxvk/panvk_etc2.inc)."""
    source = (root / "dxvk/etc2_convert.comp").read_text(encoding="utf-8")
    table = "#include \"etc2_alpha.glsl\"\n"
    first = "#version 450\n"
    assert table in source and source.startswith(first)
    source = source.replace(table, (root / "dxvk/etc2_alpha.glsl").read_text(encoding="utf-8"))
    names = {"d3d9_etc2_dxt1": "true", "d3d9_etc2_dxt5": "false"}
    for name, bc1 in names.items():
        write(d3d9 / f"shaders/{name}.comp",
              source.replace(first, f"{first}#define BC1 {bc1}\n", 1).encode())
    before = "  'shaders/d3d9_convert_yv12.comp'\n"
    replace(d3d9 / "meson.build", before, before.rstrip("\n") + "".join(f",\n  'shaders/{name}.comp'" for name in names) + "\n")
    header, device = d3d9 / "d3d9_device.h", d3d9 / "d3d9_device.cpp"
    replace(header, "    void PanvkFrame();\n", "    void PanvkFrame();\n\n    // PanVK, see d3d9_panvk_etc2.inc\n    void Etc2Shaders();\n"
            "    bool Etc2FitsGpu(uint32_t blocks) const;\n    std::unique_ptr<DxvkEtc2Pipelines> m_etc2Pipelines;\n")
    replace(device, "#include \"d3d9_annotation.h\"\n", "#include \"d3d9_annotation.h\"\n#include <d3d9_etc2_dxt1.h>\n#include <d3d9_etc2_dxt5.h>\n")
    replace(device, "#include \"d3d9_panvk.inc\"\n", "#include \"d3d9_panvk.inc\"\n#include \"d3d9_panvk_etc2.inc\"\n")
    before = "    m_converter        = new D3D9FormatHelper(m_dxvkDevice);\n"
    replace(device, before, before + "    Etc2Shaders();\n")


def uploads(replace, dxvk, d3d9):
    """Texture uploads that follow each other share their barriers (dxvk/panvk_uploads.inc, panvk_uploads_d3d9.inc)."""
    context = dxvk / "dxvk_context.h"
    replace(context, "  class DxvkContext : public RcObject {\n", """  class DxvkEtc2Pipelines;

  struct DxvkUpload {   // packed data in a buffer that goes to a part of an image
    Rc<DxvkImage>             image;
    VkImageSubresourceLayers  layers = { };
    VkOffset3D                offset = { };
    VkExtent3D                extent = { };
    Rc<DxvkBuffer>            buffer;
    VkDeviceSize              bufferOffset = 0;
    VkDeviceSize              bufferLength = 0;
    const DxvkEtc2Pipelines*  convert = nullptr;   // the GPU converts the data first
    bool                      dxt1 = false;
    uint32_t                  groups = 0;
  };

  class DxvkContext : public RcObject {
""")
    before = "    void copyImage(\n"
    replace(context, before, "    void uploadImages(const DxvkUpload* uploads, size_t count);   // PanVK, with the two below\n"
            "    void convertUpload(const DxvkUpload& upload);\n"
            "    void copyUploads(const DxvkUpload* uploads, size_t count);\n\n" + before)
    before = "  void DxvkContext::copyImage(\n"
    replace(dxvk / "dxvk_context.cpp", before, "#include \"dxvk_panvk_uploads.inc\"\n\n\n" + before)
    replace(dxvk / "dxvk_context.cpp", "#include \"dxvk_context.h\"\n", "#include \"dxvk_context.h\"\n#include \"dxvk_panvk_etc2.h\"\n")
    before = "    void cmdPipelineBarrier(\n"
    replace(dxvk / "dxvk_cmdlist.h", before, "    VkCommandBuffer useInitBuffer() {   // for dxvk_panvk_uploads.inc\n"
            "      m_cmd.usedFlags.set(DxvkCmdBuffer::InitBuffer);\n      return m_cmd.initBuffer;\n    }\n\n\n" + before)

    header, device = d3d9 / "d3d9_device.h", d3d9 / "d3d9_device.cpp"
    replace(header, "  class D3D9DeviceEx final : public ComObjectClamp<IDirect3DDevice9Ex> {\n", """  struct PanvkUpload {   // see d3d9_panvk_uploads.inc
    DxvkUpload                     data;
    std::shared_ptr<Etc2Pool::Job> job;   // a conversion that has to end first
  };

  class D3D9DeviceEx final : public ComObjectClamp<IDirect3DDevice9Ex> {
""")
    replace(header, "#include \"d3d9_include.h\"\n", "#include \"d3d9_include.h\"\n#include \"../dxvk/dxvk_panvk_etc2.h\"\n#include \"../util/etc2_pool.h\"\n")
    replace(header, "    void PanvkFrame();\n", "    void PanvkFrame();\n\n    // PanVK, see d3d9_panvk_uploads.inc\n"
            "    void HoldUpload(PanvkUpload&& upload);\n    void EmitUploads();\n    std::vector<PanvkUpload> m_uploads;\n")
    # Every command goes through these two.
    before = "      if (unlikely(!m_csChunk->push(command))) {\n"
    replace(header, before, "      if (unlikely(!m_uploads.empty()))\n        EmitUploads();\n\n" + before)
    before = "      if (likely(!m_csChunk->empty())) {\n"
    replace(header, before, "      if (unlikely(!m_uploads.empty()))\n        EmitUploads();\n\n" + before)
    replace(device, "#include \"d3d9_panvk_etc2.inc\"\n", "#include \"d3d9_panvk_etc2.inc\"\n#include \"d3d9_panvk_uploads.inc\"\n")
    before = "    payload.sequenceNumber = GetCurrentSequenceNumber();\n"
    replace(device, before, "    EmitUploads();   // may go to a chunk of their own\n" + before)

    before = "      VkFormat packedDSFormat = GetPackedDepthStencilFormat(pDestTexture->Desc()->Format);\n"
    replace(device, before, """      if (m_panvk.active && dstLayers.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT) {
        upload.data.image        = image;
        upload.data.layers       = dstLayers;
        upload.data.offset       = alignedDestOffset;
        upload.data.extent       = alignedExtent;
        upload.data.buffer       = slice.slice.buffer();
        upload.data.bufferOffset = slice.slice.offset();
        upload.data.bufferLength = slice.slice.length();
        HoldUpload(std::move(upload));
        TrackTextureMappingBufferSequenceNumber(pSrcTexture, SrcSubresource);
        UnmapTextures();
        ConsiderFlush(GpuFlushType::ImplicitWeakHint);
        return;
      }

""" + before)


def ordinary_memory(replace, d3d9):
    """Managed and system memory textures in ordinary memory. PanVK has no memory type that is both coherent and
    cached, which DXVK asks for, so their buffers land in uncached memory. The CPU reads that very slowly, and each
    lock and each upload reads the whole texture: a video's picture spent most of a frame there. This is the mode
    upstream uses in 32-bit Windows builds; elsewhere it never unmaps anything."""
    before = "    if (m_desc.Pool == D3DPOOL_SYSTEMMEM || m_desc.Pool == D3DPOOL_SCRATCH)\n      return D3D9_COMMON_TEXTURE_MAP_MODE_SYSTEMMEM;\n"
    replace(d3d9 / "d3d9_common_texture.cpp", before,
            "    if (m_desc.Pool != D3DPOOL_DEFAULT && m_device->GetDXVKDevice()->adapter()->panvkTuning().ram)\n"
            "      return D3D9_COMMON_TEXTURE_MAP_MODE_UNMAPPABLE;\n\n" + before)


def unread_copies(replace, d3d9):
    """Copies between render targets that nothing reads are left out (dxvk/panvk_copies.inc)."""
    header, device = d3d9 / "d3d9_device.h", d3d9 / "d3d9_device.cpp"
    replace(header, "#include \"../util/keep_awake.h\"\n", "#include \"../util/copy_gate.h\"\n#include \"../util/keep_awake.h\"\n")
    replace(header, "    void PanvkFrame();\n", """    void PanvkFrame();

    // PanVK, see d3d9_panvk_copies.inc
    struct HeldCopy {
      Rc<DxvkImage> dst, src;
      Rc<DxvkImageView> view[2];   // of the source, linear and sRGB, when the copy replaces all of the target
      VkImageSubresourceLayers layers = { };
      VkOffset3D offset = { };
      VkExtent3D extent = { };
      uint64_t step = 0;
      std::shared_ptr<CopyGate> gate;
    };
    struct CopyGuess { bool unused = false; uint32_t late = 0; };
    struct { uint32_t asked = 0, repeated = 0, replaced = 0, recorded = 0, dropped = 0; } m_copyCount;
    std::vector<HeldCopy> m_copiesHeld;   // not recorded yet
    std::vector<HeldCopy> m_copiesOpen;   // recorded, and nothing has read the target since
    std::unordered_map<uint64_t, CopyGuess> m_copyGuess;
    std::unordered_map<uint64_t, uint32_t>  m_copySeen;
    static bool CopyFits(D3D9CommonTexture* tex);
    void CopyRebind(const DxvkImage* dst);
    void CopyNeeded(const DxvkImage* dst);
    void CopyRecord(size_t i, bool read);
    void CopyTouch(D3D9CommonTexture* tex, bool write);
    void CopyAll();
    void CopyClear();
    void CopyDraw();
    void CopyFrame();
    bool CopyHold(D3D9CommonTexture* dst, D3D9CommonTexture* src, const VkImageBlit& blit);
    Rc<DxvkImageView> CopyView(D3D9CommonTexture* tex, bool srgb);
""")
    replace(device, "#include \"d3d9_panvk.inc\"\n", "#include \"d3d9_panvk.inc\"\n#include \"d3d9_panvk_copies.inc\"\n")
    replace(device, "    ShadowPassDraw();\n\n", "    CopyDraw();\n    ShadowPassDraw();\n\n")
    replace(device, "      cImageView = commonTex->GetSampleView(srgb)\n    ](DxvkContext* ctx) mutable {",
            "      cImageView = CopyView(commonTex, srgb)\n    ](DxvkContext* ctx) mutable {")
    replace(device, "    if (ShadowPassClear(Flags,", "    if (Flags & D3DCLEAR_TARGET)\n      CopyClear();\n    if (ShadowPassClear(Flags,")
    before = "    if (fastPath) {\n      if (needsResolve) {\n        EmitResolveCS(dstImage, false);\n      } else {\n"
    replace(device, before, """    if (fastPath && !needsResolve && CopyHold(dstTextureInfo, srcTextureInfo, blitInfo)) {
      dstTextureInfo->SetNeedsReadback(dst->GetSubresource(), true);
      return D3D_OK;
    }
    CopyTouch(srcTextureInfo, false);
    CopyTouch(dstTextureInfo, true);

""" + before)
    # Everything else that reads or writes a render target outside of a draw.
    def function(start, line, add):
        replace(device, start + line, start + line + add)
    lock = "    D3D9DeviceLock lock = LockDevice();\n"
    function("    if (unlikely(srcTextureInfo->Desc()->Pool != D3DPOOL_SYSTEMMEM || dstTextureInfo->Desc()->Pool != D3DPOOL_DEFAULT))\n",
             "      return D3DERR_INVALIDCALL;\n", "\n    CopyTouch(dstTextureInfo, true);\n")
    function("    if (unlikely(srcTexInfo->Desc()->Pool != D3DPOOL_SYSTEMMEM || dstTexInfo->Desc()->Pool != D3DPOOL_DEFAULT))\n",
             "      return D3DERR_INVALIDCALL;\n", "\n    CopyTouch(dstTexInfo, true);\n")
    function("    if (dstTexInfo->Desc()->Pool == D3DPOOL_DEFAULT)\n",
             "      return this->StretchRect(pRenderTarget, nullptr, pDestSurface, nullptr, D3DTEXF_NONE);\n",
             "\n    CopyTouch(srcTexInfo, false);\n")
    function("            DWORD                   Flags) {\n" + lock + "\n",
             "    UINT Subresource = pResource->CalcSubresource(Face, MipLevel);\n", "\n    CopyTouch(pResource, true);\n")
    function("        D3D9CommonTexture*      pResource,\n        UINT                    Subresource) {\n\n",
             "    const Rc<DxvkImage> image = pResource->GetImage();\n    auto formatInfo  = lookupFormatInfo(image->info().format);\n",
             "    CopyTouch(pResource, true);\n")
    before = "    Rc<DxvkImageView> rtView = dst->GetRenderTargetView(false);\n\n    VkClearValue clearValue;\n    DecodeD3DCOLOR(Color, clearValue.color.float32);\n"
    replace(device, before, "    CopyTouch(dstTextureInfo, true);\n\n" + before)
    before = "    D3D9Format backBufferFmt = EnumerateFormat(pPresentationParameters->BackBufferFormat);\n    bool unlockedFormats = m_implicitSwapchain != nullptr"
    replace(device, before, "    CopyAll();\n" + before)
    # Whoever waits for the CS thread or the GPU must not have the CS thread wait for a word from here.
    before = "    m_csThread.synchronize(SequenceNumber);\n"
    replace(device, before, "    CopyNeeded(nullptr);\n" + before)
    before = "    uint64_t chunkId = GetCurrentSequenceNumber();\n    uint64_t submissionId = m_submissionFence->value();\n\n    if (m_flushTracker.considerFlush("
    replace(device, before, "    if (FlushType == GpuFlushType::ImplicitSynchronization || FlushType == GpuFlushType::ExplicitFlush)\n"
            "      CopyNeeded(nullptr);\n\n" + before)


def clears_and_submits(replace, d3d9):
    """Partial clears inside the next pass, and no submission of DXVK's own choice while a pass goes on."""
    device = d3d9 / "d3d9_device.cpp"
    before = "    // This becomes pretty unreadable in one singular if statement...\n"
    replace(device, before, "    ClearRelease();\n    if (ClearHold(Flags, Count && pRects, offset, extent, Color, Z, Stencil))\n      return D3D_OK;\n\n" + before)
    before = "      BindFramebuffer();\n\n    if (m_flags.test(D3D9DeviceFlag::DirtyViewportScissor))\n      BindViewportAndScissor();\n"
    replace(device, before, before.replace("      BindFramebuffer();\n\n", "      BindFramebuffer();\n    if (unlikely(!m_clearHeld.empty()))\n      ClearRelease();\n\n"))
    replace(device, "    CopyAll();\n", "    ClearRelease();\n    CopyAll();\n")
    # Copies of any kind, ResolveZ among them.
    for before in ("    CopyTouch(srcTextureInfo, false);\n    CopyTouch(dstTextureInfo, true);\n",
                   "    m_passBroken = true;\n    m_stencilZero = nullptr;\n\n    const D3D9_COMMON_TEXTURE_DESC* srcDesc"):
        replace(device, before, "    ClearRelease();\n" + before)
    before = "    uint64_t chunkId = GetCurrentSequenceNumber();\n    uint64_t submissionId = m_submissionFence->value();\n\n    if (m_flushTracker.considerFlush("
    replace(device, before, "    if (SubmitLater(FlushType))\n      return;\n\n" + before)


def blank_draws(replace, d3d9):
    """Draws without any effect are left out (BlankDraw in dxvk/panvk_device.inc)."""
    device = d3d9 / "d3d9_device.cpp"
    skip = "    if (unlikely(BlankDraw()))\n      return D3D_OK;\n\n"
    for before in ("    bool dynamicSysmemVBOs;\n    uint32_t firstIndex     = 0;\n    int32_t baseVertexIndex = 0;\n"
                   "    uint32_t vertexCount    = GetVertexCount(",
                   "    bool dynamicSysmemVBOs;\n    bool dynamicSysmemIBO;\n"):
        replace(device, before, skip + before)
    # These two leave the first stream, and the second one the index buffer, unset.
    prepare = ("    PrepareDraw(PrimitiveType, false, false);\n\n"
               "    uint32_t vertexCount = GetVertexCount(PrimitiveType, PrimitiveCount);\n\n")
    stream = ("    if (unlikely(BlankDraw())) {\n      m_state.vertexBuffers[0].vertexBuffer = nullptr;\n"
              "      m_state.vertexBuffers[0].offset       = 0;\n      m_state.vertexBuffers[0].stride       = 0;\n")
    for after, indices in (("    const uint32_t dataSize = GetUPDataSize(", ""),
                           ("    const uint32_t vertexDataSize = GetUPDataSize(", "      m_state.indices = nullptr;\n")):
        replace(device, prepare + after, stream + indices + "      return D3D_OK;\n    }\n\n" + prepare + after)
    lock = "(D3D9Query* pQuery) {\n    D3D9DeviceLock lock = LockDevice();\n"
    replace(device, "::Begin" + lock, "::Begin" + lock + "    m_queriesOpen.push_back(pQuery);\n")
    replace(device, "::End" + lock, "::End" + lock + "    m_queriesOpen.erase(std::remove(m_queriesOpen.begin(), "
            "m_queriesOpen.end(), pQuery), m_queriesOpen.end());\n")


def swapped_images(replace, dxvk):
    """A whole copy of a render target gives the target the source's memory (dxvk/panvk_swap.inc)."""
    image, view = dxvk / "dxvk_image.h", dxvk / "dxvk_image.cpp"
    replace(image, "namespace dxvk {\n\n  class DxvkImageView;\n",
            "#include <atomic>\n#include <mutex>\n#include <unordered_map>\n\nnamespace dxvk {\n\n  class DxvkImageView;\n")
    replace(image, "    DxvkPhysicalImage     m_image;\n", """    DxvkPhysicalImage     m_image;

    // Names the memory and the Vulkan image, which two images can exchange, see dxvk_panvk_swap.inc. The lock
    // covers the exchange and the creation of views, which other threads do.
    uint64_t              m_storage = nextStorage();
    static uint64_t nextStorage() { static std::atomic<uint64_t> n = { 0u }; return ++n; }
    static std::mutex& storageLock() { static std::mutex m; return m; }
""")
    replace(image, "    VkImageView             m_views[ViewCount];\n\n", """    VkImageView             m_views[ViewCount];

    // The views of the storage the image has now, and those of other storage it had.
    struct Views { VkImageView handles[ViewCount]; };
    uint64_t                            m_viewStorage = 0;
    std::unordered_map<uint64_t, Views> m_otherViews;
    void createViews();
    void followStorage();

""")
    replace(image, "        viewType = m_info.type;\n      return m_views[viewType];\n",
            "        viewType = m_info.type;\n"
            "      if (unlikely(m_viewStorage != m_image->m_storage))\n        const_cast<DxvkImageView*>(this)->followStorage();\n"
            "      return m_views[viewType];\n")
    replace(view, "  : m_vkd(vkd), m_image(image), m_info(info) {\n    for (uint32_t i = 0; i < ViewCount; i++)\n      m_views[i] = VK_NULL_HANDLE;\n",
            """  : m_vkd(vkd), m_image(image), m_info(info) {
    std::lock_guard<std::mutex> lock(DxvkImage::storageLock());
    createViews();
  }


  void DxvkImageView::followStorage() {
    std::lock_guard<std::mutex> lock(DxvkImage::storageLock());
    Views& old = m_otherViews[m_viewStorage];
    std::copy(std::begin(m_views), std::end(m_views), std::begin(old.handles));
    auto known = m_otherViews.find(m_image->m_storage);
    if (known == m_otherViews.end())
      return createViews();
    std::copy(std::begin(known->second.handles), std::end(known->second.handles), std::begin(m_views));
    m_otherViews.erase(known);
    m_viewStorage = m_image->m_storage;
  }


  void DxvkImageView::createViews() {
    m_viewStorage = m_image->m_storage;
    for (uint32_t i = 0; i < ViewCount; i++)
      m_views[i] = VK_NULL_HANDLE;
""")
    replace(view, "      m_vkd->vkDestroyImageView(m_vkd->device(), m_views[i], nullptr);\n",
            "      m_vkd->vkDestroyImageView(m_vkd->device(), m_views[i], nullptr);\n"
            "    for (const auto& other : m_otherViews)\n      for (VkImageView handle : other.second.handles)\n"
            "        m_vkd->vkDestroyImageView(m_vkd->device(), handle, nullptr);\n")

    # The draw that fills the source again needs a pipeline that fits a pass with a depth target.
    header, source = dxvk / "dxvk_meta_copy.h", dxvk / "dxvk_meta_copy.cpp"
    replace(dxvk / "meson.build", "  'shaders/dxvk_copy_color_2d.frag',\n", "  'shaders/dxvk_copy_color_2d.frag',\n  'shaders/dxvk_panvk_preload.frag',\n")
    replace(header, "    VkSampleCountFlagBits samples;\n\n    bool eq", "    VkSampleCountFlagBits samples;\n    bool                  preload = false;       // see dxvk_panvk_swap.inc\n"
            "    VkFormat              depth   = VK_FORMAT_UNDEFINED;\n\n    bool eq")
    replace(header, "          && this->samples  == other.samples;\n", "          && this->samples  == other.samples\n          && this->preload  == other.preload\n          && this->depth    == other.depth;\n")
    replace(header, "           ^ (uint32_t(samples) << 4)\n", "           ^ (uint32_t(samples) << 4)\n           ^ (uint32_t(depth)   << 20) ^ (uint32_t(preload) << 7)\n")
    replace(header, "            VkSampleCountFlagBits dstSamples);\n", "            VkSampleCountFlagBits dstSamples,\n            bool                  preload = false,\n            VkFormat              depth   = VK_FORMAT_UNDEFINED);\n")
    replace(header, "    FragShaders m_color;\n", "    VkShaderModule m_preload = VK_NULL_HANDLE;\n\n    FragShaders m_color;\n")
    replace(source, "#include <dxvk_copy_color_2d.h>\n", "#include <dxvk_copy_color_2d.h>\n#include <dxvk_panvk_preload.h>\n")
    replace(source, "          VkSampleCountFlagBits dstSamples) {\n", "          VkSampleCountFlagBits dstSamples,\n          bool                  preload,\n          VkFormat              depth) {\n")
    replace(source, "    key.samples  = dstSamples;\n", "    key.samples  = dstSamples;\n    key.preload  = preload;\n    key.depth    = depth;\n")
    replace(source, "    m_vkd->vkDestroyShaderModule(m_vkd->device(), m_depthStencil.fragMs, nullptr);\n",
            "    m_vkd->vkDestroyShaderModule(m_vkd->device(), m_preload, nullptr);\n    m_vkd->vkDestroyShaderModule(m_vkd->device(), m_depthStencil.fragMs, nullptr);\n")
    before = "    stages[stageCount++] = VkPipelineShaderStageCreateInfo {\n      VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0,\n      VK_SHADER_STAGE_FRAGMENT_BIT, psModule, \"main\" };\n"
    replace(source, before, "    if (key.preload) {\n      if (!m_preload)\n        m_preload = createShaderModule(dxvk_panvk_preload);\n      psModule = m_preload;\n    }\n\n" + before)
    replace(source, "    VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rtState };\n",
            """    VkPipelineDepthStencilStateCreateInfo dsUnused = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    if (key.preload && key.depth) {
      const auto depthAspect = lookupFormatInfo(key.depth)->aspectMask;
      if (depthAspect & VK_IMAGE_ASPECT_DEPTH_BIT)
        rtState.depthAttachmentFormat = key.depth;
      if (depthAspect & VK_IMAGE_ASPECT_STENCIL_BIT)
        rtState.stencilAttachmentFormat = key.depth;
    }

    VkGraphicsPipelineCreateInfo info = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rtState };
""")
    replace(source, "    info.pDynamicState          = &dynState;\n    info.layout                 = pipelineLayout;\n    info.basePipelineIndex      = -1;\n    \n    VkPipeline result = VK_NULL_HANDLE;\n    if (m_vkd->vkCreateGraphicsPipelines(",
            "    if (key.preload && key.depth)\n      info.pDepthStencilState   = &dsUnused;\n"
            "    info.pDynamicState          = &dynState;\n    info.layout                 = pipelineLayout;\n    info.basePipelineIndex      = -1;\n    \n    VkPipeline result = VK_NULL_HANDLE;\n    if (m_vkd->vkCreateGraphicsPipelines(")

    context, code = dxvk / "dxvk_context.h", dxvk / "dxvk_context.cpp"
    replace(context, "    void setPassArea(const PassRect& area, const Rc<DxvkImage>& image) {\n", """    // PanVK, see dxvk_panvk_swap.inc
    bool swapCopy(const Rc<DxvkImage>& dst, const Rc<DxvkImage>& src);

    void setPassArea(const PassRect& area, const Rc<DxvkImage>& image) {
""")
    replace(context, "    PassRect      m_passWant, m_passArea;\n", """    PassRect      m_passWant, m_passArea;

    // After swapCopy: the image whose content is still only in the other one. No render pass is open until then.
    Rc<DxvkImage> m_swapEmpty, m_swapFull;
    void swapFinish(const DxvkImage* used);
    bool swapFits(const DxvkFramebufferInfo& framebuffer, const DxvkRenderPassOps& ops) const;
    void swapPreload(const DxvkFramebufferInfo& framebuffer);

""")
    before = "  void DxvkContext::startRenderPass() {\n    if (!m_flags.test(DxvkContextFlag::GpRenderPassBound)) {\n"
    replace(code, before, "#include \"dxvk_panvk_swap.inc\"\n\n" + before +
            "      if (unlikely(m_swapEmpty != nullptr) && m_state.om.framebufferInfo.findAttachmentImage(m_swapEmpty.ptr()) < 0)\n        swapFinish(nullptr);\n\n")
    replace(dxvk / "dxvk_framebuffer.h", "    int32_t findAttachment(const Rc<DxvkImageView>& view) const;\n", """    int32_t findAttachmentImage(const DxvkImage* image) const {
      for (uint32_t i = 0; i < m_attachmentCount; i++)
        if (getAttachment(i).view->image().ptr() == image)
          return int32_t(i);
      return -1;
    }

    int32_t findAttachment(const Rc<DxvkImageView>& view) const;
""")
    before = "    const DxvkFramebufferSize fbSize = framebufferInfo.size();\n\n    this->renderPassEmitInitBarriers(framebufferInfo, ops);\n"
    replace(code, before, """    bool preload = false;
    if (unlikely(m_swapEmpty != nullptr)) {
      preload = swapFits(framebufferInfo, ops);
      if (!preload)
        swapFinish(nullptr);
    }

""" + before)
    before = "    VkRenderingInfo renderingInfo = { VK_STRUCTURE_TYPE_RENDERING_INFO };\n    renderingInfo.renderArea.offset = VkOffset2D { 0, 0 };\n    renderingInfo.renderArea.extent = VkExtent2D { fbSize.width, fbSize.height };\n"
    replace(code, before, "    if (preload)   // drawn below instead\n      colorInfos[0].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;\n\n" + before)
    before = "    for (uint32_t i = 0; i < framebufferInfo.numAttachments(); i++) {\n      m_cmd->trackResource<DxvkAccess::None> (framebufferInfo.getAttachment(i).view);\n"
    replace(code, before, "    if (preload)\n      swapPreload(framebufferInfo);\n\n" + before)
    # Everything else that touches one of the two.
    before = "    // Images that can't be used as attachments are always in their\n    // default layout, so we don't have to do anything in this case\n"
    replace(code, before, "    if (unlikely(m_swapEmpty != nullptr))\n      swapFinish(image.ptr());\n\n" + before)
    before = "  bool DxvkContext::commitComputeState() {\n    this->spillRenderPass(false);\n"
    replace(code, before, before + "    if (unlikely(m_swapEmpty != nullptr))\n      swapFinish(nullptr);\n")
    before = "    DxvkColorAttachmentOps colorOp;\n    colorOp.loadOp        = VK_ATTACHMENT_LOAD_OP_LOAD;\n    colorOp.loadLayout    = imageView->imageInfo().layout;\n"
    replace(code, before, "    if (unlikely(m_swapEmpty != nullptr) && attachmentIndex < 0)\n      swapFinish(imageView->image().ptr());\n\n" + before)
    before = "    if (attachmentIndex < 0) {\n      this->spillRenderPass(false);\n\n      if (m_execBarriers.isImageDirty(imageView->image(), imageView->imageSubresources(), DxvkAccess::Write))\n"
    replace(code, before, "    if (unlikely(m_swapEmpty != nullptr) && attachmentIndex < 0)\n      swapFinish(imageView->image().ptr());\n\n" + before)


def apply(work, root, replace, write):
    for name, place in FILES.items():
        write(work / place, (root / "dxvk" / name).read_bytes())
    dxvk, d3d9 = work / "src/dxvk", work / "src/d3d9"
    switches(replace, dxvk, d3d9)
    memory_blocks(replace, dxvk)
    whole_passes(replace, dxvk, d3d9)
    etc2_textures(replace, dxvk, d3d9)
    etc2_on_gpu(replace, write, root, d3d9)
    uploads(replace, dxvk, d3d9)
    ordinary_memory(replace, d3d9)
    unread_copies(replace, d3d9)
    clears_and_submits(replace, d3d9)
    blank_draws(replace, d3d9)
    swapped_images(replace, dxvk)
