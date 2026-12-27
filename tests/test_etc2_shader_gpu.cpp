// Runs dxvk/etc2_convert.comp on the GPU and compares every block with etc2_convert.h. Arguments: a Vulkan driver to
// load instead of the system's ("" for the system's), then files of DXT1 and DXT5 blocks (optional).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <vector>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "../dxvk/etc2_convert.h"
#include "etc2_dxt1.inc"
#include "etc2_dxt5.inc"

#define FUNCTIONS(X) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) X(GetPhysicalDeviceMemoryProperties) X(GetPhysicalDeviceQueueFamilyProperties) \
  X(CreateDevice) X(GetDeviceQueue) X(CreateBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory) X(BindBufferMemory) X(MapMemory) X(CreateShaderModule) \
  X(CreateDescriptorSetLayout) X(CreatePipelineLayout) X(CreateComputePipelines) X(CreateDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) \
  X(CreateCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdBindPipeline) X(CmdBindDescriptorSets) \
  X(CmdDispatch) X(CmdPipelineBarrier) X(QueueSubmit) X(QueueWaitIdle)
#define DECLARE(n) static PFN_vk##n n;
FUNCTIONS(DECLARE)
#define NEED(x) do { VkResult r_ = (x); if (r_) { std::printf("%s: %d\n", #x, r_); std::exit(2); } } while (0)

static std::vector<uint8_t> load(const char* path) {
  std::vector<uint8_t> v; if (FILE* f = std::fopen(path, "rb")) { uint8_t b[4096]; for (size_t n; (n = std::fread(b, 1, sizeof b, f)); ) v.insert(v.end(), b, b + n); std::fclose(f); }
  v.resize(v.size() & ~size_t(15)); return v;
}

int main(int argc, char** argv) {
  PFN_vkGetInstanceProcAddr get = nullptr;
  if (argc > 1 && argv[1][0]) {
    void* lib = dlopen(argv[1], RTLD_NOW); if (!lib) { std::printf("%s\n", dlerror()); return 2; }
    get = PFN_vkGetInstanceProcAddr(dlsym(lib, "vk_icdGetInstanceProcAddr"));
    if (!get) {   // Android's driver interface: module "HMI", its open method, then a device with the entry point
      struct Methods { int (*open)(const void*, const char*, void**); };
      struct Module { uint32_t tag; uint16_t a, b; const char *id, *name, *author; Methods* methods; };
      struct Device { uint32_t tag, version; void* module; uint64_t reserved[12]; int (*close)(void*); void* extensions; void* create; PFN_vkGetInstanceProcAddr get; };
      auto* module = static_cast<Module*>(dlsym(lib, "HMI")); Device* device = nullptr;
      if (!module || module->methods->open(module, "vk0", reinterpret_cast<void**>(&device)) || !device) { std::printf("no Vulkan driver in %s\n", argv[1]); return 2; }
      get = device->get;
    }
  } else {
    get = PFN_vkGetInstanceProcAddr(dlsym(dlopen("libvulkan.so", RTLD_NOW), "vkGetInstanceProcAddr"));
  }
  VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO }; app.apiVersion = VK_API_VERSION_1_1;
  VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO }; ici.pApplicationInfo = &app; VkInstance instance;
  NEED(PFN_vkCreateInstance(get(nullptr, "vkCreateInstance"))(&ici, nullptr, &instance));
#define LOAD(n) n = PFN_vk##n(get(instance, "vk" #n)); if (!n) { std::printf("no vk" #n "\n"); return 2; }
  FUNCTIONS(LOAD)
  uint32_t one = 1; VkPhysicalDevice gpu; EnumeratePhysicalDevices(instance, &one, &gpu); if (!one) { std::printf("no GPU\n"); return 2; }
  VkPhysicalDeviceProperties props; GetPhysicalDeviceProperties(gpu, &props); std::printf("%s\n", props.deviceName);
  float prio = 1; VkDeviceQueueCreateInfo qci = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO }; qci.queueCount = 1; qci.pQueuePriorities = &prio;
  uint32_t families = 8; VkQueueFamilyProperties family[8]; GetPhysicalDeviceQueueFamilyProperties(gpu, &families, family);
  while (qci.queueFamilyIndex < families && !(family[qci.queueFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT)) qci.queueFamilyIndex++;
  VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO }; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci; VkDevice dev;
  NEED(CreateDevice(gpu, &dci, nullptr, &dev)); VkQueue queue; GetDeviceQueue(dev, qci.queueFamilyIndex, 0, &queue);

  const VkDeviceSize size = 4 << 20;
  VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; bci.size = size; bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT; VkBuffer buffer;
  NEED(CreateBuffer(dev, &bci, nullptr, &buffer)); VkMemoryRequirements req; GetBufferMemoryRequirements(dev, buffer, &req);
  VkPhysicalDeviceMemoryProperties mem; GetPhysicalDeviceMemoryProperties(gpu, &mem); const VkFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; mai.allocationSize = req.size;
  while (!(req.memoryTypeBits >> mai.memoryTypeIndex & 1) || (mem.memoryTypes[mai.memoryTypeIndex].propertyFlags & want) != want) mai.memoryTypeIndex++;
  VkDeviceMemory memory; NEED(AllocateMemory(dev, &mai, nullptr, &memory)); NEED(BindBufferMemory(dev, buffer, memory, 0));
  uint8_t* map; NEED(MapMemory(dev, memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&map)));

  VkShaderModuleCreateInfo sci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO }; VkShaderModule shaders[2];
  sci.codeSize = sizeof etc2_dxt5; sci.pCode = etc2_dxt5; NEED(CreateShaderModule(dev, &sci, nullptr, &shaders[0]));
  sci.codeSize = sizeof etc2_dxt1; sci.pCode = etc2_dxt1; NEED(CreateShaderModule(dev, &sci, nullptr, &shaders[1]));
  VkDescriptorSetLayoutBinding bind = { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
  VkDescriptorSetLayoutCreateInfo lci = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; lci.bindingCount = 1; lci.pBindings = &bind; VkDescriptorSetLayout setLayout;
  NEED(CreateDescriptorSetLayout(dev, &lci, nullptr, &setLayout));
  VkPipelineLayoutCreateInfo pci = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; pci.setLayoutCount = 1; pci.pSetLayouts = &setLayout;
  VkPipelineLayout layout; NEED(CreatePipelineLayout(dev, &pci, nullptr, &layout));
  VkComputePipelineCreateInfo cci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO }; cci.stage = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, VK_NULL_HANDLE, "main", nullptr }; cci.layout = layout;
  auto clock = [] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); };
  double t = clock(); VkPipeline pipelines[2];
  for (uint32_t bc1 = 0; bc1 < 2; bc1++) {
    cci.stage.module = shaders[bc1];
    NEED(CreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cci, nullptr, &pipelines[bc1]));
  }
  std::printf("pipelines %.0f ms\n", clock() - t);
  VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1 }; VkDescriptorPoolCreateInfo dpi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO }; dpi.maxSets = 1; dpi.poolSizeCount = 1; dpi.pPoolSizes = &ps;
  VkDescriptorPool dp; NEED(CreateDescriptorPool(dev, &dpi, nullptr, &dp)); VkDescriptorSetAllocateInfo dsa = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, dp, 1, &setLayout }; VkDescriptorSet set;
  NEED(AllocateDescriptorSets(dev, &dsa, &set)); VkDescriptorBufferInfo dbi = { buffer, 0, VK_WHOLE_SIZE };
  VkWriteDescriptorSet write = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &dbi, nullptr }; UpdateDescriptorSets(dev, 1, &write, 0, nullptr);
  VkCommandPoolCreateInfo cpi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, qci.queueFamilyIndex }; VkCommandPool pool; NEED(CreateCommandPool(dev, &cpi, nullptr, &pool));
  VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1 }; VkCommandBuffer cmd; NEED(AllocateCommandBuffers(dev, &cai, &cmd));

  int failed = 0;
  auto run = [&] (const char* name, std::vector<uint8_t> src, bool bc1) {
    if (src.empty()) return;
    if (src.size() > size) src.resize(size);
    const uint32_t block = bc1 ? 8 : 16, count = uint32_t(src.size() / block);
    std::vector<uint8_t> want(src.size()), got(src.size());
    Etc2::image(want.data(), src.data(), count, 1, 1, src.size(), 0, bc1);
    dbi.range = src.size(); UpdateDescriptorSets(dev, 1, &write, 0, nullptr);   // the shader takes the count from it
    std::memset(map + src.size(), 0xa5, std::min<size_t>(size - src.size(), 4096));
    double best = 1e9;
    for (int again = 0; again < 6; again++) {
      std::memcpy(map, src.data(), src.size());
      VkCommandBufferBeginInfo begin = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }; NEED(BeginCommandBuffer(cmd, &begin));
      CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines[bc1]); CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
      CmdDispatch(cmd, 1, 1, (count + 63) / 64);
      VkMemoryBarrier barrier = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT };
      CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &barrier, 0, nullptr, 0, nullptr); NEED(EndCommandBuffer(cmd));
      VkSubmitInfo submit = { VK_STRUCTURE_TYPE_SUBMIT_INFO }; submit.commandBufferCount = 1; submit.pCommandBuffers = &cmd;
      t = clock(); NEED(QueueSubmit(queue, 1, &submit, VK_NULL_HANDLE)); NEED(QueueWaitIdle(queue)); best = std::min(best, clock() - t);
    }
    std::memcpy(got.data(), map, got.size());
    uint32_t wrong = 0; for (uint32_t i = 0; i < count; i++) if (std::memcmp(&want[size_t(i) * block], &got[size_t(i) * block], block)) {
      if (!wrong++) { std::printf("block %u:", i); for (auto* v : { &src, &want, &got }) { std::printf("  "); for (uint32_t k = 0; k < block; k++) std::printf("%02x", (*v)[size_t(i) * block + k]); } std::printf("\n"); }
    }
    std::printf("%s: %u blocks, %u wrong, %.2f ms, %.1f ns a block\n", name, count, wrong, best, best * 1e6 / count);
    failed += wrong != 0;
    for (size_t i = src.size(); i < std::min<size_t>(size, src.size() + 4096); i++) if (map[i] != 0xa5) { std::printf("wrote past the end\n"); failed++; break; }
  };
  std::srand(1);
  for (bool bc1 : { true, false }) {
    std::vector<uint8_t> v(65536 * (bc1 ? 8 : 16)); for (auto& b : v) b = uint8_t(std::rand() >> 4);
    for (size_t i = 0; i < v.size(); i += 64) if (!bc1) v[i + 1] = uint8_t(v[i] + i / 64 % 13);   // alpha ends close together
    for (size_t i = 0; i < v.size(); i += 40) if (bc1) { v[i + 2] = v[i]; v[i + 3] = v[i + 1]; }  // one colour, and transparency
    run(bc1 ? "random DXT1" : "random DXT5", v, bc1);
  }
  for (uint32_t n : { 1u, 63u, 65u, 1000u }) { std::vector<uint8_t> v(n * 16); for (auto& b : v) b = uint8_t(std::rand() >> 4); run("odd size DXT5", v, false); v.resize(n * 8); run("odd size DXT1", v, true); }
  if (argc > 2) run("DXT1 file", load(argv[2]), true);
  if (argc > 3) run("DXT5 file", load(argv[3]), false);
  std::printf(failed ? "FAILED\n" : "ok\n"); return failed != 0;
}
