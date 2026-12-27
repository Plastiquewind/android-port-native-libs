  /* Texture uploads that follow each other share their barriers, used on PanVK only (panvk_tuning.h). There every
   * barrier ends a job of the GPU: 400 small copies took 13 ms with a barrier each and 0.7 ms with one for all.
   *
   * Recording the copies of new textures ahead of all drawing, so that they do not end a render pass, was tried and
   * changed nothing that could be measured in a game. */
  void DxvkContext::uploadImages(const DxvkUpload* uploads, size_t count) {
    // Textures the GPU converts first, in place. Nothing else reads their part of the buffer, so all of that goes to the
    // command buffer that runs before the one with the drawing.
    bool converts = false;
    for (size_t i = 0; i < count; i++) {
      if (uploads[i].convert) {
        convertUpload(uploads[i]);
        converts = true;
      }
    }
    if (converts)
      m_initBarriers.recordCommands(m_cmd);

    copyUploads(uploads, count);
  }


  void DxvkContext::convertUpload(const DxvkUpload& upload) {
    const auto vk = m_device->vkd();
    const DxvkBufferSliceHandle data = upload.buffer->getSliceHandle(upload.bufferOffset, upload.bufferLength);

    VkDescriptorSet set = m_descriptorPool->alloc(upload.convert->setLayout);
    const VkDescriptorBufferInfo buffer = { data.handle, data.offset, data.length };   // the shader takes the count from it
    VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    write.dstSet          = set;
    write.descriptorCount = 1;
    write.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo     = &buffer;
    m_cmd->updateDescriptorSets(1, &write);

    // DXVK's own functions for these write to the buffer with the drawing.
    const VkCommandBuffer cmd = m_cmd->useInitBuffer();
    vk->vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, upload.convert->pipelines[upload.dxt1]);
    vk->vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, upload.convert->layout, 0, 1, &set, 0, nullptr);
    vk->vkCmdDispatch(cmd, 1, 1, upload.groups);   // why z: see etc2_convert.comp

    m_initBarriers.accessBuffer(data,
      VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
      VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    m_cmd->trackResource<DxvkAccess::Write>(upload.buffer);
  }


  void DxvkContext::copyUploads(const DxvkUpload* uploads, size_t count) {
    std::vector<const DxvkUpload*> group;   // the copies whose barriers are being collected
    group.reserve(count);

    this->spillRenderPass(true);

    auto range = [] (const DxvkUpload& upload) {
      VkImageSubresourceRange result = vk::makeSubresourceRange(upload.layers);
      result.aspectMask = upload.image->formatInfo()->aspectMask;
      return result;
    };

    auto copyGroup = [&] {
      if (group.empty())
        return;
      m_execAcquires.recordCommands(m_cmd);

      for (const DxvkUpload* upload : group) {
        const VkImageLayout layout = upload->image->pickLayout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        const DxvkBufferSliceHandle source = upload->buffer->getSliceHandle(upload->bufferOffset, upload->bufferLength);
        this->copyImageBufferData<true>(DxvkCmdBuffer::ExecBuffer, upload->image, upload->layers,
          upload->offset, upload->extent, layout, source, 1, 1);

        m_execBarriers.accessImage(upload->image, range(*upload), layout,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
          upload->image->info().layout, upload->image->info().stages, upload->image->info().access);
        m_execBarriers.accessBuffer(source,
          VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT,
          upload->buffer->info().stages, upload->buffer->info().access);
        m_cmd->trackResource<DxvkAccess::Write>(upload->image);
        m_cmd->trackResource<DxvkAccess::Read>(upload->buffer);
      }
      group.clear();
    };

    for (size_t i = 0; i < count; i++) {
      const DxvkUpload& upload = uploads[i];
      this->prepareImage(upload.image, vk::makeSubresourceRange(upload.layers));

      // The same part of an image twice: the later copy has to wait for the first.
      bool again = false;
      for (const DxvkUpload* other : group)
        again |= other->image == upload.image && other->layers.mipLevel == upload.layers.mipLevel
              && other->layers.baseArrayLayer == upload.layers.baseArrayLayer;

      if (again || m_execBarriers.isImageDirty(upload.image, range(upload), DxvkAccess::Write)
       || m_execBarriers.isBufferDirty(upload.buffer->getSliceHandle(upload.bufferOffset, upload.bufferLength), DxvkAccess::Read)) {
        copyGroup();
        m_execBarriers.recordCommands(m_cmd);
      }

      const VkImageLayout layout = upload.image->pickLayout(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      const VkImageLayout old = upload.image->isFullSubresource(upload.layers, upload.extent)
        ? VK_IMAGE_LAYOUT_UNDEFINED : upload.image->info().layout;

      if (layout != old)
        m_execAcquires.accessImage(upload.image, range(upload), old, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
          layout, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      group.push_back(&upload);
    }

    copyGroup();
  }
