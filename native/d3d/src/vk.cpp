#include "vk.h"

#include "log.h"

namespace gd {

bool Vk::loadGlobal() {
#ifdef GD_APART
    // The loader brings in more of Windows than there may be on this side of a 32-bit program.
    HMODULE loader = LoadLibraryA("winevulkan.dll");
    const char* const first = "vk_icdGetInstanceProcAddr";
#else
    HMODULE loader = LoadLibraryA("vulkan-1.dll");
    const char* const first = "vkGetInstanceProcAddr";
#endif
    if (!loader) return false;
    GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(loader, first)));
    if (!GetInstanceProcAddr) return false;
#define X(name)                                                                               \
    name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(nullptr, "vk" #name));          \
    if (!name) return false;
    GD_GLOBAL_FUNCTIONS(X)
#undef X
    return true;
}

bool Vk::loadInstance(VkInstance instance) {
    bool all = true;
#define X(name)                                                                               \
    name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(instance, "vk" #name));         \
    if (!name) {                                                                              \
        log("Vulkan has no vk" #name);                                                        \
        all = false;                                                                          \
    }
    GD_INSTANCE_FUNCTIONS(X)
#undef X
    return all;
}

bool Vk::loadDevice(VkDevice device) {
    bool all = true;
#define X(name)                                                                               \
    name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device, "vk" #name));             \
    if (!name) {                                                                              \
        log("Vulkan has no vk" #name);                                                        \
        all = false;                                                                          \
    }
    GD_DEVICE_FUNCTIONS(X)
#undef X
#define X(name) name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(device, "vk" #name));
    GD_OPTIONAL_FUNCTIONS(X)
#undef X
    return all;
}

}  // namespace gd
