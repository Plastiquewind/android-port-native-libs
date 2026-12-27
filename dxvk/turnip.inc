/* The caller retains this process-lifetime custom loader before creating DXVK. `custom` is the
 * player's own driver chosen in the launcher (PORT_TURNIP_DRIVER, a full path), else the port's
 * libport_turnip.so beside the native libraries; adrenotools' hooks stay the port's either way.
 * void_open_panvk does the same for Mesa's PanVK on Arm Mali GPUs, whose library is
 * libport_panvk.so in ports that ship one. */
#pragma once
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

/* Mesa's own drivers, not the system's: they share Qualcomm's and Arm's vendor ids. Builds of Turnip rename the
 * device, never the driver id. */
inline bool void_is_turnip(uint32_t vendor,VkDriverId id,const char *device) {
  return vendor==0x5143&&(id==VK_DRIVER_ID_MESA_TURNIP||strstr(device,"Turnip"));
}
inline bool void_is_panvk(uint32_t vendor,VkDriverId id) { return vendor==0x13B5&&id==VK_DRIVER_ID_MESA_PANVK; }

inline PFN_vkGetInstanceProcAddr void_open_mesa(bool panvk,const char *directory,const char *custom,char *error,size_t error_size) {
  const char *name=panvk?"PanVK":"Turnip";
  /* Some PanVK builds write diagnostic files into the player's Download folder at every start; set values win. */
  if(panvk){setenv("PANVK_DISPLAY_DIAG","0",0);setenv("PANVK_MEMTRACK","0",0);}
  if(!directory||!*directory){snprintf(error,error_size,"%s native library directory is empty",name);return nullptr;}
  std::string path=std::string(directory)+"/",folder=path,driver=panvk?"libport_panvk.so":"libport_turnip.so";
  if(custom&&*custom=='/'){std::string own=custom;auto slash=own.find_last_of('/');folder=own.substr(0,slash+1);driver=own.substr(slash+1);}
  void *helper=dlopen((path+"libadrenotools.so").c_str(),RTLD_NOW|RTLD_LOCAL);
  using Open=void*(*)(int,int,const char*,const char*,const char*,const char*,const char*,void**);
  auto open=helper?reinterpret_cast<Open>(dlsym(helper,"adrenotools_open_libvulkan")):nullptr;
  void *loader=open?open(RTLD_NOW|RTLD_LOCAL,1,nullptr,path.c_str(),folder.c_str(),driver.c_str(),nullptr,nullptr):nullptr;
  auto get=loader?reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader,"vkGetInstanceProcAddr")):nullptr;
  if(!get){const char *detail=dlerror();snprintf(error,error_size,"%s loader failed: %s",name,detail?detail:"no custom driver returned");return nullptr;}
  auto create=reinterpret_cast<PFN_vkCreateInstance>(get(nullptr,"vkCreateInstance"));
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.pApplicationName="Port driver validation";app.apiVersion=VK_API_VERSION_1_3;
  VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ci.pApplicationInfo=&app;
  VkInstance instance{};VkResult hr=create?create(&ci,nullptr,&instance):VK_ERROR_INITIALIZATION_FAILED;
  if(hr!=VK_SUCCESS){snprintf(error,error_size,"%s Vulkan1.3 instance failed: %d",name,hr);return nullptr;}
  auto enumerate=reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(get(instance,"vkEnumeratePhysicalDevices"));
  auto properties=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(get(instance,"vkGetPhysicalDeviceProperties"));
  auto properties2=reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(get(instance,"vkGetPhysicalDeviceProperties2"));
  auto destroy=reinterpret_cast<PFN_vkDestroyInstance>(get(instance,"vkDestroyInstance"));
  bool supported=false;uint32_t count=8;VkPhysicalDevice devices[8];
  if(enumerate&&properties&&destroy&&enumerate(instance,&count,devices)==VK_SUCCESS)
    for(unsigned i=0;i<count&&i<8;++i){VkPhysicalDeviceProperties p{};properties(devices[i],&p);
      VkPhysicalDeviceDriverProperties d{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
      VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&d};
      if(properties2&&p.apiVersion>=VK_API_VERSION_1_2)properties2(devices[i],&p2);
      supported|=p.apiVersion>=VK_API_VERSION_1_3&&(panvk?void_is_panvk(p.vendorID,d.driverID):void_is_turnip(p.vendorID,d.driverID,p.deviceName));}
  if(destroy)destroy(instance,nullptr);
  if(!supported){snprintf(error,error_size,"%s did not expose a %s Vulkan1.3 device",name,panvk?"Mali":"Qualcomm");return nullptr;}
  return get;
}

inline PFN_vkGetInstanceProcAddr void_open_turnip(const char *directory,const char *custom,char *error,size_t error_size) {
  return void_open_mesa(false,directory,custom,error,error_size);
}
inline PFN_vkGetInstanceProcAddr void_open_panvk(const char *directory,const char *custom,char *error,size_t error_size) {
  return void_open_mesa(true,directory,custom,error,error_size);
}
