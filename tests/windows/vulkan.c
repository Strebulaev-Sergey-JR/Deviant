/*
 * Vulkan filling the screen with one colour, counting the frames that get through. This is the path
 * every 3D game takes: DXVK and VKD3D turn Direct3D into these calls.
 */
#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include "common.h"
#include <dxgi.h>
#include <vulkan/vulkan.h>

static PFN_vkGetInstanceProcAddr find;
static VkInstance instance;

#define GLOBAL(name) PFN_##name name = (PFN_##name)find(NULL, #name)
#define LOAD(name) PFN_##name name = (PFN_##name)find(instance, #name)
#define CHECK(call) do { VkResult r = (call); if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) \
    { note("vulkan failed %d at line %d", r, __LINE__); Sleep(5000); return 1; } } while (0)

int main(void)
{
    int width = GetSystemMetrics(SM_CXSCREEN), height = GetSystemMetrics(SM_CYSCREEN);
    HWND window = CreateWindowA("static", "vulkan", WS_POPUP | WS_VISIBLE, 0, 0, width, height, 0, 0, 0, 0);
    HMODULE library = LoadLibraryA("vulkan-1.dll");
    MSG message;

    /* What a Direct3D game asks first. The device test reads in Wine's log who answered. */
    HRESULT (WINAPI *factory_for)(REFIID, void **) =
        (void *)GetProcAddress(LoadLibraryA("dxgi.dll"), "CreateDXGIFactory1");
    IDXGIFactory1 *factory = NULL;
    if (factory_for) factory_for(&IID_IDXGIFactory1, (void **)&factory);

    if (!library) { note("vulkan missing"); return 1; }
    find = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(library, "vkGetInstanceProcAddr");

    const char *instance_extensions[] = { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME };
    VkInstanceCreateInfo instance_info = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .enabledExtensionCount = 2, .ppEnabledExtensionNames = instance_extensions };
    GLOBAL(vkCreateInstance);
    CHECK(vkCreateInstance(&instance_info, NULL, &instance));

    LOAD(vkEnumeratePhysicalDevices);
    LOAD(vkGetPhysicalDeviceProperties);
    LOAD(vkCreateWin32SurfaceKHR);
    LOAD(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    LOAD(vkGetPhysicalDeviceSurfaceFormatsKHR);
    LOAD(vkGetPhysicalDeviceSurfaceSupportKHR);
    LOAD(vkCreateDevice);
    LOAD(vkGetDeviceQueue);
    LOAD(vkCreateSwapchainKHR);
    LOAD(vkGetSwapchainImagesKHR);
    LOAD(vkCreateCommandPool);
    LOAD(vkAllocateCommandBuffers);
    LOAD(vkBeginCommandBuffer);
    LOAD(vkCmdPipelineBarrier);
    LOAD(vkCmdClearColorImage);
    LOAD(vkEndCommandBuffer);
    LOAD(vkCreateFence);
    LOAD(vkWaitForFences);
    LOAD(vkResetFences);
    LOAD(vkAcquireNextImageKHR);
    LOAD(vkQueueSubmit);
    LOAD(vkQueuePresentKHR);
    LOAD(vkQueueWaitIdle);

    uint32_t count = 1;
    VkPhysicalDevice physical;
    VkResult listed = vkEnumeratePhysicalDevices(instance, &count, &physical);
    if ((listed != VK_SUCCESS && listed != VK_INCOMPLETE) || !count) { note("vulkan no device"); return 1; }
    VkPhysicalDeviceProperties properties;
    vkGetPhysicalDeviceProperties(physical, &properties);
    note("vulkan device %s", properties.deviceName);

    VkWin32SurfaceCreateInfoKHR surface_info = { .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR,
        .hinstance = GetModuleHandleA(NULL), .hwnd = window };
    VkSurfaceKHR surface;
    CHECK(vkCreateWin32SurfaceKHR(instance, &surface_info, NULL, &surface));
    VkBool32 supported = VK_FALSE;
    CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(physical, 0, surface, &supported));
    if (!supported) { note("vulkan cannot present"); return 1; }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueCount = 1, .pQueuePriorities = &priority };
    const char *device_extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo device_info = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .queueCreateInfoCount = 1, .pQueueCreateInfos = &queue_info,
        .enabledExtensionCount = 1, .ppEnabledExtensionNames = &device_extension };
    VkDevice device;
    CHECK(vkCreateDevice(physical, &device_info, NULL, &device));
    VkQueue queue;
    vkGetDeviceQueue(device, 0, 0, &queue);

    VkSurfaceCapabilitiesKHR limits;
    CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &limits));
    uint32_t format_count = 1;
    VkSurfaceFormatKHR format;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &format_count, &format);
    VkSwapchainCreateInfoKHR chain_info = { .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface = surface, .minImageCount = limits.minImageCount + 1,
        .imageFormat = format.format, .imageColorSpace = format.colorSpace,
        .imageExtent = { width, height }, .imageArrayLayers = 1,
        .imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT, .preTransform = limits.currentTransform,
        .compositeAlpha = limits.supportedCompositeAlpha & (~limits.supportedCompositeAlpha + 1),
        .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE };
    VkSwapchainKHR chain;
    CHECK(vkCreateSwapchainKHR(device, &chain_info, NULL, &chain));
    VkImage images[16];
    uint32_t image_count = 16;
    CHECK(vkGetSwapchainImagesKHR(device, chain, &image_count, images));

    VkCommandPoolCreateInfo pool_info = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandPool pool;
    CHECK(vkCreateCommandPool(device, &pool_info, NULL, &pool));
    VkCommandBuffer commands[16];
    VkCommandBufferAllocateInfo allocate = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = pool, .commandBufferCount = image_count };
    CHECK(vkAllocateCommandBuffers(device, &allocate, commands));

    /* Recorded once: each only ever clears its own image to orange. */
    for (uint32_t i = 0; i < image_count; i++)
    {
        VkCommandBufferBeginInfo begin = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        VkImageSubresourceRange whole = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkClearColorValue orange = { .float32 = { 1.0f, 0.6f, 0.0f, 1.0f } };
        VkImageMemoryBarrier barrier = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = images[i], .subresourceRange = whole };
        CHECK(vkBeginCommandBuffer(commands[i], &begin));
        vkCmdPipelineBarrier(commands[i], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, NULL, 0, NULL, 1, &barrier);
        vkCmdClearColorImage(commands[i], images[i], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &orange, 1, &whole);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(commands[i], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0, 0, NULL, 0, NULL, 1, &barrier);
        CHECK(vkEndCommandBuffer(commands[i]));
    }

    VkFenceCreateInfo fence_info = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence;
    CHECK(vkCreateFence(device, &fence_info, NULL, &fence));

    DWORD start = GetTickCount(), frames = 0;
    for (;;)
    {
        while (PeekMessageA(&message, 0, 0, 0, PM_REMOVE)) DispatchMessageA(&message);
        uint32_t index;
        CHECK(vkAcquireNextImageKHR(device, chain, UINT64_MAX, VK_NULL_HANDLE, fence, &index));
        CHECK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
        CHECK(vkResetFences(device, 1, &fence));
        VkSubmitInfo submit = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .commandBufferCount = 1, .pCommandBuffers = &commands[index] };
        CHECK(vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE));
        CHECK(vkQueueWaitIdle(queue));
        VkPresentInfoKHR present = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
            .swapchainCount = 1, .pSwapchains = &chain, .pImageIndices = &index };
        CHECK(vkQueuePresentKHR(queue, &present));
        if (++frames % 100 == 0) note("vulkan frames %lu in %lu ms", frames, GetTickCount() - start);
    }
}
