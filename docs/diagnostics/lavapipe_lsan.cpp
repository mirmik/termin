// Standalone SDL2/Vulkan probe for Mesa Lavapipe on X11. No Termin or shader compiler calls.
// Build instructions and interpretation are in lavapipe-lsan.md. The test assumes a single
// software device, graphics/present queue family 0 and a BGRA8 sRGB X11 swapchain.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <SDL_vulkan.h>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

#define VK(call)                                                                                                       \
    do {                                                                                                               \
        VkResult r = (call);                                                                                           \
        if (r != VK_SUCCESS) {                                                                                         \
            std::fprintf(stderr, "%s -> %d\n", #call, int(r));                                                         \
            std::exit(2);                                                                                              \
        }                                                                                                              \
    } while (0)
#define CHECK(call)                                                                                                    \
    do {                                                                                                               \
        if (!(call)) {                                                                                                 \
            std::fprintf(stderr, "%s failed (SDL error: %s)\n", #call, SDL_GetError());                                \
            std::exit(2);                                                                                              \
        }                                                                                                              \
    } while (0)

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "clear";
    if (mode != "empty" && mode != "present" && mode != "clear" && mode != "blit") {
        std::fprintf(stderr, "usage: %s [empty|present|clear|blit]\n", argv[0]);
        return 2;
    }
    CHECK(std::setlocale(LC_CTYPE, "C.UTF-8"));
    CHECK(SDL_Init(SDL_INIT_VIDEO) == 0);
    auto* w = SDL_CreateWindow("Vulkan test", 0, 0, 320, 240, SDL_WINDOW_VULKAN | SDL_WINDOW_SHOWN);
    CHECK(w);
    unsigned n = 0;
    CHECK(SDL_Vulkan_GetInstanceExtensions(w, &n, nullptr));
    std::vector<const char*> ext(n);
    CHECK(SDL_Vulkan_GetInstanceExtensions(w, &n, ext.data()));
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = n;
    ici.ppEnabledExtensionNames = ext.data();
    VkInstance instance;
    VK(vkCreateInstance(&ici, nullptr, &instance));
    VkSurfaceKHR surface;
    CHECK(SDL_Vulkan_CreateSurface(w, instance, &surface));
    VkPhysicalDevice gpu;
    n = 1;
    VK(vkEnumeratePhysicalDevices(instance, &n, &gpu));
    CHECK(n == 1);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(gpu, &props);
    fprintf(stderr,
            "%s driver %d.%d.%d mode %s\n",
            props.deviceName,
            VK_VERSION_MAJOR(props.driverVersion),
            VK_VERSION_MINOR(props.driverVersion),
            VK_VERSION_PATCH(props.driverVersion),
            mode.c_str());
    VkBool32 supported;
    VK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, 0, surface, &supported));
    CHECK(supported);
    float priority = 1.f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    const char* swext = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = &swext;
    VkDevice d;
    VK(vkCreateDevice(gpu, &dci, nullptr, &d));
    VkQueue q;
    vkGetDeviceQueue(d, 0, 0, &q);
    VkSurfaceCapabilitiesKHR caps;
    VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps));
    CHECK(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface;
    sci.minImageCount = caps.minImageCount;
    sci.imageFormat = VK_FORMAT_B8G8R8A8_SRGB;
    sci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    sci.imageExtent = caps.currentExtent;
    CHECK(sci.imageExtent.width != UINT32_MAX);
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    sci.clipped = VK_TRUE;
    VkSwapchainKHR sc;
    VK(vkCreateSwapchainKHR(d, &sci, nullptr, &sc));
    VK(vkGetSwapchainImagesKHR(d, sc, &n, nullptr));
    std::vector<VkImage> images(n);
    VK(vkGetSwapchainImagesKHR(d, sc, &n, images.data()));

    VkImage src;
    VkDeviceMemory memory;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {sci.imageExtent.width, sci.imageExtent.height, 1};
    ci.mipLevels = ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VK(vkCreateImage(d, &ci, nullptr, &src));
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(d, src, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    CHECK(req.memoryTypeBits != 0);
    alloc.memoryTypeIndex = __builtin_ctz(req.memoryTypeBits);
    VK(vkAllocateMemory(d, &alloc, nullptr, &memory));
    VK(vkBindImageMemory(d, src, memory, 0));

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool pool;
    VK(vkCreateCommandPool(d, &pci, nullptr, &pool));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ai.commandPool = pool;
    ai.commandBufferCount = 1;
    VkCommandBuffer cmd;
    VK(vkAllocateCommandBuffers(d, &ai, &cmd));
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence acquired;
    VK(vkCreateFence(d, &fci, nullptr, &acquired));
    uint32_t idx = 0;
    if (mode != "empty") {
        VK(vkAcquireNextImageKHR(d, sc, UINT64_MAX, VK_NULL_HANDLE, acquired, &idx));
        VK(vkWaitForFences(d, 1, &acquired, VK_TRUE, UINT64_MAX));
    }

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    VK(vkBeginCommandBuffer(cmd, &begin));
    if (mode != "empty") {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = images[idx];
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (mode != "present") {
            b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,
                                 VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0,
                                 0,
                                 nullptr,
                                 0,
                                 nullptr,
                                 1,
                                 &b);
            VkClearColorValue c{{0.1f, 0.3f, 1.f, 1.f}};
            if (mode == "blit") {
                VkImageMemoryBarrier srcb = b;
                srcb.image = src;
                vkCmdPipelineBarrier(cmd,
                                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     0,
                                     0,
                                     nullptr,
                                     0,
                                     nullptr,
                                     1,
                                     &srcb);
                vkCmdClearColorImage(cmd, src, srcb.newLayout, &c, 1, &srcb.subresourceRange);
                srcb.oldLayout = srcb.newLayout;
                srcb.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
                srcb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                srcb.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
                vkCmdPipelineBarrier(cmd,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     0,
                                     0,
                                     nullptr,
                                     0,
                                     nullptr,
                                     1,
                                     &srcb);
                VkImageBlit blit{};
                blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                blit.srcOffsets[1] = blit.dstOffsets[1] = {int32_t(ci.extent.width), int32_t(ci.extent.height), 1};
                vkCmdBlitImage(cmd, src, srcb.newLayout, b.image, b.newLayout, 1, &blit, VK_FILTER_LINEAR);
            } else {
                vkCmdClearColorImage(cmd, b.image, b.newLayout, &c, 1, &b.subresourceRange);
            }
            b.oldLayout = b.newLayout;
            b.srcAccessMask = b.dstAccessMask;
            b.dstAccessMask = 0;
        }
        b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(cmd,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                             VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                             0,
                             0,
                             nullptr,
                             0,
                             nullptr,
                             1,
                             &b);
    }
    VK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    VK(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
    VK(vkQueueWaitIdle(q));
    if (mode != "empty") {
        VkPresentInfoKHR p{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        p.swapchainCount = 1;
        p.pSwapchains = &sc;
        p.pImageIndices = &idx;
        VK(vkQueuePresentKHR(q, &p));
    }
    VK(vkDeviceWaitIdle(d));
    vkDestroyFence(d, acquired, nullptr);
    vkDestroyCommandPool(d, pool, nullptr);
    vkDestroyImage(d, src, nullptr);
    vkFreeMemory(d, memory, nullptr);
    vkDestroySwapchainKHR(d, sc, nullptr);
    vkDestroyDevice(d, nullptr);
    vkDestroySurfaceKHR(instance, surface, nullptr);
    vkDestroyInstance(instance, nullptr);
    SDL_DestroyWindow(w);
    SDL_Quit();
    fprintf(stderr, "teardown complete\n");
}
