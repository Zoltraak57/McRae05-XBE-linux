#include "gpu/vulkan_api.h"

#include <dlfcn.h>

#include <string>

namespace gpu {

#define VK_DEFINE_FUNCTION(name) PFN_##name name = nullptr;
PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
VK_GLOBAL_FUNCTIONS(VK_DEFINE_FUNCTION)
VK_INSTANCE_FUNCTIONS(VK_DEFINE_FUNCTION)
VK_DEVICE_FUNCTIONS(VK_DEFINE_FUNCTION)
#undef VK_DEFINE_FUNCTION

namespace {

void* Library() {
    static void* lib = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
    return lib;
}

// Vulkan 1.2 drivers expose the 1.3 promoted commands as KHR, the extended dynamic state one as EXT
PFN_vkVoidFunction DeviceFunction(VkDevice device, const char* name) {
    if (PFN_vkVoidFunction f = vkGetDeviceProcAddr(device, name)) return f;
    std::string suffixed = std::string(name) + "KHR";
    if (PFN_vkVoidFunction f = vkGetDeviceProcAddr(device, suffixed.c_str())) return f;
    suffixed = std::string(name) + "EXT";
    return vkGetDeviceProcAddr(device, suffixed.c_str());
}

}  // namespace

bool LoadVulkan() {
    void* lib = Library();
    if (!lib) return false;
    vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
    if (!vkGetInstanceProcAddr) return false;
#define VK_LOAD_GLOBAL(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(nullptr, #name));
    VK_GLOBAL_FUNCTIONS(VK_LOAD_GLOBAL)
#undef VK_LOAD_GLOBAL
    return vkCreateInstance && vkEnumerateInstanceExtensionProperties && vkEnumerateInstanceVersion;
}

void LoadInstanceFunctions(VkInstance instance) {
#define VK_LOAD_INSTANCE(name) name = reinterpret_cast<PFN_##name>(vkGetInstanceProcAddr(instance, #name));
    VK_INSTANCE_FUNCTIONS(VK_LOAD_INSTANCE)
#undef VK_LOAD_INSTANCE
}

const char* LoadDeviceFunctions(VkDevice device) {
    const char* missing = nullptr;
#define VK_LOAD_DEVICE(name)                                                   \
    name = reinterpret_cast<PFN_##name>(DeviceFunction(device, #name));        \
    if (!name && !missing) missing = #name;
    VK_DEVICE_FUNCTIONS(VK_LOAD_DEVICE)
#undef VK_LOAD_DEVICE
    return missing;
}

}  // namespace gpu
