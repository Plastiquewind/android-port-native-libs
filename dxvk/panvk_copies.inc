  /* Copies of a render target that nobody looks at, used on PanVK only (panvk_tuning.h). A game that reads its scene
   * while it draws it copies the target again and again. On a tiler each full-size copy costs memory traffic and
   * ends the render pass, and some of them are replaced before anything reads them.
   *
   * StretchRect holds a plain copy (same format and size, same place) back. While the source stays as it is:
   *  - the same copy again does nothing,
   *  - a draw that reads the target of a whole copy reads the source instead,
   *  - a copy that covers the held one replaces it.
   * The copy is recorded when the source is about to change or anything else touches the target. Even then it can be
   * left out until the CS thread reaches it (copy_gate.h). The CS thread waits for that word, a little, where the same
   * step of the last frame turned out unused. A wrong guess costs time, never a wrong picture. */

  bool D3D9DeviceEx::CopyFits(D3D9CommonTexture* tex) {
    const auto& i = tex->GetImage()->info();
    return (tex->Desc()->Usage & D3DUSAGE_RENDERTARGET) && !tex->Desc()->IsBackBuffer && !tex->IsAutomaticMip()
        && i.type == VK_IMAGE_TYPE_2D && i.mipLevels == 1 && i.numLayers == 1 && i.sampleCount == VK_SAMPLE_COUNT_1_BIT;
  }

  // Draws that have the texture bound have to look up its view again.
  void D3D9DeviceEx::CopyRebind(const DxvkImage* dst) {
    for (uint32_t i : bit::BitMask(m_activeTextures)) {
      auto tex = GetCommonTexture(m_state.textures[i]);
      if (tex != nullptr && tex->GetImage().ptr() == dst)
        m_dirtyTextures |= 1u << i;
    }
  }

  // The target is read, or used in a way this code does not follow: its recorded copies have to be made.
  void D3D9DeviceEx::CopyNeeded(const DxvkImage* dst) {
    for (size_t i = 0; i < m_copiesOpen.size(); ) {
      if (dst == nullptr || m_copiesOpen[i].dst.ptr() == dst) {
        if (dst != nullptr)
          m_copyGuess[m_copiesOpen[i].step].unused = false;
        m_copiesOpen[i].gate->need();
        m_copiesOpen.erase(m_copiesOpen.begin() + i);
      } else i++;
    }
  }

  void D3D9DeviceEx::CopyRecord(size_t i, bool read) {
    HeldCopy c = std::move(m_copiesHeld[i]);
    m_copiesHeld.erase(m_copiesHeld.begin() + i);
    CopyRebind(c.dst.ptr());

    uint64_t key = (uint64_t(reinterpret_cast<uintptr_t>(c.dst.ptr())) * 0x9e3779b97f4a7c15ull)
                 ^ (uint64_t(reinterpret_cast<uintptr_t>(c.src.ptr())) * 0xc2b2ae3d27d4eb4full)
                 ^ (uint64_t(c.extent.width) << 32 | c.extent.height);
    c.step = (key + m_copySeen[key]++) * 0x9e3779b97f4a7c15ull;   // the n-th such copy of this frame
    c.gate = std::make_shared<CopyGate>();
    CopyGuess& guess = m_copyGuess[c.step];
    const bool wait = !read && guess.unused && guess.late < 8;
    if (read) {
      guess.unused = false;
      c.gate->need();
    }
    m_passBroken = true;

    EmitCs([cDst = c.dst, cSrc = c.src, cLayers = c.layers, cOffset = c.offset, cExtent = c.extent, cGate = c.gate, cWait = wait,
            cSwap = m_panvk.swaps && c.view[0] != nullptr]
    (DxvkContext* ctx) {
      if (cGate->run(cWait, std::chrono::microseconds(3000)) && !(cSwap && ctx->swapCopy(cDst, cSrc)))
        ctx->copyImage(cDst, cLayers, cOffset, cSrc, cLayers, cOffset, cExtent);
    });
    m_copyCount.recorded++;
    if (!read)
      m_copiesOpen.push_back(std::move(c));
  }

  // Before anything but a draw or a plain copy uses the texture.
  void D3D9DeviceEx::CopyTouch(D3D9CommonTexture* tex, bool write) {
    ClearRelease();   // a held clear comes first
    if (likely(m_copiesHeld.empty() && m_copiesOpen.empty()) || tex == nullptr || tex->GetImage() == nullptr)
      return;
    const DxvkImage* image = tex->GetImage().ptr();
    for (size_t i = 0; i < m_copiesHeld.size(); ) {
      if (m_copiesHeld[i].dst.ptr() == image)
        CopyRecord(i, true);
      else if (write && m_copiesHeld[i].src.ptr() == image)
        CopyRecord(i, false);
      else i++;
    }
    CopyNeeded(image);
  }

  void D3D9DeviceEx::CopyAll() {
    while (!m_copiesHeld.empty())
      CopyRecord(0, true);
    CopyNeeded(nullptr);
  }

  void D3D9DeviceEx::CopyClear() {
    for (const auto& rt : m_state.renderTargets)
      if (rt != nullptr)
        CopyTouch(rt->GetCommonTexture(), true);
  }

  // Before every draw, while its state is still to be applied.
  void D3D9DeviceEx::CopyDraw() {
    if (likely(m_copiesHeld.empty() && m_copiesOpen.empty()))
      return;
    const uint32_t used = m_activeTextures & (m_psShaderMasks.samplerMask | m_vsShaderMasks.samplerMask);
    auto reads = [&] (const DxvkImage* image) {
      for (uint32_t i : bit::BitMask(used)) {
        auto tex = GetCommonTexture(m_state.textures[i]);
        if (tex != nullptr && tex->GetImage().ptr() == image)
          return true;
      }
      return false;
    };
    auto bound = [&] (const DxvkImage* image, bool& writes) {
      bool found = false;
      for (uint32_t i = 0; i < m_state.renderTargets.size(); i++) {
        if (m_state.renderTargets[i] == nullptr || m_state.renderTargets[i]->GetCommonTexture()->GetImage().ptr() != image)
          continue;
        found = true;
        writes |= m_state.renderStates[ColorWriteIndex(i)] != 0;
      }
      return found;
    };
    for (size_t i = 0; i < m_copiesOpen.size(); ) {
      bool writes = false;
      const DxvkImage* dst = m_copiesOpen[i].dst.ptr();
      if (reads(dst) || bound(dst, writes)) {
        CopyNeeded(dst);
        i = 0;
      } else i++;
    }
    for (size_t i = 0; i < m_copiesHeld.size(); ) {
      const HeldCopy& c = m_copiesHeld[i];
      bool writes = false, ignored = false;
      const bool target = bound(c.src.ptr(), writes);
      const bool read = reads(c.dst.ptr()), over = bound(c.dst.ptr(), ignored);
      // The source cannot be read while it is a target itself, and it only stands in for a whole copy.
      if (over || (read && (target || c.view[0] == nullptr || c.view[1] == nullptr)))
        CopyRecord(i, true);
      else if (writes)
        CopyRecord(i, false);
      else i++;
    }
  }

  Rc<DxvkImageView> D3D9DeviceEx::CopyView(D3D9CommonTexture* tex, bool srgb) {
    for (const auto& c : m_copiesHeld)
      if (c.dst.ptr() == tex->GetImage().ptr() && c.view[0] != nullptr && c.view[1] != nullptr)
        return c.view[srgb ? 1 : 0];
    return tex->GetSampleView(srgb);
  }

  // From StretchRect. False when the copy is not one of the kind above and has to be made at once.
  bool D3D9DeviceEx::CopyHold(D3D9CommonTexture* dst, D3D9CommonTexture* src, const VkImageBlit& blit) {
    if (!m_panvk.copies)
      return false;
    const DxvkImage *d = dst->GetImage().ptr(), *s = src->GetImage().ptr();
    const VkOffset3D at = blit.srcOffsets[0], end = blit.srcOffsets[1];
    if (d == s || dst->Desc()->Format != src->Desc()->Format || !CopyFits(dst) || !CopyFits(src)
     || d->info().extent != s->info().extent || blit.dstOffsets[0] != at || blit.dstOffsets[1] != end)
      return false;

    ClearRelease();  // or the copy, recorded before a later draw, would come before a held clear of its images
    CopyNeeded(s);   // reads the source, so an earlier copy into it counts
    for (size_t i = 0; i < m_copiesHeld.size(); ) {
      if (m_copiesHeld[i].dst.ptr() == s)
        CopyRecord(i, true);
      else if (m_copiesHeld[i].src.ptr() == d)
        CopyRecord(i, false);
      else i++;
    }

    auto covers = [] (VkOffset3D a, VkExtent3D ae, VkOffset3D b, VkExtent3D be) {
      return a.x <= b.x && a.y <= b.y && a.x + int32_t(ae.width) >= b.x + int32_t(be.width)
          && a.y + int32_t(ae.height) >= b.y + int32_t(be.height);
    };
    const VkExtent3D extent = { uint32_t(end.x - at.x), uint32_t(end.y - at.y), 1u };
    m_copyCount.asked++;
    for (size_t i = 0; i < m_copiesHeld.size(); ) {
      const HeldCopy& c = m_copiesHeld[i];
      if (c.dst.ptr() != d) { i++; continue; }
      if (c.src.ptr() == s && covers(c.offset, c.extent, at, extent)) {
        m_copyCount.repeated++;
        return true;
      }
      if (covers(at, extent, c.offset, c.extent)) {
        m_copyCount.replaced++;
        m_copiesHeld.erase(m_copiesHeld.begin() + i);
      } else {
        CopyRecord(i, false);
      }
    }
    for (size_t i = 0; i < m_copiesOpen.size(); ) {
      const HeldCopy& c = m_copiesOpen[i];
      if (c.dst.ptr() != d || !covers(at, extent, c.offset, c.extent)) { i++; continue; }
      CopyGuess& guess = m_copyGuess[c.step];
      guess.unused = true;
      if (c.gate->drop())
        m_copyCount.dropped++;
      if (c.gate->late())
        guess.late++;
      m_copiesOpen.erase(m_copiesOpen.begin() + i);
    }

    if (m_copiesHeld.size() >= 8)
      CopyRecord(0, false);
    HeldCopy c;
    c.dst = dst->GetImage();
    c.src = src->GetImage();
    c.layers = blit.srcSubresource;
    c.offset = at;
    c.extent = extent;
    if (extent == s->info().extent) {
      c.view[0] = src->GetSampleView(false);
      c.view[1] = src->GetSampleView(true);
    }
    m_copiesHeld.push_back(std::move(c));
    CopyRebind(d);
    return true;
  }

  void D3D9DeviceEx::CopyFrame() {
    m_copySeen.clear();
    if (m_copyGuess.size() > 4096)
      m_copyGuess.clear();
  }

