#include <cstring>
#include <cstdio>
#include "swapchain.h"

#include "log.h"
#include "meter.h"

#include <algorithm>

namespace gd {

// ================ On the recording thread ================

Presenter::Presenter(Gpu& gpu, HWND window) : gpu_(gpu), window_(window) {
    VkWin32SurfaceCreateInfoKHR info = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    info.hinstance = GetModuleHandleA(nullptr);
    info.hwnd = window;
    VkResult result = gpu_.vk.CreateWin32SurfaceKHR(gpu_.instance, &info, nullptr, &surface_);
    if (result != VK_SUCCESS) {
        log("nothing can be shown in the window: %d", result);
        surface_ = VK_NULL_HANDLE;
    }
    char show[4];
    showRate_ = GetEnvironmentVariableA("GAMEDECK_SHOW_RATE", show, sizeof show) && show[0] == '1';
}

Presenter::~Presenter() {
    destroy();
    if (watcher_) {
        watcherLeaves_ = true;
        SetEvent(watchNow_);
        WaitForSingleObject(watcher_, INFINITE);
        CloseHandle(watcher_);
    }
    if (watchNow_) CloseHandle(watchNow_);
}

void Presenter::destroy() {
    drop();
    for (auto& a : acquires_) gpu_.vk.DestroySemaphore(gpu_.device, a.semaphore, nullptr);
    acquires_.clear();
    if (surface_) gpu_.vk.DestroySurfaceKHR(gpu_.instance, surface_, nullptr);
    surface_ = VK_NULL_HANDLE;
}

void Presenter::drop() {
    if (!chain_) return;
    // Nobody may be waiting for one of its pictures.
    watchNoMore_ = true;
    const Guard watched(watching_);
    watchFrom_ = 0;
    watchNoMore_ = false;
    {
        Guard guard(gpu_.queueLock);
        gpu_.vk.QueueWaitIdle(gpu_.queue);
    }
    for (auto s : drawn_) gpu_.vk.DestroySemaphore(gpu_.device, s, nullptr);
    drawn_.clear();
    for (auto& i : images_)
        for (auto v : i.views)
            if (v) gpu_.vk.DestroyImageView(gpu_.device, v, nullptr);
    images_.clear();
    gpu_.vk.DestroySwapchainKHR(gpu_.device, chain_, nullptr);
    chain_ = VK_NULL_HANDLE;
}

bool Presenter::turns(VkFormat picture) const {
    uint32_t count = 0;
    gpu_.vk.GetPhysicalDeviceSurfaceFormatsKHR(gpu_.physical, surface_, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    gpu_.vk.GetPhysicalDeviceSurfaceFormatsKHR(gpu_.physical, surface_, &count, formats.data());
    auto has = [&](VkFormat f) { return std::any_of(formats.begin(), formats.end(), [&](auto& s) { return s.format == f; }); };
    return otherOrder(picture) != picture && !has(picture) && has(otherOrder(picture));
}

bool Presenter::create(const Format& picture) {
    drop();
    stale_ = false;
    auto& vk = gpu_.vk;
    VkSurfaceCapabilitiesKHR caps = {};
    VkBool32 supported = VK_FALSE;
    vk.GetPhysicalDeviceSurfaceSupportKHR(gpu_.physical, 0, surface_, &supported);
    if (!supported || vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_.physical, surface_, &caps) != VK_SUCCESS) {
        GD_LOG_SOME("the window cannot be drawn into");
        return false;
    }
    VkExtent2D size = caps.currentExtent;
    if (size.width == ~0u) {
        RECT r = {};
        GetClientRect(window_, &r);
        size = {std::clamp<uint32_t>(uint32_t(r.right), caps.minImageExtent.width, caps.maxImageExtent.width),
                std::clamp<uint32_t>(uint32_t(r.bottom), caps.minImageExtent.height, caps.maxImageExtent.height)};
    }
    if (!size.width || !size.height || !(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return false;

    uint32_t count = 0;
    vk.GetPhysicalDeviceSurfaceFormatsKHR(gpu_.physical, surface_, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vk.GetPhysicalDeviceSurfaceFormatsKHR(gpu_.physical, surface_, &count, formats.data());
    if (formats.empty()) return false;

    // A copy between the two turns light into numbers and back, so both must count alike.
    brighter_ = picture.vk == VK_FORMAT_R8G8B8A8_SRGB || picture.vk == VK_FORMAT_B8G8R8A8_SRGB || picture.vk == VK_FORMAT_R16G16B16A16_SFLOAT;
    const VkFormat plain[] = {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM}, light[] = {VK_FORMAT_B8G8R8A8_SRGB, VK_FORMAT_R8G8B8A8_SRGB};
    VkSurfaceFormatKHR chosen = formats[0];
    [&] {
        // The picture's own is best: what is drawn into it may then be drawn straight to the screen.
        const auto& usual = brighter_ ? light : plain;
        for (VkFormat want : {otherOrder(picture.vk) != picture.vk ? picture.vk : usual[0], usual[0], usual[1]})
            for (auto& f : formats)
                if (f.format == want && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                    chosen = f;
                    return;
                }
    }();

    VkSwapchainCreateInfoKHR info = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = surface_;
    info.minImageCount = std::max(caps.minImageCount, 3u);
    if (caps.maxImageCount) info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
    info.imageFormat = chosen.format;
    info.imageColorSpace = chosen.colorSpace;
    info.imageExtent = size;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    const VkFormat lights[] = {chosen.format, otherLight(chosen.format)};
    VkImageFormatListCreateInfo list = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO, nullptr, 2, lights};
    const bool both = bothLights_ && gpu_.caps.mutableScreen && lights[0] != lights[1];
    if (both) {
        info.flags = VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR;
        info.pNext = &list;
    }
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    // Also when the game does not want to wait for the screen: a frame that comes late is shown as soon, and
    // those there would be too many of nobody sees. They only make the phone hot, and the others uneven.
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.clipped = VK_TRUE;
    VkResult result = vk.CreateSwapchainKHR(gpu_.device, &info, nullptr, &chain_);
    if (result != VK_SUCCESS) {
        GD_LOG_SOME("no pictures for a window of %ux%u: %d", size.width, size.height, result);
        chain_ = VK_NULL_HANDLE;
        return false;
    }
    vk.GetSwapchainImagesKHR(gpu_.device, chain_, &count, nullptr);
    std::vector<VkImage> images(count);
    vk.GetSwapchainImagesKHR(gpu_.device, chain_, &count, images.data());
    for (VkImage i : images) {
        Renderer::Shown shown;
        shown.image = i;
        for (int k = 0; k < (both ? 2 : 1) && info.imageUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; k++) {
            VkImageViewCreateInfo view = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = i;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = shown.formats[k] = lights[k];
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vk.CreateImageView(gpu_.device, &view, nullptr, &shown.views[k]) != VK_SUCCESS) shown.views[k] = VK_NULL_HANDLE;
        }
        images_.push_back(shown);
    }
    VkSemaphoreCreateInfo semaphore = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (uint32_t i = 0; i < count; i++) {
        VkSemaphore s = VK_NULL_HANDLE;
        vk.CreateSemaphore(gpu_.device, &semaphore, nullptr, &s);
        drawn_.push_back(s);
    }
    format_ = chosen.format;
    size_ = size;
    number_ = 0;
    return true;
}

DWORD WINAPI Presenter::watch(void* self) {
    Presenter& p = *static_cast<Presenter*>(self);
    while (WaitForSingleObject(p.watchNow_, INFINITE) == WAIT_OBJECT_0 && !p.watcherLeaves_) {
        const Guard watched(p.watching_);
        LONGLONG before = 0;
        for (uint64_t from = p.watchFrom_, i = from; from && i < from + WATCHED && !p.watchNoMore_; i++) {
            if (p.gpu_.vk.WaitForPresentKHR(p.gpu_.device, p.chain_, i, 100'000'000) != VK_SUCCESS) break;
            const LONGLONG now = meter::now();
            if (before) p.rhythm_.seen(meter::micros(now - before));
            before = now;
        }
        p.period = p.rhythm_.period(p.said);
        meter::rate = (1'000'000 + p.period / 2) / p.period;
    }
    return 0;
}

namespace {

// Before something is copied into what was just written.
void wall(const Vk& vk, VkCommandBuffer c, VkPipelineStageFlags2 stage, VkAccessFlags2 access) {
    VkMemoryBarrier2 b = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    b.srcStageMask = stage;
    b.srcAccessMask = access;
    b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    d.memoryBarrierCount = 1;
    d.pMemoryBarriers = &b;
    vk.CmdPipelineBarrier2(c, &d);
}

// In microseconds, from when it was first asked.
int64_t sinceStart() {
    static const LONGLONG start = meter::now();
    return meter::micros(meter::now() - start) + 1;
}

}  // namespace

std::vector<Pace::Frame> Presenter::taken() {
    const Guard guard(takenLock_);
    return std::exchange(taken_, {});
}

void Presenter::present(Renderer& r, Image& picture, Image* resolved, UINT interval, Pace::Frame frame) {
    auto& vk = gpu_.vk;
    LONGLONG waiting = 0;
    uint32_t index = 0;
    Acquire acquire = {};
    bool shown = false;
    r.shows({picture.desc.width, picture.desc.height}, period * std::max(interval, 1u), slack, game);
    // What was drawn into it may still be small.
    r.complete(picture);
    bool brighter = picture.format.vk == VK_FORMAT_R8G8B8A8_SRGB || picture.format.vk == VK_FORMAT_B8G8R8A8_SRGB || picture.format.vk == VK_FORMAT_R16G16B16A16_SFLOAT;
    for (int attempt = 0; attempt < 2 && !shown && surface_ && !gpu_.lost; attempt++) {
        if (!chain_ || stale_ || brighter != brighter_) {
            r.flush();
            if (!create(picture.format)) break;
        }
        if (!acquire.semaphore) {
            if (acquires_.size() > images_.size()) {
                acquire = acquires_.front();
                acquires_.pop_front();
                const meter::Span span(meter::Chip);
                gpu_.wait(acquire.submission);
            } else {
                VkSemaphoreCreateInfo info = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
                vk.CreateSemaphore(gpu_.device, &info, nullptr, &acquire.semaphore);
            }
        }
        VkResult result = vk.AcquireNextImageKHR(gpu_.device, chain_, 0, acquire.semaphore, VK_NULL_HANDLE, &index);
        const auto none = [&] { return result == VK_NOT_READY || result == VK_TIMEOUT; };
        if (none()) {
            // A chip that is still at the last frame begins no sooner with this one for getting half of it now.
            const LONGLONG from = meter::now();
            const meter::Span span(meter::Screen);
            while (none() && gpu_.completed() + 1 < gpu_.recording && meter::now() - from < meter::second())
                result = vk.AcquireNextImageKHR(gpu_.device, chain_, 1'000'000, acquire.semaphore, VK_NULL_HANDLE, &index);
            waiting += meter::now() - from;
        }
        if (none()) {
            // The chip may begin with the frame while the screen is waited for. But a frame that is drawn
            // straight to the screen has to know where to, and a quick chip has the time.
            bool other = false;
            const Image& last = resolved && picture.desc.samples > 1 ? *resolved : picture;
            if (!(r.chipTime() < period * 3 / 5 && last.desc.width == size_.width && last.desc.height == size_.height && r.straight(last, images_[0], other))) r.flush(meter::Roomless);
            const LONGLONG from = meter::now();
            {
                const meter::Span span(meter::Screen);
                result = vk.AcquireNextImageKHR(gpu_.device, chain_, 2'000'000'000ull, acquire.semaphore, VK_NULL_HANDLE, &index);
            }
            waiting += meter::now() - from;
        }
        if (result == VK_ERROR_OUT_OF_DATE_KHR) stale_ = true;
        else if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) shown = true;
        else break;
    }
    if (!shown) {
        // Nobody sees it, but the work has to be done and the game kept from running ahead.
        meter::unseen = true;
        r.flush();
        if (acquire.semaphore) acquires_.push_front({acquire.semaphore, 0});
    } else {
        Image* source = &picture;
        if (picture.desc.samples > 1 && resolved) {
            r.resolve(*resolved, 0, 0, picture, 0, 0, picture.format.vk);
            r.complete(*resolved);
            source = resolved;
        }
        const auto& to = images_[index];
        const bool same = source->desc.width == size_.width && source->desc.height == size_.height;
        VkBuffer rate = VK_NULL_HANDLE;
        VkBufferImageCopy rateCopy = {};
        if (showRate_ && !drawRate(rate, rateCopy)) rate = VK_NULL_HANDLE;
        bool otherFormat = false;
        if (same && r.straight(*source, to, otherFormat)) {
            if (rate)
                r.atEnd([rate, rateCopy, image = to.image](const Vk& vk, VkCommandBuffer c) {
                    wall(vk, c, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
                    vk.CmdCopyBufferToImage(c, rate, image, VK_IMAGE_LAYOUT_GENERAL, 1, &rateCopy);
                });
            r.drawStraight(*source, to);
        } else {
            VkImageBlit blit = {};
            blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            blit.srcOffsets[1] = {int32_t(source->desc.width), int32_t(source->desc.height), 1};
            blit.dstOffsets[1] = {int32_t(size_.width), int32_t(size_.height), 1};
            r.forPresent(*source, [=, from = source->handle, image = to.image](const Vk& vk, VkCommandBuffer c) {
                VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
                b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                b.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = image;
                b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
                d.imageMemoryBarrierCount = 1;
                d.pImageMemoryBarriers = &b;
                vk.CmdPipelineBarrier2(c, &d);
                vk.CmdBlitImage(c, from, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, same ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
                if (rate) {
                    wall(vk, c, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
                    vk.CmdCopyBufferToImage(c, rate, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rateCopy);
                }
                b.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                // The same stage again, for the semaphore to wait on the change of layout too.
                b.dstAccessMask = 0;
                b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                vk.CmdPipelineBarrier2(c, &d);
            });
            if (picture.shownOnce) r.discard(picture, nullptr);
        }
        // Only the way light is counted is in the way of drawing straight into it: from the next one on it is not.
        const bool order = picture.desc.turned && !picture.turned;
        if (otherFormat && !order && gpu_.caps.mutableScreen && !bothLights_) bothLights_ = stale_ = true;
        r.submit(acquire.semaphore, drawn_[index]);
        // It was copied, perhaps only for a picture to keep. If that is so it can lie as the screen has it again.
        copied_ = order ? copied_ + 1 : 0;
        if (copied_ >= turnAfter_) {
            turnAfter_ = std::min(turnAfter_ * 2, 100'000u);
            copied_ = 0;
            r.remake(picture, true);
        }
        acquires_.push_back({acquire.semaphore, gpu_.recording - 1});
        VkPresentInfoKHR info = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &drawn_[index];
        info.swapchainCount = 1;
        info.pSwapchains = &chain_;
        info.pImageIndices = &index;
        const VkPresentIdKHR id = {VK_STRUCTURE_TYPE_PRESENT_ID_KHR, nullptr, 1, &++number_};
        if (gpu_.caps.tellsWhenSeen) {
            info.pNext = &id;
            // The first ones come while the game begins.
            if (number_ % WATCH_EVERY == 100) {
                if (!watcher_ && (watchNow_ || (watchNow_ = CreateEventA(nullptr, FALSE, FALSE, nullptr)))) watcher_ = CreateThread(nullptr, 0, watch, this, 0, nullptr);
                watchFrom_ = number_;
                if (watcher_) SetEvent(watchNow_);
            }
        }
        VkResult result;
        {
            // Some drivers wait here for the chip or for the screen.
            const meter::Span span(meter::Screen);
            Guard guard(gpu_.queueLock);
            result = vk.QueuePresentKHR(gpu_.queue, &info);
        }
        if (result == VK_ERROR_OUT_OF_DATE_KHR) stale_ = true;
        if (result == VK_SUBOPTIMAL_KHR) {
            // Some screens always say so; only another size is worth beginning anew for.
            VkSurfaceCapabilitiesKHR caps = {};
            if (vk.GetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_.physical, surface_, &caps) == VK_SUCCESS && caps.currentExtent.width != ~0u)
                stale_ = caps.currentExtent.width != size_.width || caps.currentExtent.height != size_.height;
        }
    }
    r.frameEnds();
    // Never more than two frames on the chip: what is drawn further ahead only comes later to the eye.
    const LONGLONG from = meter::now();
    {
        const meter::Span span(meter::Chip);
        gpu_.wait(previous_);
    }
    busy = r.chipTime();
    frame.taken = sinceStart();
    frame.ready = frame.taken - meter::micros(waiting + meter::now() - from);
    if (previousBegun_) meter::count(meter::Answer, uint32_t(std::min<int64_t>(frame.taken - previousBegun_, 1'000'000)));
    previousBegun_ = frame.begun;
    {
        const Guard guard(takenLock_);
        taken_.push_back(frame);
    }
    previous_ = gpu_.recording - 1;
    if (frameDone) ReleaseSemaphore(frameDone, 1, nullptr);
}

bool Presenter::drawRate(VkBuffer& from, VkBufferImageCopy& copy) {
    ULONGLONG now = GetTickCount64();
    frames_++;
    if (!since_) since_ = now;
    if (now - since_ >= 500) {
        rate_ = std::min<uint32_t>(999, uint32_t((frames_ * 1000 + 500) / (now - since_)));
        frames_ = 0;
        since_ = now;
    }
    // Three by five dots each: the digits, then F and P; S looks like 5.
    static const uint8_t glyphs[12][5] = {{7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
                                          {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 2, 2}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
                                          {7, 4, 7, 4, 4}, {7, 5, 7, 4, 4}};
    char text[8] = {};
    std::snprintf(text, sizeof text, "FPS %u", rate_);
    uint32_t dot = std::max(2u, size_.height / 200), width = (4 * uint32_t(std::strlen(text)) + 1) * dot, height = 7 * dot;
    // In from the corner, which phones round off, and above the buttons drawn over the game.
    uint32_t left = size_.height / 7, top = size_.height / 90;
    if (left + width > size_.width || top + height > size_.height) return false;
    Staging s = gpu_.stage(VkDeviceSize(width) * height * 4, 16);
    if (!s.buffer) return false;
    auto pixels = reinterpret_cast<uint32_t*>(s.mapped);
    std::fill_n(pixels, width * height, 0xFF000000u);
    for (uint32_t i = 0; text[i]; i++) {
        if (text[i] == ' ') continue;
        const uint8_t* glyph = glyphs[text[i] == 'F' ? 10 : text[i] == 'P' ? 11 : text[i] == 'S' ? 5 : text[i] - '0'];
        for (uint32_t y = 0; y < 5 * dot; y++)
            for (uint32_t x = 0; x < 3 * dot; x++)
                if (glyph[y / dot] >> (2 - x / dot) & 1) pixels[(y + dot) * width + dot + i * 4 * dot + x] = ~0u;
    }
    copy.bufferOffset = s.offset;
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageOffset = {int32_t(left), int32_t(top), 0};
    copy.imageExtent = {width, height, 1};
    from = s.buffer;
    return true;
}

// ================ What the game holds ================

SwapChain::SwapChain(Device& device, IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1& desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen)
    : device_(&device), factory_(factory), window_(window), desc_(desc) {
    if (fullscreen) fullscreen_ = *fullscreen;
    else fullscreen_.Windowed = TRUE;
}

SwapChain::~SwapChain() {
    if (filling_) fillScreen(false);
    if (!presenter_) return;
    // The window is free for another swap chain only once this one has let go of it.
    auto& context = device_->immediate();
    auto entered = context.enter();
    context.emit([presenter = presenter_](Renderer& r) {
        r.flush();
        presenter->destroy();
    });
    device_->queue().wait(context.send());
}

HRESULT SwapChain::create() {
    if (!IsWindow(window_)) return DXGI_ERROR_INVALID_CALL;
    if (!desc_.BufferCount) desc_.BufferCount = 1;
    if (!desc_.SampleDesc.Count) desc_.SampleDesc.Count = 1;
    presenter_ = std::make_shared<Presenter>(device_->gpu(), window_);
    if (!presenter_->ready()) return DXGI_ERROR_UNSUPPORTED;
    HRESULT hr = createPicture();
    if (FAILED(hr)) return hr;
    if (desc_.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) {
        latency_ = 1;
        presenter_->frameDone = CreateSemaphoreA(nullptr, 1, DXGI_MAX_SWAP_CHAIN_BUFFERS, nullptr);
    }
    if (!fullscreen_.Windowed) SetFullscreenState(TRUE, nullptr);
    return S_OK;
}

namespace {

DWORD screenRate() {
    DEVMODEW mode = {};
    mode.dmSize = sizeof mode;
    return EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ? mode.dmDisplayFrequency : 60;
}

}  // namespace

HRESULT SwapChain::createPicture() {
    const uint32_t said = 1'000'000 / screenRate();
    // What was found out about the screen still holds for a picture of another size.
    if (presenter_->said.exchange(said) != said) presenter_->period = said;
    if (!meter::rate) meter::rate = (1'000'000 + said / 2) / said;
    if (!desc_.Width || !desc_.Height) {
        RECT r = {};
        GetClientRect(window_, &r);
        if (!desc_.Width) desc_.Width = UINT(std::max<LONG>(r.right, 1));
        if (!desc_.Height) desc_.Height = UINT(std::max<LONG>(r.bottom, 1));
    }
    ImageDesc d = {D3D11_RESOURCE_DIMENSION_TEXTURE2D, desc_.Width, desc_.Height, 1, 1, 1, desc_.Format, desc_.SampleDesc.Count, D3D11_USAGE_DEFAULT,
                   D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    if (desc_.BufferUsage & DXGI_USAGE_UNORDERED_ACCESS) d.bind |= D3D11_BIND_UNORDERED_ACCESS;
    else d.turned = d.samples == 1 && presenter_->turns(formatOf(d.format, false).vk);
    HRESULT hr = device_->createImage(d, nullptr, true, picture_);
    if (FAILED(hr) && d.samples > 1) {
        // As many samples as the chip has.
        d.samples = desc_.SampleDesc.Count = 4;
        hr = device_->createImage(d, nullptr, true, picture_);
    }
    resolved_ = nullptr;
    if (SUCCEEDED(hr) && d.samples > 1) {
        d.samples = 1;
        hr = device_->createImage(d, nullptr, true, resolved_);
    }
    // Windows shows another of the buffers each time, and gives the game one it cannot know.
    if (SUCCEEDED(hr)) picture_->shownOnce = desc_.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (resolved_) resolved_->shownOnce = true;
    return hr;
}

// To the microsecond, which Sleep() is not made for.
static void rest(int64_t micros) {
    using Delay = LONG(NTAPI*)(BOOLEAN, const LARGE_INTEGER*);
    static const auto delay = reinterpret_cast<Delay>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtDelayExecution")));
    LARGE_INTEGER time;
    time.QuadPart = -micros * 10;
    if (delay) delay(FALSE, &time);
    else Sleep(DWORD(micros / 1000));
}

HRESULT SwapChain::Present(UINT interval, UINT flags) {
    if (interval > 4) return DXGI_ERROR_INVALID_CALL;
    if (device_->gpu().lost) return DXGI_ERROR_DEVICE_REMOVED;
    if (flags & DXGI_PRESENT_TEST) return S_OK;
    meter::frame(desc_.Width, desc_.Height);
    if (const int64_t kept = pace_.show(sinceStart(), presenter_->period, interval, presenter_->busy)) {
        const meter::Span span(meter::Paced);
        rest(kept);
    }
    shownAt_ = meter::now();
    // What it waited for the chip for is none of its own time.
    const uint64_t answered = meter::parts[meter::Asked];
    presenter_->game = uint32_t(std::max(pace_.game() - float(meter::micros(LONGLONG(answered - std::exchange(asked_, answered)))), 0.f));
    auto& context = device_->immediate();
    uint64_t ticket;
    {
        auto entered = context.enter();
        context.emit([presenter = presenter_, picture = picture_, resolved = resolved_, interval, frame = pace_.frame()](Renderer& r) {
            presenter->present(r, *picture, resolved.get(), interval, frame);
        });
        ticket = context.send();
    }
    count_++;
    tickets_.push_back(ticket);
    // The next frame begins when the one before this has gone to the chip: the game answers sooner
    // to the player than with the three frames in between that Windows would allow.
    UINT asked = latency_;
    if (!asked) device_->GetMaximumFrameLatency(&asked);
    static const bool shortest = [] {
        char value[4];
        return GetEnvironmentVariableA("GAMEDECK_SHORT_QUEUE", value, sizeof value) && value[0] == '1';
    }();
    size_t ahead = shortest ? 0 : std::min(asked, 2u) - 1;
    {
        const meter::Span span(meter::Behind);
        while (tickets_.size() > ahead) {
            device_->queue().wait(tickets_.front());
            tickets_.pop_front();
        }
    }
    for (const Pace::Frame& frame : presenter_->taken()) pace_.taken(frame);
    if (const int64_t held = pace_.hold(sinceStart())) {
        const meter::Span span(meter::Held);
        rest(held);
    }
    presenter_->slack = pace_.slack();
    return S_OK;
}

HRESULT SwapChain::GetBuffer(UINT index, REFIID iid, void** out) {
    if (index >= desc_.BufferCount) return DXGI_ERROR_INVALID_CALL;
    return interfaceOf(picture_.get())->QueryInterface(iid, out);
}

HRESULT SwapChain::ResizeBuffers(UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    if (count) desc_.BufferCount = count;
    if (format != DXGI_FORMAT_UNKNOWN) desc_.Format = format;
    desc_.Width = width;
    desc_.Height = height;
    desc_.Flags = flags;
    return createPicture();
}

// ---- The window ----
// The screen keeps its size; a picture of another size is stretched over it.

void SwapChain::fillScreen(bool fill) {
    if (fill == filling_) return;
    filling_ = fill;
    if (fill) {
        MONITORINFO monitor = {};
        monitor.cbSize = sizeof monitor;
        if (!GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTOPRIMARY), &monitor)) return;
        style_ = GetWindowLongW(window_, GWL_STYLE);
        exStyle_ = GetWindowLongW(window_, GWL_EXSTYLE);
        GetWindowRect(window_, &place_);
        SetWindowLongW(window_, GWL_STYLE, style_ & ~LONG(WS_OVERLAPPEDWINDOW));
        SetWindowLongW(window_, GWL_EXSTYLE, exStyle_ & ~LONG(WS_EX_OVERLAPPEDWINDOW));
        auto& r = monitor.rcMonitor;
        SetWindowPos(window_, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    } else if (IsWindow(window_)) {
        SetWindowLongW(window_, GWL_STYLE, style_);
        SetWindowLongW(window_, GWL_EXSTYLE, exStyle_);
        SetWindowPos(window_, nullptr, place_.left, place_.top, place_.right - place_.left, place_.bottom - place_.top, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

HRESULT SwapChain::SetFullscreenState(WINBOOL fullscreen, IDXGIOutput*) {
    fullscreen_.Windowed = !fullscreen;
    fillScreen(fullscreen);
    return S_OK;
}

HRESULT SwapChain::GetFullscreenState(WINBOOL* fullscreen, IDXGIOutput** target) {
    if (fullscreen) *fullscreen = !fullscreen_.Windowed;
    if (target) {
        *target = nullptr;
        if (!fullscreen_.Windowed) GetContainingOutput(target);
    }
    return S_OK;
}

HRESULT SwapChain::ResizeTarget(const DXGI_MODE_DESC* mode) {
    if (!mode) return DXGI_ERROR_INVALID_CALL;
    if (filling_ || !mode->Width || !mode->Height) return S_OK;
    RECT r = {0, 0, LONG(mode->Width), LONG(mode->Height)};
    AdjustWindowRectEx(&r, DWORD(GetWindowLongW(window_, GWL_STYLE)), GetMenu(window_) != nullptr, DWORD(GetWindowLongW(window_, GWL_EXSTYLE)));
    SetWindowPos(window_, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return S_OK;
}

HRESULT SwapChain::GetContainingOutput(IDXGIOutput** out) {
    Com<IDXGIAdapter> adapter;
    HRESULT hr = device_->GetAdapter(adapter.put());
    return FAILED(hr) ? hr : adapter->EnumOutputs(0, out);
}

HRESULT SwapChain::GetDesc(DXGI_SWAP_CHAIN_DESC* out) {
    if (!out) return E_INVALIDARG;
    *out = {};
    out->BufferDesc.Width = desc_.Width;
    out->BufferDesc.Height = desc_.Height;
    out->BufferDesc.RefreshRate = fullscreen_.RefreshRate;
    out->BufferDesc.Format = desc_.Format;
    out->BufferDesc.ScanlineOrdering = fullscreen_.ScanlineOrdering;
    out->BufferDesc.Scaling = fullscreen_.Scaling;
    out->SampleDesc = desc_.SampleDesc;
    out->BufferUsage = desc_.BufferUsage;
    out->BufferCount = desc_.BufferCount;
    out->OutputWindow = window_;
    out->Windowed = fullscreen_.Windowed;
    out->SwapEffect = desc_.SwapEffect;
    out->Flags = desc_.Flags;
    return S_OK;
}

HRESULT SwapChain::GetFrameStatistics(DXGI_FRAME_STATISTICS* out) {
    if (!out) return E_INVALIDARG;
    *out = {};
    out->PresentCount = out->PresentRefreshCount = out->SyncRefreshCount = count_;
    out->SyncQPCTime.QuadPart = shownAt_;
    return S_OK;
}

HRESULT SwapChain::SetMaximumFrameLatency(UINT latency) {
    if (!presenter_->frameDone || !latency || latency > DXGI_MAX_SWAP_CHAIN_BUFFERS) return DXGI_ERROR_INVALID_CALL;
    if (latency > latency_) ReleaseSemaphore(presenter_->frameDone, LONG(latency - latency_), nullptr);
    latency_ = latency;
    return S_OK;
}

HANDLE SwapChain::GetFrameLatencyWaitableObject() {
    HANDLE own = nullptr;
    // The game closes the one it is given.
    if (presenter_->frameDone) DuplicateHandle(GetCurrentProcess(), presenter_->frameDone, GetCurrentProcess(), &own, 0, FALSE, DUPLICATE_SAME_ACCESS);
    return own;
}

HRESULT Device::MakeSwapChain(IDXGIFactory* factory, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc, const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput*,
                              IDXGISwapChain1** out) {
    if (!out || !desc) return DXGI_ERROR_INVALID_CALL;
    *out = nullptr;
    Com<SwapChain> made = new SwapChain(*this, factory, window, *desc, fullscreen);
    HRESULT hr = made->create();
    if (SUCCEEDED(hr)) *out = made.take();
    return hr;
}

}  // namespace gd
