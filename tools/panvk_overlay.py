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
    void ShadowVolume(const void* corners, uint32_t count, uint32_t stride, D3DPRIMITIVETYPE type, uint32_t primitives);
    void ShadowPassDraw();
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
    if (!m_passWant.full() && !lateClearCount && framebufferInfo.getDepthTarget().view != nullptr
     && framebufferInfo.getDepthTarget().view->image() == m_passWantImage) {
      // What lies outside the area must survive, so only attachments that are loaded and stored qualify.
      bool keep = depthInfo.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD && stencilInfo.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD;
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
    replace(device, before, """      const VkFormat stored = pDestTexture->GetFormatMapping().FormatColor;
      if (stored == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK || stored == VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK)
        Etc2Pool::convert(slice.mapPtr, srcData, extentBlockCount.width, extentBlockCount.height, extentBlockCount.depth,
          pitch, pitch * srcTexLevelExtentBlockCount.height, stored == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK);
      else
""" + "".join("  " + line for line in before.splitlines(True)))


def ordinary_memory(replace, d3d9):
    """Managed and system memory textures in ordinary memory. PanVK has no memory type that is both coherent and
    cached, which DXVK asks for, so their buffers land in uncached memory. The CPU reads that very slowly, and each
    lock and each upload reads the whole texture: a video's picture spent most of a frame there. This is the mode
    upstream uses in 32-bit Windows builds; elsewhere it never unmaps anything."""
    before = "    if (m_desc.Pool == D3DPOOL_SYSTEMMEM || m_desc.Pool == D3DPOOL_SCRATCH)\n      return D3D9_COMMON_TEXTURE_MAP_MODE_SYSTEMMEM;\n"
    replace(d3d9 / "d3d9_common_texture.cpp", before,
            "    if (m_desc.Pool != D3DPOOL_DEFAULT && m_device->GetDXVKDevice()->adapter()->panvkTuning().ram)\n"
            "      return D3D9_COMMON_TEXTURE_MAP_MODE_UNMAPPABLE;\n\n" + before)


def apply(work, root, replace, write):
    for name, place in FILES.items():
        write(work / place, (root / "dxvk" / name).read_bytes())
    dxvk, d3d9 = work / "src/dxvk", work / "src/d3d9"
    switches(replace, dxvk, d3d9)
    memory_blocks(replace, dxvk)
    whole_passes(replace, dxvk, d3d9)
    etc2_textures(replace, dxvk, d3d9)
    ordinary_memory(replace, d3d9)
