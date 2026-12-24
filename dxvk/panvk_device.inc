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

  // From the swap chain, once per frame and under the device lock.
  void D3D9DeviceEx::PanvkFrame() {
    if (!m_panvk.active)
      return;
    if (m_passStep) { m_passGuess[m_passStep] = false; m_passStep = 0; }
    m_passBroken = true;
    m_passSeen.clear();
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

  /* Before every draw. m_stencilZero is the depth image whose stencil is 0 everywhere outside m_stencilMarked, so a
   * pass that only marks a volume needs no more than the volume's box, and the clear after it no more than the mark. */
  void D3D9DeviceEx::ShadowPassDraw() {
    if (!m_panvk.shadowBoxes)
      return;
    PassRect want;
    if (m_state.renderStates[D3DRS_STENCILENABLE] && m_state.depthStencil != nullptr && m_stencilZero != nullptr
     && m_state.depthStencil->GetCommonTexture()->GetImage() == m_stencilZero) {
      if (m_volumeKnown) {
        want = m_volume;
        m_stencilMarked.add(want);
      } else {
        m_stencilZero = nullptr;   // this draw may mark anything
      }
    }
    m_volumeKnown = false;
    if (m_areaKnown && want.full() && m_area.full())
      return;
    m_area = want;
    m_areaKnown = true;
    Rc<DxvkImage> image;
    if (!want.full())
      image = m_stencilZero;
    EmitCs([cWant = want, cImage = std::move(image)] (DxvkContext* ctx) {
      ctx->setPassArea(cWant, cImage);
    });
  }

  // True when the clear is done: only the part that shadow volumes have marked needs it.
  bool D3D9DeviceEx::ShadowPassClear(DWORD flags, bool rects, VkOffset3D offset, VkExtent3D extent, DWORD stencil) {
    if (!m_panvk.shadowBoxes)
      return false;
    m_areaKnown = false;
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

