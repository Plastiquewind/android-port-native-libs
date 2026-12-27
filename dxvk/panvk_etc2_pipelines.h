#pragma once
/* The compute pipelines that turn DXT blocks into ETC2 blocks (etc2_convert.comp), used on PanVK only. A thread builds
 * them, which takes some tenths of a second; until ready() the CPU converts. */
#include <atomic>
#include <thread>
#include "dxvk_device.h"

namespace dxvk {

  class DxvkEtc2Pipelines {
  public:
    struct Code { const uint32_t* words; size_t bytes; };

    DxvkEtc2Pipelines(const Rc<DxvkDevice>& device, Code dxt5, Code dxt1) : m_device(device) {
      const auto vk = m_device->vkd();
      const VkDescriptorSetLayoutBinding binding = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
      VkDescriptorSetLayoutCreateInfo setInfo = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
      setInfo.bindingCount = 1;
      setInfo.pBindings = &binding;
      if (vk->vkCreateDescriptorSetLayout(vk->device(), &setInfo, nullptr, &setLayout))
        return;
      VkPipelineLayoutCreateInfo layoutInfo = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
      layoutInfo.setLayoutCount = 1;
      layoutInfo.pSetLayouts = &setLayout;
      if (vk->vkCreatePipelineLayout(vk->device(), &layoutInfo, nullptr, &layout))
        return;
      m_thread = std::thread([this, dxt5, dxt1] {
        const bool built = build(dxt5, pipelines[0]) && build(dxt1, pipelines[1]);
        if (!built)
          Logger::warn("PanVK: no pipelines for the texture conversion, the CPU does all of it");
        m_ready.store(built, std::memory_order_release);
      });
    }

    ~DxvkEtc2Pipelines() {
      if (m_thread.joinable())
        m_thread.join();
      const auto vk = m_device->vkd();
      for (VkPipeline pipeline : pipelines)
        vk->vkDestroyPipeline(vk->device(), pipeline, nullptr);
      vk->vkDestroyPipelineLayout(vk->device(), layout, nullptr);
      vk->vkDestroyDescriptorSetLayout(vk->device(), setLayout, nullptr);
    }

    DxvkEtc2Pipelines(const DxvkEtc2Pipelines&) = delete;
    DxvkEtc2Pipelines& operator = (const DxvkEtc2Pipelines&) = delete;

    bool ready() const { return m_ready.load(std::memory_order_acquire); }

    VkDescriptorSetLayout setLayout    = VK_NULL_HANDLE;
    VkPipelineLayout      layout       = VK_NULL_HANDLE;
    VkPipeline            pipelines[2] = { };   // DXT4/5, DXT1

  private:
    Rc<DxvkDevice>    m_device;
    std::thread       m_thread;
    std::atomic<bool> m_ready = { false };

    bool build(Code code, VkPipeline& pipeline) {
      const auto vk = m_device->vkd();
      VkShaderModuleCreateInfo moduleInfo = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
      moduleInfo.codeSize = code.bytes;
      moduleInfo.pCode = code.words;
      VkShaderModule module = VK_NULL_HANDLE;
      if (vk->vkCreateShaderModule(vk->device(), &moduleInfo, nullptr, &module))
        return false;
      VkComputePipelineCreateInfo info = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
      info.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, module, "main", nullptr };
      info.layout = layout;
      const VkResult result = vk->vkCreateComputePipelines(vk->device(), m_device->usePipelineCache(), 1, &info, nullptr, &pipeline);
      vk->vkDestroyShaderModule(vk->device(), module, nullptr);
      return result == VK_SUCCESS;
    }
  };

}
