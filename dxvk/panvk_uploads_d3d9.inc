  /* Texture uploads are held back until any other command is recorded, and then recorded together, used on PanVK only
   * (panvk_tuning.h). Why: see dxvk_panvk_uploads.inc. */
  void D3D9DeviceEx::HoldUpload(PanvkUpload&& upload) {
    const size_t most = m_panvk.uploads ? 256 : 1;
    m_uploads.push_back(std::move(upload));
    if (m_uploads.size() >= most)
      EmitUploads();
  }


  void D3D9DeviceEx::EmitUploads() {
    if (m_uploads.empty())
      return;
    // EmitCs comes back here, so the list has to be empty by then.
    EmitCs<false>([cUploads = std::exchange(m_uploads, { })] (DxvkContext* ctx) {
      std::vector<DxvkUpload> uploads;
      uploads.reserve(cUploads.size());
      for (const auto& upload : cUploads) {
        if (upload.job)
          Etc2Pool::finish(*upload.job);
        uploads.push_back(upload.data);
      }
      ctx->uploadImages(uploads.data(), uploads.size());
    });
  }
