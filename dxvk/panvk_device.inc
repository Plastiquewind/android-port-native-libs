  /* Whole render passes on tilers, used on PanVK only (panvk_tuning.h). Every split of a pass stores and loads its
   * attachments again. D3D9 lets a game change the write masks and the depth test between draws, and upstream leaves
   * an attachment out of the pass while no draw uses it, which starts another pass. */

  // Colour target 0 when no colour is written, but a draw marks stencil or the pass is expected to go on with colour.
  uint32_t D3D9DeviceEx::PassKeepsColor() const {
    if (!m_panvk.marking || !(m_boundRTs & 1u) || (m_anyColorWrites & m_psShaderMasks.rtMask & m_boundRTs)
     || !(m_state.renderStates[D3DRS_STENCILENABLE] || m_passWantColor) || m_state.depthStencil == nullptr)
      return 0;
    // A shader that writes the target although the write mask is empty, or the reverse, changes nothing: the
    // pipeline's own write mask stays empty for this draw.
    D3D9Surface* rt = m_state.renderTargets[0].ptr();
    if (!PassPairFits(rt, m_state.depthStencil.ptr()))
      return 0;
    if (rt->GetBaseTexture() != nullptr) {
      const uint32_t used = m_activeTextureRTs & (m_psShaderMasks.samplerMask | m_vsShaderMasks.samplerMask);
      for (uint32_t i : bit::BitMask(used))
        if (m_state.textures[i] == rt->GetBaseTexture())
          return 0;
    }
    return 1u;
  }

  // The depth target while a draw does not use it, but the pass is expected to go on with it.
  bool D3D9DeviceEx::PassKeepsDepth() const {
    if (!m_passWantDepth || !(m_boundRTs & 1u) || m_state.depthStencil == nullptr || m_activeHazardsDS)
      return false;
    D3D9Surface* ds = m_state.depthStencil.ptr();
    if (!PassPairFits(m_state.renderTargets[0].ptr(), ds))
      return false;
    if (ds->GetBaseTexture() != nullptr) {
      const uint32_t used = m_activeTextures & (m_psShaderMasks.samplerMask | m_vsShaderMasks.samplerMask);
      for (uint32_t i : bit::BitMask(used))
        if (m_state.textures[i] == ds->GetBaseTexture())
          return false;
    }
    return true;
  }

  bool D3D9DeviceEx::PassPairFits(D3D9Surface* rt, D3D9Surface* ds) {
    if (rt->GetMipLevel() != 0 || ds->GetMipLevel() != 0)
      return false;
    const auto& r = rt->GetCommonTexture()->GetImage()->info();
    const auto& d = ds->GetCommonTexture()->GetImage()->info();
    return r.extent.width == d.extent.width && r.extent.height == d.extent.height && r.sampleCount == d.sampleCount;
  }

  /* Whether a draw that uses only one half of a colour and depth pair keeps the other half attached. It does when the
   * pass in progress has both already, or when the same step of the last frame was followed by one that needed both.
   * A wrong guess costs a load and a store, never a wrong picture. The images' addresses only name a step here:
   * nothing goes through them, and a new image at an old address is one more wrong guess. */
  void D3D9DeviceEx::PassDecide() {
    const uint32_t colors = m_anyColorWrites & m_psShaderMasks.rtMask & m_boundRTs;
    PassState now;
    if ((m_boundRTs & 1u) && !(colors & ~1u))
      now.rt = m_state.renderTargets[0]->GetCommonTexture()->GetImage().ptr();
    if (m_state.depthStencil != nullptr)
      now.ds = m_state.depthStencil->GetCommonTexture()->GetImage().ptr();
    now.color = colors != 0;
    now.depth = now.ds != nullptr && (m_state.renderStates[D3DRS_ZENABLE]
      || m_state.renderStates[D3DRS_ZWRITEENABLE] || m_state.renderStates[D3DRS_STENCILENABLE]);

    const bool pair = now.rt != nullptr && now.ds != nullptr;
    const bool same = pair && !m_passBroken && m_pass.rt == now.rt && m_pass.ds == now.ds;
    if (same && m_pass.color == now.color && m_pass.depth == now.depth)
      return;   // nothing new, the decision stands
    if (!same)
      SubmitNow();

    if (m_passStep) {
      m_passGuess[m_passStep] = same && ((m_pass.color && now.depth) || (m_pass.depth && now.color));
      m_passStep = 0;
    }

    m_passWantColor = m_passWantDepth = false;
    if (pair && now.color != now.depth) {
      const bool goesOn = same && m_pass.hadColor && m_pass.hadDepth;
      uint64_t key = (uint64_t(reinterpret_cast<uintptr_t>(now.rt)) * 0x9e3779b97f4a7c15ull)
                   ^ (uint64_t(reinterpret_cast<uintptr_t>(now.ds)) * 0xc2b2ae3d27d4eb4full) ^ (now.color ? 1u : 2u);
      key = (key + m_passSeen[key]++) * 0x9e3779b97f4a7c15ull | 1u;   // the n-th such step of this frame
      m_passStep = key;
      auto guess = m_passGuess.find(key);
      const bool want = goesOn || (guess != m_passGuess.end() && guess->second);
      m_passWantColor = want && now.depth;
      m_passWantDepth = want && now.color;
    }
    m_pass = now;
    m_passBroken = false;
  }

  /* A draw that writes no color, has no depth and stencil buffer and is not counted by a query. Interfaces draw their
   * masks this way when the target they are shown on has no stencil buffer. A Mali GPU can take hundreds of
   * milliseconds for one. */
  bool D3D9DeviceEx::BlankDraw() const {
    if (!m_panvk.blank || m_state.depthStencil != nullptr || !m_queriesOpen.empty())
      return false;
    for (uint32_t i = 0; i < m_state.renderTargets.size(); i++)
      if (m_state.renderTargets[i] != nullptr && m_state.renderStates[ColorWriteIndex(i)] != 0)
        return false;
    return true;
  }

  /* A clear of part of the targets: of the depth target alone, or of the only colour target with or without depth
   * (switch "colors"). DXVK gives each target a pass of its own over all of the image, unless the targets of the last
   * draw happen to be those of the next one. A game that draws its shadow maps into a part of one texture pays that for
   * every light. Here the clear waits for the next draw and is recorded right before it, when the draw's targets are
   * bound. The order of the commands stays the same: everything else that could look at the image first records it. */
  bool D3D9DeviceEx::ClearHold(DWORD flags, bool rects, VkOffset3D offset, VkExtent3D extent, D3DCOLOR color, float z, DWORD stencil) {
    if (!m_panvk.clears || rects || !extent.width || !extent.height)
      return false;
    if (flags & D3DCLEAR_TARGET)
      return ClearHoldColor(flags, offset, extent, color, z, stencil);
    return ClearHoldDepth(flags, offset, extent, z, stencil);
  }

  // Both or neither: the depth part of a clear must not wait while the colour part is recorded, or DXVK's order changes.
  bool D3D9DeviceEx::ClearHoldColor(DWORD flags, VkOffset3D offset, VkExtent3D extent, D3DCOLOR color, float z, DWORD stencil) {
    if (!m_panvk.colors || m_boundRTs != 1u || m_state.renderTargets[0] == nullptr || offset.x < 0 || offset.y < 0)
      return false;
    D3D9Surface* rt = m_state.renderTargets[0].ptr();
    D3D9CommonTexture* tex = rt->GetCommonTexture();
    const Rc<DxvkImageView> view = rt->GetRenderTargetView(m_state.renderStates[D3DRS_SRGBWRITEENABLE]);
    const auto size = rt->GetSurfaceExtent();
    if (view == nullptr || !CopyFits(tex) || uint32_t(offset.x) >= size.width || uint32_t(offset.y) >= size.height)
      return false;
    const VkExtent3D part = { std::min(extent.width, size.width - offset.x), std::min(extent.height, size.height - offset.y), 1u };
    if (part.width == size.width && part.height == size.height)
      return false;   // DXVK makes this one part of the next pass itself
    CopyClear();   // copies of the target as it was; also records what is held, so before the depth part
    if ((flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) && m_state.depthStencil != nullptr
     && !ClearHoldDepth(flags, offset, extent, z, stencil))
      return false;
    VkClearValue value = { };
    DecodeD3DCOLOR(color, value.color.float32);
    m_clearHeld.push_back({ view, offset, part, VK_IMAGE_ASPECT_COLOR_BIT, value });
    return true;
  }

  bool D3D9DeviceEx::ClearHoldDepth(DWORD flags, VkOffset3D offset, VkExtent3D extent, float z, DWORD stencil) {
    if (m_state.depthStencil == nullptr)
      return false;
    D3D9Surface* ds = m_state.depthStencil.ptr();
    const D3D9Format format = ds->GetCommonTexture()->Desc()->Format;
    const auto size = ds->GetSurfaceExtent();
    if (format == D3D9Format::D16_LOCKABLE || format == D3D9Format::D32F_LOCKABLE || format == D3D9Format::D32_LOCKABLE
     || format == D3D9Format::S8_LOCKABLE || offset.x < 0 || offset.y < 0
     || uint32_t(offset.x) >= size.width || uint32_t(offset.y) >= size.height)
      return false;
    extent.width  = std::min(extent.width,  size.width  - offset.x);
    extent.height = std::min(extent.height, size.height - offset.y);
    if (extent.width == size.width && extent.height == size.height)
      return false;   // DXVK makes this one part of the next pass itself

    VkImageAspectFlags aspect = 0;
    if (flags & D3DCLEAR_ZBUFFER) aspect |= VK_IMAGE_ASPECT_DEPTH_BIT;
    if (flags & D3DCLEAR_STENCIL) aspect |= VK_IMAGE_ASPECT_STENCIL_BIT;
    aspect &= lookupFormatInfo(ds->GetCommonTexture()->GetFormatMapping().FormatColor)->aspectMask;
    if (!aspect)
      return false;
    VkClearValue value = { };
    value.depthStencil = { z, stencil };
    m_clearHeld.push_back({ ds->GetDepthStencilView(), offset, extent, aspect, value });
    return true;
  }

  void D3D9DeviceEx::ClearRelease() {
    if (likely(m_clearHeld.empty()))
      return;
    EmitCs([cClears = std::exchange(m_clearHeld, { })] (DxvkContext* ctx) {
      for (const auto& c : cClears)
        ctx->clearImageView(c.view, c.offset, c.extent, c.aspect, c.value);
    });
    m_areaKnown = false;   // the clear may have widened the area of the pass
  }

  /* Whether a submission that DXVK would only like to make waits until the pass is over. It would cut the pass in two,
   * and both halves store and load all targets. Many recorded commands do not wait. */
  bool D3D9DeviceEx::SubmitLater(GpuFlushType type) {
    if (!m_panvk.submits || m_passBroken || (type != GpuFlushType::ImplicitWeakHint && type != GpuFlushType::ImplicitStrongHint))
      return false;
    const uint64_t now = GetCurrentSequenceNumber();
    if (!m_submitSince) {
      m_submitSince = std::max<uint64_t>(now, 1);
      m_submitHint  = type;
    }
    m_submitHint = std::min(m_submitHint, type);
    return now - m_submitSince < 16;
  }

  // The pass is over.
  void D3D9DeviceEx::SubmitNow() {
    if (!m_submitSince)
      return;
    m_submitSince = 0;
    m_passBroken = true;
    ConsiderFlush(m_submitHint);
  }

  // From the swap chain, once per frame and under the device lock.
  void D3D9DeviceEx::PanvkFrame() {
    if (!m_panvk.active)
      return;
    ClearRelease();
    m_submitSince = 0;   // presenting submits
    if (m_passStep) { m_passGuess[m_passStep] = false; m_passStep = 0; }
    m_passBroken = true;
    m_passSeen.clear();
    CopyFrame();
    if (m_passGuess.size() > 4096)
      m_passGuess.clear();
    m_stencilZero = nullptr;   // also lets go of the image
    if (m_panvk.awake) {
      m_keepAwake.frame();
      const std::string message = m_keepAwake.message();
      if (!message.empty())
        Logger::info("PanVK: keeps a CPU core awake: " + message);
    }
  }

  /* Shadow volumes: the box of a volume that is about to be drawn from user memory (shadow_volume_box.h). */
  void D3D9DeviceEx::ShadowVolume(const void* corners, uint32_t count, uint32_t stride, D3DPRIMITIVETYPE type, uint32_t primitives) {
    m_volumeKnown = false;
    if (!m_panvk.shadowBoxes || count != 8 || stride != 12 || type != D3DPT_TRIANGLELIST || primitives != 12
     || !m_state.renderStates[D3DRS_STENCILENABLE] || m_state.depthStencil == nullptr || m_state.vertexShader == nullptr)
      return;
    float c[4][4];
    for (uint32_t i = 0; i < 4; i++)
      for (uint32_t j = 0; j < 4; j++)
        c[i][j] = m_state.vsConsts->fConsts[i].data[j];
    const D3DVIEWPORT9& vp = m_state.viewport;
    const auto extent = m_state.depthStencil->GetSurfaceExtent();
    m_volumeKnown = shadowVolumeBox(c, corners, stride,
      { float(vp.X), float(vp.Y), float(vp.Width), float(vp.Height) }, extent.width, extent.height, &m_volume);
  }

  // The part of the targets that the viewport lets a draw reach, in whole tiles; empty when that is all of them.
  PassRect D3D9DeviceEx::PassViewport() const {
    PassRect r;
    if (!m_panvk.areas)
      return r;
    uint32_t width = 0, height = 0;
    auto size = [&] (const D3D9Surface* s) {
      if (s == nullptr) return;
      const auto e = s->GetSurfaceExtent();
      width = std::max(width, e.width);
      height = std::max(height, e.height);
    };
    for (const auto& rt : m_state.renderTargets)
      size(rt.ptr());
    size(m_state.depthStencil.ptr());
    const D3DVIEWPORT9& vp = m_state.viewport;
    const uint64_t x1 = (uint64_t(vp.X) + vp.Width + 31) & ~31ull, y1 = (uint64_t(vp.Y) + vp.Height + 31) & ~31ull;
    r.x0 = int32_t(std::min<uint64_t>(vp.X & ~31u, width));
    r.y0 = int32_t(std::min<uint64_t>(vp.Y & ~31u, height));
    r.x1 = int32_t(std::min<uint64_t>(x1, width));
    r.y1 = int32_t(std::min<uint64_t>(y1, height));
    if (r.full() || (!r.x0 && !r.y0 && uint32_t(r.x1) == width && uint32_t(r.y1) == height))
      r = PassRect();
    return r;
  }

  /* Before every draw. m_stencilZero is the depth image whose stencil is 0 everywhere outside m_stencilMarked, so a
   * pass that only marks a volume needs no more than the volume's box, and the clear after it no more than the mark. */
  void D3D9DeviceEx::ShadowPassDraw() {
    if (!m_panvk.shadowBoxes && !m_panvk.areas)
      return;
    PassRect want;
    if (m_panvk.shadowBoxes && m_state.renderStates[D3DRS_STENCILENABLE] && m_state.depthStencil != nullptr && m_stencilZero != nullptr
     && m_state.depthStencil->GetCommonTexture()->GetImage() == m_stencilZero) {
      if (m_volumeKnown) {
        want = m_volume;
        m_stencilMarked.add(want);
      } else {
        m_stencilZero = nullptr;   // this draw may mark anything
      }
    }
    m_volumeKnown = false;
    Rc<DxvkImage> image;
    if (!want.full())
      image = m_stencilZero;
    else
      want = PassViewport();
    if (m_areaKnown && want == m_area && image.ptr() == m_areaImage)
      return;
    m_area = want;
    m_areaImage = image.ptr();   // only compared
    m_areaKnown = true;
    EmitCs([cWant = want, cImage = std::move(image)] (DxvkContext* ctx) {
      ctx->setPassArea(cWant, cImage);
    });
  }

  // True when the clear is done: only the part that shadow volumes have marked needs it.
  bool D3D9DeviceEx::ShadowPassClear(DWORD flags, bool rects, VkOffset3D offset, VkExtent3D extent, DWORD stencil) {
    m_areaKnown = false;
    if (!m_panvk.shadowBoxes)
      return false;
    if (!(flags & D3DCLEAR_STENCIL) || m_state.depthStencil == nullptr)
      return false;
    D3D9Surface* ds = m_state.depthStencil.ptr();
    const Rc<DxvkImage>& image = ds->GetCommonTexture()->GetImage();
    const auto size = ds->GetSurfaceExtent();
    const PassRect area = { offset.x, offset.y, offset.x + int32_t(extent.width), offset.y + int32_t(extent.height) };
    const bool known = image == m_stencilZero;

    if (flags == D3DCLEAR_STENCIL && !rects && !stencil && known && !area.full()
     && (m_stencilMarked.full() || area.contains(m_stencilMarked))) {
      if (!m_stencilMarked.full()) {
        EmitCs([cView = ds->GetDepthStencilView(), r = m_stencilMarked] (DxvkContext* ctx) {
          VkClearValue value = { };
          ctx->clearImageView(cView, VkOffset3D { r.x0, r.y0, 0 },
            VkExtent3D { uint32_t(r.x1 - r.x0), uint32_t(r.y1 - r.y0), 1u }, VK_IMAGE_ASPECT_STENCIL_BIT, value);
        });
        m_stencilMarked = PassRect();
      }
      return true;
    }

    const bool whole = !rects && offset.x <= 0 && offset.y <= 0 && area.x1 >= int32_t(size.width) && area.y1 >= int32_t(size.height);
    if (whole && !stencil && ds->GetMipLevel() == 0 && image->info().numLayers == 1) {
      m_stencilZero = image;
      m_stencilMarked = PassRect();
    } else if (known && stencil) {
      m_stencilZero = nullptr;
    }
    return false;
  }

