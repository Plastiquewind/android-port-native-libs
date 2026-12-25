  /* Large DXT textures become ETC2 in a compute shader, used on PanVK only (panvk_tuning.h). The blocks are converted
   * where they lie, in the staging buffer the copy to the image reads. */

  void D3D9DeviceEx::Etc2Shaders() {
    if (m_panvk.gpu && LookupFormat(D3D9Format::DXT1).FormatColor == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK)
      m_etc2Pipelines = std::make_unique<DxvkEtc2Pipelines>(m_dxvkDevice,
        DxvkEtc2Pipelines::Code { d3d9_etc2_dxt5, sizeof(d3d9_etc2_dxt5) }, DxvkEtc2Pipelines::Code { d3d9_etc2_dxt1, sizeof(d3d9_etc2_dxt1) });
  }

  // Small textures are left to the CPU, which is quick with them.
  bool D3D9DeviceEx::Etc2FitsGpu(uint32_t blocks) const {
    constexpr uint32_t Fewest = 4096;   // 256x256 pixels
    return blocks >= Fewest && blocks <= 65535u * 64u && m_etc2Pipelines != nullptr && m_etc2Pipelines->ready();
  }
