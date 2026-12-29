#include "chip.h"

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <vector>

namespace gd {

const Chip& chip() {
    static const Chip known = [] {
        Chip c;
        Vk vk;
        if (!vk.loadGlobal()) return c;
        VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.apiVersion = VK_API_VERSION_1_3;
        const char* extensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        VkInstanceCreateInfo info = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = 2;
        info.ppEnabledExtensionNames = extensions;
        VkInstance instance = VK_NULL_HANDLE;
        if (vk.CreateInstance(&info, nullptr, &instance) != VK_SUCCESS) return c;
        if (vk.loadInstance(instance)) {
            uint32_t count = 0;
            vk.EnumeratePhysicalDevices(instance, &count, nullptr);
            std::vector<VkPhysicalDevice> devices(count);
            vk.EnumeratePhysicalDevices(instance, &count, devices.data());
            for (auto d : devices) {
                VkPhysicalDeviceVulkan11Properties p11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES};
                VkPhysicalDeviceProperties2 p = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &p11};
                vk.GetPhysicalDeviceProperties2(d, &p);
                bool real = p.properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
                if (!real && c.vendor) continue;
                c.vendor = p.properties.vendorID;
                c.device = p.properties.deviceID;
                swprintf(c.name, std::size(c.name), L"%hs", p.properties.deviceName);
                if (p11.deviceLUIDValid) memcpy(&c.luid, p11.deviceLUID, sizeof c.luid);
                VkPhysicalDeviceMemoryProperties2 m = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2};
                vk.GetPhysicalDeviceMemoryProperties2(d, &m);
                c.memory = 0;
                for (uint32_t i = 0; i < m.memoryProperties.memoryHeapCount; i++)
                    if (m.memoryProperties.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)
                        c.memory = std::max<uint64_t>(c.memory, m.memoryProperties.memoryHeaps[i].size);
                if (real) break;
            }
            vk.DestroyInstance(instance, nullptr);
        }
        return c;
    }();
    return known;
}

// A phone has one memory for everything; half of it for pictures leaves room for the game itself. Where
// there is little, a game is told of a quarter, as it sizes what it keeps by this.
uint64_t videoMemory() {
    uint64_t half = chip().memory / (chip().memory < 5ull << 30 ? 4 : 2);
    return sizeof(void*) == 4 ? std::min<uint64_t>(half, 2ull << 30) : half;
}

}  // namespace gd
