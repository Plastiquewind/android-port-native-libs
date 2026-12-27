  /* A whole copy without copying, used on PanVK only (panvk_tuning.h). A game that keeps a copy of its scene and draws
   * on pays for two transfers of the picture: the copy, and the load at the start of the next pass. Here the two
   * images exchange their memory. The target then has the content, and the source gets it back from there when the
   * next pass on it starts, with a draw that takes the place of the load. Anything else that wants the source first
   * makes the copy after all, the other way round. */

  // False when the two are not alike; the caller then copies.
  bool DxvkContext::swapCopy(const Rc<DxvkImage>& dst, const Rc<DxvkImage>& src) {
    const auto &d = dst->info(), &s = src->info();
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (dst == src || d.type != VK_IMAGE_TYPE_2D || d.type != s.type || d.format != s.format || d.flags != s.flags || d.sampleCount != VK_SAMPLE_COUNT_1_BIT
     || s.sampleCount != d.sampleCount || d.extent != s.extent || d.numLayers != 1 || s.numLayers != 1 || d.mipLevels != 1
     || s.mipLevels != 1 || d.usage != s.usage || (d.usage & usage) != usage || d.stages != s.stages || d.access != s.access
     || d.tiling != VK_IMAGE_TILING_OPTIMAL || s.tiling != d.tiling || d.layout != s.layout || d.shared || s.shared
     || d.viewFormatCount != s.viewFormatCount || !std::equal(d.viewFormats, d.viewFormats + d.viewFormatCount, s.viewFormats)
     || dst->m_memFlags != src->m_memFlags || !dst->m_image.memory.memory() || !src->m_image.memory.memory())
      return false;

    if (m_swapEmpty != nullptr)
      swapFinish(nullptr);

    // Nothing may be open or pending for either: both in their usual layout, all barriers recorded.
    this->spillRenderPass(true);
    this->prepareImage(dst, dst->getAvailableSubresources());
    this->prepareImage(src, src->getAvailableSubresources());
    m_execAcquires.recordCommands(m_cmd);
    m_execBarriers.recordCommands(m_cmd);

    // The commands so far name the memory, and either image may now be the one that frees it.
    m_cmd->trackResource<DxvkAccess::Write>(dst);
    m_cmd->trackResource<DxvkAccess::Write>(src);

    { std::lock_guard<std::mutex> lock(DxvkImage::storageLock());
      std::swap(dst->m_image, src->m_image);
      std::swap(dst->m_storage, src->m_storage);
    }
    m_descriptorState.dirtyStages(VK_SHADER_STAGE_ALL_GRAPHICS | VK_SHADER_STAGE_COMPUTE_BIT);
    m_swapEmpty = src;
    m_swapFull  = dst;
    return true;
  }


  // Before something other than a pass that fits uses the images; null stands for anything.
  void DxvkContext::swapFinish(const DxvkImage* used) {
    if (used != nullptr && used != m_swapEmpty.ptr() && used != m_swapFull.ptr())
      return;
    const Rc<DxvkImage> dst = std::move(m_swapEmpty), src = std::move(m_swapFull);
    m_swapEmpty = nullptr;
    m_swapFull  = nullptr;
    const VkImageSubresourceLayers layers = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    this->copyImageHw(dst, layers, VkOffset3D { 0, 0, 0 }, src, layers, VkOffset3D { 0, 0, 0 }, dst->info().extent);
    m_execBarriers.recordCommands(m_cmd);
  }


  // Whether the pass that starts can draw the content back: the image is its only colour target and is loaded.
  bool DxvkContext::swapFits(const DxvkFramebufferInfo& framebuffer, const DxvkRenderPassOps& ops) const {
    const auto& color = framebuffer.getColorTarget(0);
    if (color.view == nullptr || color.view->image() != m_swapEmpty || color.view->info().format != m_swapEmpty->info().format
     || ops.colorOps[0].loadOp != VK_ATTACHMENT_LOAD_OP_LOAD)
      return false;
    for (uint32_t i = 1; i < MaxNumRenderTargets; i++)
      if (framebuffer.getColorTarget(i).view != nullptr)
        return false;
    const auto size = framebuffer.size();
    return size.width == m_swapEmpty->info().extent.width && size.height == m_swapEmpty->info().extent.height && size.layers == 1;
  }


  // First in the pass. startRenderPass has marked all state for the game's next draw as dirty.
  void DxvkContext::swapPreload(const DxvkFramebufferInfo& framebuffer) {
    const Rc<DxvkImage> dst = std::move(m_swapEmpty), src = std::move(m_swapFull);
    m_swapEmpty = nullptr;
    m_swapFull  = nullptr;

    const VkImageSubresourceLayers layers = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    const VkFormat format = dst->info().format;
    const auto& depth = framebuffer.getDepthTarget().view;
    Rc<DxvkMetaCopyViews> views = new DxvkMetaCopyViews(m_device->vkd(), dst, layers, format, src, layers, format);
    DxvkMetaCopyPipeline pipeline = m_common->metaCopy().getPipeline(views->getSrcViewType(), format,
      VK_SAMPLE_COUNT_1_BIT, true, depth != nullptr ? depth->info().format : VK_FORMAT_UNDEFINED);

    VkDescriptorSet set = m_descriptorPool->alloc(pipeline.dsetLayout);
    VkDescriptorImageInfo image = { VK_NULL_HANDLE, views->getSrcView(), src->info().layout };
    VkDescriptorImageInfo none = { VK_NULL_HANDLE, VK_NULL_HANDLE, src->info().layout };
    std::array<VkWriteDescriptorSet, 2> writes;
    for (uint32_t i = 0; i < writes.size(); i++) {
      writes[i] = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
      writes[i].dstSet = set;
      writes[i].dstBinding = i;
      writes[i].descriptorCount = 1;
      writes[i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
      writes[i].pImageInfo = i ? &none : &image;
    }
    m_cmd->updateDescriptorSets(writes.size(), writes.data());

    const VkExtent3D extent = dst->info().extent;
    VkViewport viewport = { 0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f };
    VkRect2D scissor = { { 0, 0 }, { extent.width, extent.height } };
    VkOffset2D offset = { 0, 0 };
    m_cmd->cmdBindPipeline(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.pipeHandle);
    m_cmd->cmdBindDescriptorSet(VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline.pipeLayout, set, 0, nullptr);
    m_cmd->cmdSetViewport(1, &viewport);
    m_cmd->cmdSetScissor(1, &scissor);
    m_cmd->cmdPushConstants(pipeline.pipeLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(offset), &offset);
    m_cmd->cmdDraw(3, 1, 0, 0);

    m_cmd->trackResource<DxvkAccess::Read>(src);
    m_cmd->trackResource<DxvkAccess::None>(views);
  }
