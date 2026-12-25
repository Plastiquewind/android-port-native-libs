  /* Large DXT textures become ETC2 in a compute shader, used on PanVK only (panvk_tuning.h). The blocks are converted
   * where they lie, in the staging buffer the copy to the image reads. */

  // At device creation: DXVK then compiles the two pipelines in the background, which takes some tenths of a second.
  void D3D9DeviceEx::Etc2Shaders() {
    if (!m_panvk.gpu || LookupFormat(D3D9Format::DXT1).FormatColor != VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK)
      return;
    const DxvkBindingInfo binding = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, MaxNumResourceSlots - 1, VK_IMAGE_VIEW_TYPE_MAX_ENUM,
      VK_SHADER_STAGE_COMPUTE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
    DxvkShaderCreateInfo info;
    info.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.bindingCount = 1;
    info.bindings = &binding;
    m_etc2Shader[0] = new DxvkShader(info, SpirvCodeBuffer(d3d9_etc2_dxt5));
    m_etc2Shader[1] = new DxvkShader(info, SpirvCodeBuffer(d3d9_etc2_dxt1));
    for (const auto& shader : m_etc2Shader)
      m_dxvkDevice->registerShader(shader);
  }

  // Small textures are left to the CPU: each one needs a barrier of its own, and that costs more than their conversion.
  bool D3D9DeviceEx::Etc2FitsGpu(uint32_t blocks) const {
    constexpr uint32_t Fewest = 4096;   // 256x256 pixels
    return blocks >= Fewest && blocks <= 65535u * 64u && m_etc2Shader[0] != nullptr;
  }


  // The slice holds the DXT blocks already; the copy to the image is recorded after this.
  void D3D9DeviceEx::Etc2OnGpu(const DxvkBufferSlice& slice, uint32_t blocks, bool bc1) {
    DxvkBufferViewCreateInfo info;
    info.format      = VK_FORMAT_UNDEFINED;
    info.rangeOffset = slice.offset();
    info.rangeLength = slice.length();
    info.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    EmitCs([
      cView   = m_dxvkDevice->createBufferView(slice.buffer(), info),
      cShader = m_etc2Shader[bc1],
      cGroups = (blocks + 63u) / 64u
    ] (DxvkContext* ctx) mutable {
      ctx->bindShader<VK_SHADER_STAGE_COMPUTE_BIT>(std::move(cShader));
      ctx->bindResourceBufferView(VK_SHADER_STAGE_COMPUTE_BIT, MaxNumResourceSlots - 1, std::move(cView));
      ctx->dispatch(1, 1, cGroups);   // why z: see etc2_convert.comp
      ctx->bindResourceBufferView(VK_SHADER_STAGE_COMPUTE_BIT, MaxNumResourceSlots - 1, nullptr);
      ctx->pushConstants(0, 0, &cGroups);   // a dispatch takes the note that the next draw has new constants
    });
  }
