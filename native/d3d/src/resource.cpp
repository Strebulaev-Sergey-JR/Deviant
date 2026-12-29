#include "resource.h"

#include "device.h"
#include "log.h"
#include "store.h"

#include <algorithm>
#include <cmath>

namespace gd {

// ================ Buffers ================

Buffer::~Buffer() {
    gpu.retire(slice, gpu.recording);
    gpu.retire(aside_, gpu.recording);
}

bool Buffer::create(const D3D11_SUBRESOURCE_DATA* data) {
    use_ = desc.CPUAccessFlags & D3D11_CPU_ACCESS_READ ? Use::Readback : Use::Upload;
    const VkDeviceSize size = std::max(desc.ByteWidth, 16u);
    if (!gpu.place(size, use_, slice)) return false;
    front = slice;
    coherent = slice.slab->memory.coherent;
    if (data && data->pSysMem) memcpy(slice.mapped, data->pSysMem, desc.ByteWidth);
    // To the end of the place: a shader may read a whole register there.
    else memset(slice.mapped, 0, size_t(slice.slab->memory.size));
    tell(0, uint32_t(size));
    return true;
}

void Buffer::tell(uint32_t start, uint32_t size) const {
    if (coherent || !size) return;
    const VkDeviceSize atom = gpu.caps.properties.limits.nonCoherentAtomSize, from = (front.offset + start) / atom * atom;
    VkMappedMemoryRange range = {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, front.memory, from, alignUp(front.offset + start + size - from, atom)};
    gpu.vk.FlushMappedMemoryRanges(gpu.device, 1, &range);
}

Slice Buffer::fresh() {
    Shelf* shelf = shelf_;
    if (!shelf) shelf_ = shelf = &gpu.shelf(std::max(desc.ByteWidth, 16u), use_);
    Slice s;
    return gpu.fresh(*shelf, s) ? s : Slice{};
}

void Buffer::part(Slice& old) {
    gpu.retire(old, lastUse || earlyUse ? gpu.recording.load() : 0);
    old = {};
}

void Buffer::rename(const Slice& to, bool late) {
    if (to == slice) return;
    Slice old = std::exchange(slice, to);
    if (late && !late_) aside_ = old;
    else part(old);
    if (!late) part(aside_);
    // Out of a list it may be back where it was before, with what the chip wrote there.
    if (!late && !late_) copied = false;
    late_ = late;
    writtenIn = readIn = 0;
}

HRESULT Buffer::QueryInterface(REFIID iid, void** out) { return answer<ID3D11Buffer, ID3D11Resource, ID3D11DeviceChild>(this, iid, out); }

// ================ Images ================

Image::Image(Gpu& gpu, const ImageDesc& d) : Resource(gpu), desc(d) {
    bind = d.bind;
    depth = depthOnly(d.format) || (d.bind & D3D11_BIND_DEPTH_STENCIL);
    format = formatOf(d.format, depth);
    plain = d.usage == D3D11_USAGE_STAGING;
    turned = d.turned && otherOrder(format.vk) != format.vk;
    // What other devices see stays as it is, blocks are never compressed any further, nor is what shaders
    // write to freely.
    if (d.misc & (D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)) ways = AllFormats | Stencil;
    else if (format.block != 1 || format.planar || (d.bind & D3D11_BIND_UNORDERED_ACCESS)) ways = AllFormats;
    waysAsked = ways.load();

    static const uint32_t asked = [] {
        char value[8] = {};
        GetEnvironmentVariableA("GAMEDECK_TEXTURE_SKIP", value, sizeof value);
        return value[0] >= '1' && value[0] <= '2' && !value[1] ? uint32_t(value[0] - '0') : 0;
    }();
    // Only what is just looked at. It keeps a mip, a useful size and whole blocks.
    bool fits = asked && d.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE2D && (d.usage == D3D11_USAGE_DEFAULT || d.usage == D3D11_USAGE_IMMUTABLE) &&
                d.bind == D3D11_BIND_SHADER_RESOURCE && !d.cpu && d.samples == 1 && !(d.misc & ~UINT(D3D11_RESOURCE_MISC_TEXTURECUBE));
    while (fits && dropped < asked && d.mips > dropped + 1 && std::max(d.width, d.height) >> dropped >= 512 && std::min(d.width, d.height) >> dropped >= 8 &&
           (format.block == 1 || (d.width % (8u << dropped) == 0 && d.height % (8u << dropped) == 0)))
        dropped++;
}

Image::~Image() {
    if (keep && gpu.store) gpu.store->remove(*this);
    forgetLittle();
    if (borrowed || (!handle && !plainBuffer)) return;
    if (shared) {
        {
            Guard guard(shared->lock);
            if (shared->user == this) shared->user = nullptr;
        }
        WakeAllConditionVariable(&shared->turned);
        gpu.later([held = std::move(shared)] {});
        return;
    }
    gpu.later([gpu = &gpu, handle = handle, buffer = plainBuffer, memory = memory] {
        if (handle) gpu->vk.DestroyImage(gpu->device, handle, nullptr);
        if (buffer) gpu->vk.DestroyBuffer(gpu->device, buffer, nullptr);
        gpu->release(memory);
    }, memory.size);
}

SubresourceLayout Image::packed(uint32_t mip) const {
    VkExtent3D e = extent(mip);
    uint32_t columns = (e.width + format.block - 1) / format.block, rows = (e.height + format.block - 1) / format.block;
    // Whole texels in a row, and rows on borders that both the chip and wide loads like.
    uint32_t row = alignUp(columns, format.bytes % 3 ? std::max(1u, 64u / format.bytes) : 4u) * format.bytes;
    // The colours of a video's picture follow in rows as long, half as many.
    return {0, row, row * rows, VkDeviceSize(row) * (format.planar ? rows + rows / 2 : rows) * e.depth};
}

void Image::fill(uint8_t* to, const SubresourceLayout& layout, const Format& format, VkExtent3D size, const void* from, uint32_t rowPitch, uint32_t slicePitch) {
    uint32_t columns = (size.width + format.block - 1) / format.block, rows = (size.height + format.block - 1) / format.block;
    uint32_t bytes = columns * format.bytes;
    auto source = static_cast<const uint8_t*>(from);
    for (uint32_t z = 0; z < size.depth; z++) {
        if (rowPitch == layout.rowPitch && bytes + 64 > rowPitch) {
            memcpy(to + size_t(z) * layout.slicePitch, source + size_t(z) * slicePitch, size_t(rowPitch) * (rows - 1) + bytes);
            continue;
        }
        for (uint32_t y = 0; y < rows; y++)
            memcpy(to + size_t(z) * layout.slicePitch + size_t(y) * layout.rowPitch, source + size_t(z) * slicePitch + size_t(y) * rowPitch, bytes);
    }
}

void Image::look(uint32_t mip, const void* from, uint32_t rowPitch, bool whole) {
    if (desc.bind != D3D11_BIND_SHADER_RESOURCE || desc.dimension != D3D11_RESOURCE_DIMENSION_TEXTURE2D || desc.layers > 1 || desc.samples > 1 ||
        std::max(desc.width, desc.height) > 16 || format.block > 1 || format.bytes > 4) return;
    if (same.version != version) same.mips = 0;
    const VkExtent3D size = extent(mip);
    uint32_t first = 0;
    if (whole && from) memcpy(&first, from, format.bytes);
    auto differs = [&](uint32_t x, uint32_t y) { return memcmp(static_cast<const uint8_t*>(from) + size_t(y) * rowPitch + x * format.bytes, &first, format.bytes) != 0; };
    bool one = whole && from;
    for (uint32_t y = 0; y < size.height && one; y++)
        for (uint32_t x = 0; x < size.width && one; x++) one = !differs(x, y);
    if (!one || (same.mips && same.texel != first)) same.mips = 0;
    if (!one) return;
    same.texel = first;
    same.mips |= 1u << mip;
}

bool Image::oneColour(const Format& as, uint32_t colour[4]) const {
    if (same.mips != (1u << desc.mips) - 1 || same.version != version || shares) return false;
    int count = 4;
    bool turnedRound = false, light = false;
    switch (as.vk) {
    case VK_FORMAT_R8_UNORM: count = 1; break;
    case VK_FORMAT_R8G8_UNORM: count = 2; break;
    case VK_FORMAT_R8G8B8A8_UNORM: break;
    case VK_FORMAT_R8G8B8A8_SRGB: light = true; break;
    case VK_FORMAT_B8G8R8A8_UNORM: turnedRound = true; break;
    case VK_FORMAT_B8G8R8A8_SRGB: turnedRound = light = true; break;
    default: return false;
    }
    float is[4] = {0, 0, 0, 1};
    for (int l = 0; l < count; l++) {
        const float v = float(same.texel >> 8 * (turnedRound && l < 3 ? 2 - l : l) & 255) / 255;
        is[l] = !light || l == 3 ? v : v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    }
    const VkComponentSwizzle order[4] = {as.swizzle.r, as.swizzle.g, as.swizzle.b, as.swizzle.a};
    for (int l = 0; l < 4; l++) {
        const VkComponentSwizzle o = order[l];
        const float v = o == VK_COMPONENT_SWIZZLE_IDENTITY ? is[l] : o == VK_COMPONENT_SWIZZLE_ZERO ? 0 : o == VK_COMPONENT_SWIZZLE_ONE ? 1 : is[o - VK_COMPONENT_SWIZZLE_R];
        memcpy(&colour[l], &v, 4);
    }
    return true;
}

HRESULT Image::create(const D3D11_SUBRESOURCE_DATA* data) {
    if (!format) {
        GD_LOG_SOME("a texture of format %d", desc.format);
        return E_INVALIDARG;
    }
    if (plain) {
        VkDeviceSize total = 0;
        for (uint32_t i = 0; i < subresources(); i++) {
            SubresourceLayout l = packed(i % desc.mips);
            l.offset = total;
            total = alignUp<VkDeviceSize>(total + l.size, 768);
            layouts.push_back(l);
        }
        Use use = desc.cpu & D3D11_CPU_ACCESS_READ ? Use::Readback : Use::Upload;
        if (!gpu.createBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, use, plainBuffer, memory)) return E_OUTOFMEMORY;
        for (uint32_t i = 0; i < subresources(); i++) {
            if (data) fill(memory.mapped + layouts[i].offset, layouts[i], format, extent(i % desc.mips), data[i].pSysMem, data[i].SysMemPitch, data[i].SysMemSlicePitch);
            else memset(memory.mapped + layouts[i].offset, 0, layouts[i].size);
        }
        return S_OK;
    }

    for (uint32_t i = 0; data && i < desc.mips; i++) look(i, data[i].pSysMem, data[i].SysMemPitch, true);
    // Known from an earlier run, or from another image: then it need not be made as it is given.
    if (data && gpu.store && gpu.store->recognize(*this, data)) {
        gpu.store->add(*this);
        return S_OK;
    }
    if (HRESULT hr = make(keptAs(), 0, handle, memory); FAILED(hr)) return hr;

    // What other devices see must be there before they do anything with it.
    if (desc.misc & (D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX)) {
        shared = std::make_shared<SharedImage>(gpu.shared_from_this(), desc, handle, memory);
        shares = gpu.shares = true;
    }

    bool failed = false;
    // What other devices see is at the chip before this returns.
    const bool alone = bool(shared);
    // What is handed over is in memory until the chip has copied it, and a game that loads hands over much
    // between two submissions: there is room made for it first.
    VkDeviceSize handed = 0;
    for (uint32_t i = 0; data && !alone && i < subresources(); i++)
        if (data[i].pSysMem && i % desc.mips >= dropped) handed += alignUp<VkDeviceSize>(packed(i % desc.mips).size, 16);
    const Room room(gpu, handed);
    std::vector<std::pair<VkBuffer, Memory>> own;
    auto begin = [&](VkCommandBuffer commands) {
        VkImageMemoryBarrier2 barrier = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        // The image is new, so nothing has to be waited for before it takes its layout.
        barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        barrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = handle;
        barrier.subresourceRange = {format.aspects, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        VkDependencyInfo dependency = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependency.imageMemoryBarrierCount = 1;
        dependency.pImageMemoryBarriers = &barrier;
        gpu.vk.CmdPipelineBarrier2(commands, &dependency);

        VkImageSubresourceRange whole = barrier.subresourceRange;
        if (data) {
            for (uint32_t i = 0; i < subresources() && !failed; i++) {
                if (!data[i].pSysMem) continue;
                uint32_t mip = i % desc.mips;
                if (mip < dropped) continue;
                SubresourceLayout l = packed(mip);
                Staging staging;
                VkBuffer from = VK_NULL_HANDLE;
                uint8_t* to = nullptr;
                VkBufferImageCopy copy = {};
                if (alone) {
                    Memory piece;
                    if (gpu.createBuffer(l.size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, Use::Upload, from, piece)) {
                        own.emplace_back(from, piece);
                        to = piece.mapped;
                    }
                } else {
                    staging = gpu.stage(l.size, alignment(format), true);
                    from = staging.buffer;
                    to = staging.mapped;
                    copy.bufferOffset = staging.offset;
                }
                if (!to) {
                    failed = true;
                    break;
                }
                fill(to, l, format, extent(mip), data[i].pSysMem, data[i].SysMemPitch, data[i].SysMemSlicePitch);
                copy.bufferRowLength = l.rowPitch / format.bytes * format.block;
                copy.imageSubresource = {copyAspects(), mip - dropped, i / desc.mips, 1};
                copy.imageExtent = extent(mip);
                gpu.vk.CmdCopyBufferToImage(commands, from, handle, VK_IMAGE_LAYOUT_GENERAL, 1, &copy);
            }
        } else if (depth) {
            VkClearDepthStencilValue zero = {};
            gpu.vk.CmdClearDepthStencilImage(commands, handle, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &whole);
        } else if (format.block == 1 && (desc.bind & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS))) {
            // New textures are black, and games rely on it for what they draw into.
            VkClearColorValue zero = {};
            gpu.vk.CmdClearColorImage(commands, handle, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &whole);
        }
        // Whatever is copied into it next among the early commands comes after this.
        earlyUse = gpu.recording;
    };
    if (alone) failed |= !gpu.now(begin);
    else gpu.early(begin);
    for (auto& [buffer, piece] : own) {
        gpu.vk.DestroyBuffer(gpu.device, buffer, nullptr);
        gpu.release(piece);
    }
    if (gpu.store && !failed) gpu.store->add(*this);
    return failed ? E_OUTOFMEMORY : S_OK;
}

HRESULT Image::make(VkFormat as, uint32_t less, VkImage& image, Memory& into, bool grow, const VkExtent2D* size) const {
    const uint32_t skipped = dropped + less;
    VkImageCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D ? VK_IMAGE_TYPE_1D
                     : desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = as;
    info.extent = size ? VkExtent3D{size->width, size->height, 1} : extent(skipped);
    info.mipLevels = desc.mips - skipped + (as != keptAs() && halves());
    info.arrayLayers = desc.layers;
    info.samples = VkSampleCountFlagBits(desc.samples);
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if ((desc.bind & D3D11_BIND_SHADER_RESOURCE) || size) info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if (desc.bind & D3D11_BIND_RENDER_TARGET) info.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (desc.bind & D3D11_BIND_DEPTH_STENCIL) info.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    if (desc.bind & D3D11_BIND_UNORDERED_ACCESS) info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
    if (desc.misc & D3D11_RESOURCE_MISC_TEXTURECUBE) info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    // Some games look at any six layers as a cube without having said so.
    else if (info.imageType == VK_IMAGE_TYPE_2D && desc.layers >= 6 && desc.width == desc.height && desc.samples == 1)
        info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    if (info.imageType == VK_IMAGE_TYPE_3D && (desc.bind & D3D11_BIND_RENDER_TARGET)) info.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;

    VkFormat family[8] = {};
    VkImageFormatListCreateInfo list = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO};
    VkImageStencilUsageCreateInfo stencil = {VK_STRUCTURE_TYPE_IMAGE_STENCIL_USAGE_CREATE_INFO, nullptr, info.usage & ~VkImageUsageFlags(VK_IMAGE_USAGE_SAMPLED_BIT)};
    // Views with another format are allowed of an image without one, and of what a swap chain shows.
    if (as != keptAs()) {
        // Of the smaller formats there are two: as it is, and with light the way eyes see it.
        list.viewFormatCount = format.typeless ? 2 : 1;
        family[0] = as;
        family[1] = isLight(format.vk) ? VkFormat(as - 1) : VkFormat(as + 1);
        list.pViewFormats = family;
        if (format.typeless) {
            info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
            info.pNext = &list;
        }
    } else if (!depth && (format.typeless || dxgiOwner)) {
        list.viewFormatCount = formatFamily(desc.format, waysAsked & AllFormats, family);
        if (format.bytes == 4 && format.block == 1 && (desc.bind & D3D11_BIND_UNORDERED_ACCESS)) {
            for (VkFormat f : {VK_FORMAT_R32_UINT, VK_FORMAT_R32_SINT, VK_FORMAT_R32_SFLOAT})
                if (list.viewFormatCount < 8 && std::find(family, family + list.viewFormatCount, f) == family + list.viewFormatCount)
                    family[list.viewFormatCount++] = f;
        }
        if (turned)
            for (auto& f : family) f = otherOrder(f);
        list.pViewFormats = family;
        if (list.viewFormatCount > 1) {
            info.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT | VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
            info.pNext = &list;
        }
    } else if ((format.aspects & VK_IMAGE_ASPECT_STENCIL_BIT) && (info.usage & VK_IMAGE_USAGE_SAMPLED_BIT) && !(waysAsked & Stencil)) {
        info.pNext = &stencil;
    }

    VkPhysicalDeviceImageFormatInfo2 ask = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2, info.pNext};
    ask.format = info.format;
    ask.type = info.imageType;
    ask.tiling = info.tiling;
    ask.usage = info.usage;
    ask.flags = info.flags;
    VkImageFormatProperties2 can = {VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
    if (gpu.vk.GetPhysicalDeviceImageFormatProperties2(gpu.physical, &ask, &can) != VK_SUCCESS || !(can.imageFormatProperties.sampleCounts & info.samples) ||
        info.extent.width > can.imageFormatProperties.maxExtent.width || info.extent.height > can.imageFormatProperties.maxExtent.height ||
        info.arrayLayers > can.imageFormatProperties.maxArrayLayers) {
        GD_LOG_SOME("the chip has no texture of format %d, %ux%ux%u, %u samples, bound as %#x", desc.format, desc.width, desc.height, desc.layers,
                    desc.samples, desc.bind);
        return E_INVALIDARG;
    }

    if (gpu.vk.CreateImage(gpu.device, &info, nullptr, &image) != VK_SUCCESS) return E_OUTOFMEMORY;
    VkImageMemoryRequirementsInfo2 which = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2, nullptr, image};
    VkMemoryDedicatedRequirements alone = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 needs = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2, &alone};
    gpu.vk.GetImageMemoryRequirements2(gpu.device, &which, &needs);
    if (!gpu.allocate(needs.memoryRequirements, Use::Image, alone.prefersDedicatedAllocation, image, into, grow) ||
        gpu.vk.BindImageMemory(gpu.device, image, into.memory, into.offset) != VK_SUCCESS) {
        gpu.vk.DestroyImage(gpu.device, image, nullptr);
        gpu.release(into);
        image = VK_NULL_HANDLE;
        into = {};
        return E_OUTOFMEMORY;
    }
    if (desc.bind & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS)) {
        into.target = true;
        gpu.targets += into.size;
    }
    return S_OK;
}

// Whether nothing more has to be asked for before a view may have this format.
bool Image::viewable(VkFormat as) const {
    VkFormat family[8];
    if (!format.typeless && !dxgiOwner) return true;
    for (bool all : {false, true}) {
        const uint32_t count = formatFamily(desc.format, all, family);
        if (std::find(family, family + count, as) != family + count) return !all;
    }
    return true;
}

void Image::become(VkImage image, const Memory& now, VkFormat as, uint32_t less, uint8_t more) {
    Guard guard(gpu.viewsLock);
    ways |= more;
    std::vector<VkImageView> old;
    for (View* v : views)
        for (VkImageView* had : {&v->view, &v->more})
            if (*had) old.push_back(std::exchange(*had, VK_NULL_HANDLE));
    gpu.later([gpu = &gpu, old = std::move(old), handle = handle, memory = memory] {
        for (auto v : old) gpu->vk.DestroyImageView(gpu->device, v, nullptr);
        if (handle) gpu->vk.DestroyImage(gpu->device, handle, nullptr);
        gpu->release(memory);
    }, memory.size);
    handle = image;
    memory = now;
    instead = as;
    gone = less;
    absent = gone || !handle;
    altered = absent || instead;
    for (View* v : views) v->lookAgain();
}

bool Image::lessen(VkExtent2D size) {
    forgetLittle();
    inFull = true;
    if (FAILED(make(keptAs(), 0, little.handle, little.memory, true, &size))) return false;
    little.size = size;
    VkImageViewUsageCreateInfo use = {VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, nullptr, VK_IMAGE_USAGE_SAMPLED_BIT};
    VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &use};
    info.image = little.handle;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = keptAs();
    info.subresourceRange = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 1, 0, 1};
    if (gpu.vk.CreateImageView(gpu.device, &info, nullptr, &little.seen) != VK_SUCCESS) {
        forgetLittle();
        return false;
    }
    little.serial = gpu.serial();
    // Nobody has used it before, so this may go ahead of everything.
    gpu.early([&](VkCommandBuffer c) {
        VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
        b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
        b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = little.handle;
        b.subresourceRange = {format.aspects, 0, 1, 0, 1};
        VkDependencyInfo d = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        d.imageMemoryBarrierCount = 1;
        d.pImageMemoryBarriers = &b;
        gpu.vk.CmdPipelineBarrier2(c, &d);
    });
    return true;
}

void Image::forgetLittle() {
    inLittle = false;
    if (!little.handle) return;
    std::vector<VkImageView> old = {little.seen, little.whole};
    {
        Guard guard(gpu.viewsLock);
        for (View* v : views)
            if (v->littleView) old.push_back(std::exchange(v->littleView, VK_NULL_HANDLE));
    }
    gpu.later([gpu = &gpu, old = std::move(old), handle = little.handle, memory = little.memory] {
        for (auto v : old) gpu->vk.DestroyImageView(gpu->device, v, nullptr);
        gpu->vk.DestroyImage(gpu->device, handle, nullptr);
        gpu->release(memory);
    }, little.memory.size);
    little = {};
}

VkImageView Image::drawable() {
    if (little.whole && little.wholeOf == handle) return little.whole;
    if (little.whole) gpu.later([gpu = &gpu, old = little.whole] { gpu->vk.DestroyImageView(gpu->device, old, nullptr); });
    little.whole = VK_NULL_HANDLE;
    VkImageViewUsageCreateInfo use = {VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, nullptr,
                                      VkImageUsageFlags(depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)};
    VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &use};
    info.image = little.wholeOf = handle;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = keptAs();
    info.subresourceRange = {format.aspects, 0, 1, 0, 1};
    if (gpu.vk.CreateImageView(gpu.device, &info, nullptr, &little.whole) != VK_SUCCESS) little.whole = VK_NULL_HANDLE;
    return little.whole;
}

bool Image::renew() {
    Guard guard(gpu.viewsLock);
    bool any = false;
    for (View* v : views)
        if (!v->view) any |= v->lookAgain();
    return any;
}

void Image::adopt(std::shared_ptr<SharedImage> of) {
    handle = of->handle;
    memory = of->memory;
    shared = std::move(of);
    shares = gpu.shares = true;
}

void Image::adoptColours(const Image& whole) {
    borrowed = true;
    memory = whole.memory;
    plainBuffer = whole.plainBuffer;
    for (uint32_t i = 0; i < subresources(); i++) {
        auto& l = whole.layouts[i];
        uint32_t rows = extent(i % desc.mips).height;
        layouts.push_back({l.offset + l.slicePitch, l.rowPitch, l.rowPitch * rows, VkDeviceSize(l.rowPitch) * rows});
    }
}

// ================ Images of several devices ================

namespace {

struct Shared {
    Mutex lock;
    std::map<uint32_t, std::weak_ptr<SharedImage>> images;
    uint32_t last = 0;
};
Shared& everyShared() {
    // Never destroyed: images may still be let go of while the program ends.
    static Shared& all = *new Shared;
    return all;
}

struct SharedName {
    char mark[8];
    DWORD process;
    uint32_t number;
};
constexpr char MARK[8] = {'g', 'd', 's', 'h', 'a', 'r', 'e', '1'};

}  // namespace

SharedImage::SharedImage(std::shared_ptr<Gpu> gpu, const ImageDesc& desc, VkImage handle, const Memory& memory)
    : gpu(std::move(gpu)), desc(desc), handle(handle), memory(memory) {}

SharedImage::~SharedImage() {
    if (number) {
        Guard guard(everyShared().lock);
        everyShared().images.erase(number);
    }
    gpu->vk.DestroyImage(gpu->device, handle, nullptr);
    gpu->release(memory);
}

std::shared_ptr<SharedImage> SharedImage::find(uint32_t number) {
    Guard guard(everyShared().lock);
    auto known = everyShared().images.find(number);
    return known == everyShared().images.end() ? nullptr : known->second.lock();
}

namespace {

uint32_t numberOf(const std::shared_ptr<SharedImage>& image) {
    auto& all = everyShared();
    Guard guard(all.lock);
    if (!image->number) {
        // Told apart by its size from the handles of Windows, as its own are.
        image->number = 0x40000000 | (++all.last << 2 & 0x3FFFFFFC) | 2;
        all.images[image->number] = image;
    }
    return image->number;
}

}  // namespace

uint32_t sharedNumber(HANDLE handle) {
    SharedName name = {};
    if (const void* seen = MapViewOfFile(handle, FILE_MAP_READ, 0, 0, sizeof name)) {
        memcpy(&name, seen, sizeof name);
        UnmapViewOfFile(seen);
    }
    return !memcmp(name.mark, MARK, sizeof MARK) && name.process == GetCurrentProcessId() ? name.number : 0;
}

HRESULT DxgiSurface::GetSharedHandle(HANDLE* out) {
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    if (!image_.shared || (image_.desc.misc & D3D11_RESOURCE_MISC_SHARED_NTHANDLE)) return E_INVALIDARG;
    *out = reinterpret_cast<HANDLE>(uintptr_t(numberOf(image_.shared)));
    return S_OK;
}

HRESULT DxgiSurface::CreateSharedHandle(const SECURITY_ATTRIBUTES* attributes, DWORD, const WCHAR* name, HANDLE* out) {
    if (!out) return E_INVALIDARG;
    *out = nullptr;
    if (!image_.shared || !(image_.desc.misc & D3D11_RESOURCE_MISC_SHARED_NTHANDLE)) return E_INVALIDARG;
    HANDLE made = CreateFileMappingW(INVALID_HANDLE_VALUE, const_cast<SECURITY_ATTRIBUTES*>(attributes), PAGE_READWRITE, 0, sizeof(SharedName), name);
    if (!made) return HRESULT_FROM_WIN32(GetLastError());
    if (name && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(made);
        return DXGI_ERROR_NAME_ALREADY_EXISTS;
    }
    void* to = MapViewOfFile(made, FILE_MAP_WRITE, 0, 0, sizeof(SharedName));
    if (!to) {
        CloseHandle(made);
        return E_OUTOFMEMORY;
    }
    SharedName is = {{}, GetCurrentProcessId(), numberOf(image_.shared)};
    memcpy(is.mark, MARK, sizeof MARK);
    memcpy(to, &is, sizeof is);
    UnmapViewOfFile(to);
    *out = made;
    return S_OK;
}

HRESULT KeyedMutex::GetDevice(REFIID iid, void** out) {
    Com<ID3D11Device> device;
    owner_->GetDevice(device.put());
    return device->QueryInterface(iid, out);
}

HRESULT KeyedMutex::AcquireSync(UINT64 key, DWORD milliseconds) {
    SharedImage& s = *image_.shared;
    ULONGLONG until = GetTickCount64() + milliseconds;
    Guard guard(s.lock);
    if (s.user == &image_) return DXGI_ERROR_INVALID_CALL;
    while (s.user || s.key != key) {
        ULONGLONG now = GetTickCount64();
        if (milliseconds != INFINITE && now >= until) return HRESULT(WAIT_TIMEOUT);
        SleepConditionVariableSRW(&s.turned, s.lock.native(), milliseconds == INFINITE ? INFINITE : DWORD(until - now), 0);
    }
    s.user = &image_;
    return S_OK;
}

HRESULT KeyedMutex::ReleaseSync(UINT64 key) {
    SharedImage& s = *image_.shared;
    {
        Guard guard(s.lock);
        if (s.user != &image_) return DXGI_ERROR_INVALID_CALL;
    }
    // The next one's work must come after all that was done here.
    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> context;
    owner_->GetDevice(device.put());
    device->GetImmediateContext(context.put());
    context->Flush();
    {
        Guard guard(s.lock);
        s.key = key;
        s.user = nullptr;
    }
    WakeAllConditionVariable(&s.turned);
    return S_OK;
}

HRESULT DxgiSurface::GetDevice(REFIID iid, void** out) {
    Com<ID3D11Device> device;
    owner_->GetDevice(device.put());
    return device->QueryInterface(iid, out);
}
HRESULT DxgiSurface::GetDesc(DXGI_SURFACE_DESC* out) {
    if (!out) return DXGI_ERROR_INVALID_CALL;
    *out = {image_.desc.width, image_.desc.height, image_.desc.format, {image_.desc.samples, 0}};
    return S_OK;
}
HRESULT DxgiSurface::Map(DXGI_MAPPED_RECT* out, UINT flags) {
    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> context;
    owner_->GetDevice(device.put());
    device->GetImmediateContext(context.put());
    D3D11_MAP type = (flags & DXGI_MAP_READ) && (flags & DXGI_MAP_WRITE) ? D3D11_MAP_READ_WRITE
                     : flags & DXGI_MAP_READ ? D3D11_MAP_READ : flags & DXGI_MAP_DISCARD ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE;
    D3D11_MAPPED_SUBRESOURCE mapped = {};
    HRESULT hr = context->Map(owner_, 0, type, 0, &mapped);
    if (SUCCEEDED(hr)) *out = {INT(mapped.RowPitch), static_cast<BYTE*>(mapped.pData)};
    return hr;
}
HRESULT DxgiSurface::Unmap() {
    Com<ID3D11Device> device;
    Com<ID3D11DeviceContext> context;
    owner_->GetDevice(device.put());
    device->GetImmediateContext(context.put());
    context->Unmap(owner_, 0);
    return S_OK;
}
HRESULT DxgiSurface::GetUsage(DXGI_USAGE* out) {
    if (!out) return DXGI_ERROR_INVALID_CALL;
    *out = (image_.desc.bind & D3D11_BIND_SHADER_RESOURCE ? DXGI_USAGE_SHADER_INPUT : 0) |
           (image_.desc.bind & D3D11_BIND_RENDER_TARGET ? DXGI_USAGE_RENDER_TARGET_OUTPUT : 0) |
           (image_.desc.bind & D3D11_BIND_UNORDERED_ACCESS ? DXGI_USAGE_UNORDERED_ACCESS : 0) | (image_.dxgiOwner ? DXGI_USAGE_BACK_BUFFER : 0);
    return S_OK;
}

HRESULT Texture1D::QueryInterface(REFIID iid, void** out) {
    if (answer<ID3D11Texture1D, ID3D11Resource, ID3D11DeviceChild>(this, iid, out) == S_OK) return S_OK;
    return dxgi(iid, out);
}
void Texture1D::GetDesc(D3D11_TEXTURE1D_DESC* out) {
    auto& d = Image::desc;
    *out = {d.width, d.mips, d.layers, d.format, d.usage, d.bind, d.cpu, d.misc};
}
HRESULT Texture2D::QueryInterface(REFIID iid, void** out) {
    if (answer<ID3D11Texture2D1, ID3D11Texture2D, ID3D11Resource, ID3D11DeviceChild>(this, iid, out) == S_OK) return S_OK;
    return dxgi(iid, out);
}
void Texture2D::GetDesc(D3D11_TEXTURE2D_DESC* out) {
    auto& d = Image::desc;
    *out = {d.width, d.height, d.mips, d.layers, d.format, {d.samples, 0}, d.usage, d.bind, d.cpu, d.misc};
}
void Texture2D::GetDesc1(D3D11_TEXTURE2D_DESC1* out) {
    auto& d = Image::desc;
    *out = {d.width, d.height, d.mips, d.layers, d.format, {d.samples, 0}, d.usage, d.bind, d.cpu, d.misc, D3D11_TEXTURE_LAYOUT_UNDEFINED};
}
HRESULT Texture3D::QueryInterface(REFIID iid, void** out) {
    if (answer<ID3D11Texture3D1, ID3D11Texture3D, ID3D11Resource, ID3D11DeviceChild>(this, iid, out) == S_OK) return S_OK;
    return dxgi(iid, out);
}
void Texture3D::GetDesc(D3D11_TEXTURE3D_DESC* out) {
    auto& d = Image::desc;
    *out = {d.width, d.height, d.depth, d.mips, d.format, d.usage, d.bind, d.cpu, d.misc};
}
void Texture3D::GetDesc1(D3D11_TEXTURE3D_DESC1* out) {
    auto& d = Image::desc;
    *out = {d.width, d.height, d.depth, d.mips, d.format, d.usage, d.bind, d.cpu, d.misc, D3D11_TEXTURE_LAYOUT_UNDEFINED};
}

Resource* resourceOf(ID3D11Resource* resource) {
    if (!resource) return nullptr;
    D3D11_RESOURCE_DIMENSION type;
    resource->GetType(&type);
    switch (type) {
    case D3D11_RESOURCE_DIMENSION_BUFFER: return static_cast<Buffer*>(static_cast<ID3D11Buffer*>(resource));
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: return static_cast<Texture1D*>(static_cast<ID3D11Texture1D*>(resource));
    case D3D11_RESOURCE_DIMENSION_TEXTURE2D: return static_cast<Texture2D*>(static_cast<ID3D11Texture2D1*>(resource));
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D: return static_cast<Texture3D*>(static_cast<ID3D11Texture3D1*>(resource));
    default: return nullptr;
    }
}

ID3D11Resource* interfaceOf(Resource* resource) {
    if (auto b = resource->buffer()) return b;
    auto image = resource->image();
    switch (image->desc.dimension) {
    case D3D11_RESOURCE_DIMENSION_TEXTURE1D: return static_cast<Texture1D*>(image);
    case D3D11_RESOURCE_DIMENSION_TEXTURE3D: return static_cast<Texture3D*>(image);
    default: return static_cast<Texture2D*>(image);
    }
}

// ================ Views ================

bool View::look(VkImageViewType type, VkImageAspectFlags aspects, VkImageUsageFlags usage, bool swizzle) {
    type_ = type;
    aspects_ = aspects;
    usage_ = usage;
    swizzle_ = swizzle;
    Image& i = *resource->image();
    Guard guard(gpu.viewsLock);
    // Another image may be put in its place, but for one that other devices see.
    if (!i.shared) {
        i.views.push_back(this);
        listed_ = true;
    }
    return lookAgain();
}

bool View::lookAgain() {
    Image& i = *resource->image();
    seenAs = i.turned ? otherOrder(format.vk) : format.vk;
    if (!i.handle) return i.absent;
    VkImageViewUsageCreateInfo use = {VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, nullptr, usage_};
    VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &use};
    info.image = i.handle;
    info.viewType = type_;
    info.format = seenAs;
    if (i.instead) {
        if (!smallerKind(format.vk)) {
            // The smaller format has no such numbers: it has to become what it was, before it is used.
            i.keep->plainOnly = true;
            i.absent = i.altered = true;
            return true;
        }
        info.format = isLight(format.vk) ? VkFormat(i.instead + 1) : i.instead;
    } else if (!i.shared) {
        const uint8_t needed = aspects_ == VK_IMAGE_ASPECT_STENCIL_BIT ? Image::Stencil : i.depth || i.viewable(format.vk) ? 0 : Image::AllFormats;
        i.waysAsked |= needed;
        // It is there once the recording thread has made the image anew, before anything is done with it.
        if (needed & ~i.ways) return true;
    }
    if (swizzle_) info.components = format.swizzle;
    uint32_t from = mip, count = mips, skipped = i.dropped + i.gone;
    if (skipped) {
        uint32_t end = std::max(from + count, skipped + 1);
        from = std::max(from, skipped);
        count = end - from;
        from -= skipped;
    }
    info.subresourceRange = {aspects_, from, count, layer, layers};
    if (gpu.vk.CreateImageView(gpu.device, &info, nullptr, &view) != VK_SUCCESS) view = VK_NULL_HANDLE;
    serial = gpu.serial();
    if (i.instead && i.halves()) {
        info.subresourceRange.levelCount = 2;
        if (gpu.vk.CreateImageView(gpu.device, &info, nullptr, &more) != VK_SUCCESS) more = VK_NULL_HANDLE;
        moreSerial = gpu.serial();
    }
    return view;
}

VkImageView View::small() {
    const Image& i = *resource->image();
    if (littleView || !i.little.handle) return littleView;
    VkImageViewUsageCreateInfo use = {VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO, nullptr, usage_};
    VkImageViewCreateInfo info = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, &use};
    info.image = i.little.handle;
    info.viewType = type_;
    info.format = seenAs;
    if (swizzle_) info.components = format.swizzle;
    info.subresourceRange = {aspects_, 0, 1, 0, 1};
    if (gpu.vk.CreateImageView(gpu.device, &info, nullptr, &littleView) != VK_SUCCESS) littleView = VK_NULL_HANDLE;
    littleSerial = gpu.serial();
    return littleView;
}

View::~View() {
    if (listed_) {
        Guard guard(gpu.viewsLock);
        std::erase(resource->image()->views, this);
    }
    if (!view && !littleView && texels_.empty()) return;
    gpu.later([gpu = &gpu, view = view, more = more, small = littleView, texels = std::move(texels_)] {
        for (auto v : {view, more, small})
            if (v) gpu->vk.DestroyImageView(gpu->device, v, nullptr);
        for (auto& t : texels) gpu->vk.DestroyBufferView(gpu->device, t.view, nullptr);
    });
}

const View::Texels* View::texels(const Slice& slice) {
    for (auto& t : texels_)
        if (t.slice == slice) return &t;
    // Contents that keep moving would leave a view behind for each place.
    if (texels_.size() >= 32) {
        gpu.later([gpu = &gpu, old = std::move(texels_)] {
            for (auto& t : old) gpu->vk.DestroyBufferView(gpu->device, t.view, nullptr);
        });
        texels_.clear();
    }
    VkBufferViewCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};
    info.buffer = slice.buffer;
    info.format = format.vk;
    info.offset = slice.offset + start;
    // One view can only cover so many texels.
    info.range = std::min<VkDeviceSize>(bytes / format.bytes, gpu.caps.properties.limits.maxTexelBufferElements) * format.bytes;
    VkBufferView made = VK_NULL_HANDLE;
    if (gpu.vk.CreateBufferView(gpu.device, &info, nullptr, &made) != VK_SUCCESS) return nullptr;
    texels_.push_back({slice, made, gpu.serial()});
    return &texels_.back();
}

namespace {

// Gives a view of a buffer its bytes; an element is what the shader counts in.
HRESULT viewBuffer(View& v, const Buffer& b, DXGI_FORMAT format, UINT first, UINT count, bool raw) {
    uint32_t element;
    if (raw) {
        element = 4;
        v.raw = true;
    } else if (format == DXGI_FORMAT_UNKNOWN) {
        element = b.desc.StructureByteStride;
        v.raw = true;
    } else {
        v.format = formatOf(format, false);
        if (!v.format) return E_INVALIDARG;
        element = v.format.bytes;
    }
    if (!element) return E_INVALIDARG;
    v.start = VkDeviceSize(first) * element;
    if (v.start >= b.desc.ByteWidth) return E_INVALIDARG;
    v.bytes = std::min<VkDeviceSize>(VkDeviceSize(count) * element, b.desc.ByteWidth - v.start);
    return S_OK;
}

uint32_t countFrom(UINT asked, uint32_t first, uint32_t all) { return first >= all ? 0 : std::min(asked, all - first); }

// What a view with [format] is of: the image, or of a video's picture the plane that is kept like that.
Image* planeFor(Image& i, DXGI_FORMAT format) {
    if (!i.chroma) return &i;
    Format f = formatOf(format, false);
    if (!f || f.planar || f.block != 1) return nullptr;
    return f.bytes == i.format.bytes ? &i : f.bytes == i.chroma->format.bytes ? i.chroma.get() : nullptr;
}

VkImageAspectFlags sampledAspect(const Format& f) { return f.aspects & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : f.aspects; }

}  // namespace

HRESULT Srv::create(const D3D11_SHADER_RESOURCE_VIEW_DESC1* given, const VkComponentMapping* order) {
    Resource* r = View::resource.get();
    auto& d = desc_;
    if (given) d = *given;
    if (Buffer* b = r->buffer()) {
        if (!(b->desc.BindFlags & D3D11_BIND_SHADER_RESOURCE)) return E_INVALIDARG;
        if (!given) {
            // Only a buffer of structures says by itself what its elements are.
            if (!(b->desc.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)) return E_INVALIDARG;
            d.Format = DXGI_FORMAT_UNKNOWN;
            d.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
            d.Buffer.FirstElement = 0;
            d.Buffer.NumElements = b->desc.ByteWidth / b->desc.StructureByteStride;
        }
        if (d.ViewDimension == D3D11_SRV_DIMENSION_BUFFEREX)
            return viewBuffer(*this, *b, d.Format, d.BufferEx.FirstElement, d.BufferEx.NumElements, d.BufferEx.Flags & D3D11_BUFFEREX_SRV_FLAG_RAW);
        if (d.ViewDimension != D3D11_SRV_DIMENSION_BUFFER) return E_INVALIDARG;
        return viewBuffer(*this, *b, d.Format, d.Buffer.FirstElement, d.Buffer.NumElements, false);
    }
    Image* seen = planeFor(*r->image(), d.Format);
    if (!seen) return E_INVALIDARG;
    View::resource = seen;
    Image& i = *seen;
    if (!(i.desc.bind & D3D11_BIND_SHADER_RESOURCE) || i.plain) return E_INVALIDARG;
    if (!given) {
        d.Format = i.desc.format;
        bool array = i.desc.layers > 1;
        switch (i.desc.dimension) {
        case D3D11_RESOURCE_DIMENSION_TEXTURE1D:
            d.ViewDimension = array ? D3D11_SRV_DIMENSION_TEXTURE1DARRAY : D3D11_SRV_DIMENSION_TEXTURE1D;
            d.Texture1DArray = {0, UINT(-1), 0, i.desc.layers};
            break;
        case D3D11_RESOURCE_DIMENSION_TEXTURE3D:
            d.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
            d.Texture3D = {0, UINT(-1)};
            break;
        default:
            if (i.desc.misc & D3D11_RESOURCE_MISC_TEXTURECUBE) {
                d.ViewDimension = i.desc.layers > 6 ? D3D11_SRV_DIMENSION_TEXTURECUBEARRAY : D3D11_SRV_DIMENSION_TEXTURECUBE;
                d.TextureCubeArray = {0, UINT(-1), 0, i.desc.layers / 6};
            } else if (i.desc.samples > 1) {
                d.ViewDimension = array ? D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY : D3D11_SRV_DIMENSION_TEXTURE2DMS;
                d.Texture2DMSArray = {0, i.desc.layers};
            } else {
                d.ViewDimension = array ? D3D11_SRV_DIMENSION_TEXTURE2DARRAY : D3D11_SRV_DIMENSION_TEXTURE2D;
                d.Texture2DArray = {0, UINT(-1), 0, i.desc.layers, 0};
            }
        }
    } else if (d.Format == DXGI_FORMAT_UNKNOWN) {
        d.Format = i.desc.format;
    }
    VkImageViewType type;
    UINT askedMips = UINT(-1), askedLayers = 1;
    layer = 0;
    switch (d.ViewDimension) {
    case D3D11_SRV_DIMENSION_TEXTURE1D: type = VK_IMAGE_VIEW_TYPE_1D; mip = d.Texture1D.MostDetailedMip; askedMips = d.Texture1D.MipLevels; break;
    case D3D11_SRV_DIMENSION_TEXTURE1DARRAY:
        type = VK_IMAGE_VIEW_TYPE_1D_ARRAY; mip = d.Texture1DArray.MostDetailedMip; askedMips = d.Texture1DArray.MipLevels;
        layer = d.Texture1DArray.FirstArraySlice; askedLayers = d.Texture1DArray.ArraySize; break;
    case D3D11_SRV_DIMENSION_TEXTURE2D: type = VK_IMAGE_VIEW_TYPE_2D; mip = d.Texture2D.MostDetailedMip; askedMips = d.Texture2D.MipLevels; break;
    case D3D11_SRV_DIMENSION_TEXTURE2DARRAY:
        type = VK_IMAGE_VIEW_TYPE_2D_ARRAY; mip = d.Texture2DArray.MostDetailedMip; askedMips = d.Texture2DArray.MipLevels;
        layer = d.Texture2DArray.FirstArraySlice; askedLayers = d.Texture2DArray.ArraySize; break;
    case D3D11_SRV_DIMENSION_TEXTURE2DMS: type = VK_IMAGE_VIEW_TYPE_2D; break;
    case D3D11_SRV_DIMENSION_TEXTURE2DMSARRAY:
        type = VK_IMAGE_VIEW_TYPE_2D_ARRAY; layer = d.Texture2DMSArray.FirstArraySlice; askedLayers = d.Texture2DMSArray.ArraySize; break;
    case D3D11_SRV_DIMENSION_TEXTURE3D: type = VK_IMAGE_VIEW_TYPE_3D; mip = d.Texture3D.MostDetailedMip; askedMips = d.Texture3D.MipLevels; break;
    case D3D11_SRV_DIMENSION_TEXTURECUBE:
        type = VK_IMAGE_VIEW_TYPE_CUBE; mip = d.TextureCube.MostDetailedMip; askedMips = d.TextureCube.MipLevels; askedLayers = 6; break;
    case D3D11_SRV_DIMENSION_TEXTURECUBEARRAY:
        type = VK_IMAGE_VIEW_TYPE_CUBE_ARRAY; mip = d.TextureCubeArray.MostDetailedMip; askedMips = d.TextureCubeArray.MipLevels;
        layer = d.TextureCubeArray.First2DArrayFace; askedLayers = d.TextureCubeArray.NumCubes == UINT(-1) ? UINT(-1) : d.TextureCubeArray.NumCubes * 6; break;
    default: return E_INVALIDARG;
    }
    mips = countFrom(askedMips, mip, i.desc.mips);
    layers = countFrom(askedLayers, layer, i.desc.layers);
    View::format = formatOf(d.Format, i.depth);
    if (!mips || !layers || !View::format) return E_INVALIDARG;
    if (order) View::format.swizzle = *order;
    return look(type, sampledAspect(View::format), VK_IMAGE_USAGE_SAMPLED_BIT, true) ? S_OK : E_INVALIDARG;
}
HRESULT Srv::QueryInterface(REFIID iid, void** out) {
    return answer<ID3D11ShaderResourceView1, ID3D11ShaderResourceView, ID3D11View, ID3D11DeviceChild>(this, iid, out);
}

HRESULT Uav::create(const D3D11_UNORDERED_ACCESS_VIEW_DESC1* given) {
    Resource* r = View::resource.get();
    auto& d = desc_;
    if (given) d = *given;
    if (Buffer* b = r->buffer()) {
        if (!(b->desc.BindFlags & D3D11_BIND_UNORDERED_ACCESS)) return E_INVALIDARG;
        if (!given) {
            // Only a buffer of structures says by itself what its elements are.
            if (!(b->desc.MiscFlags & D3D11_RESOURCE_MISC_BUFFER_STRUCTURED)) return E_INVALIDARG;
            d.Format = DXGI_FORMAT_UNKNOWN;
            d.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
            d.Buffer.FirstElement = 0;
            d.Buffer.NumElements = b->desc.ByteWidth / b->desc.StructureByteStride;
        }
        if (d.ViewDimension != D3D11_UAV_DIMENSION_BUFFER) return E_INVALIDARG;
        HRESULT hr = viewBuffer(*this, *b, d.Format, d.Buffer.FirstElement, d.Buffer.NumElements, d.Buffer.Flags & D3D11_BUFFER_UAV_FLAG_RAW);
        if (SUCCEEDED(hr) && (d.Buffer.Flags & (D3D11_BUFFER_UAV_FLAG_APPEND | D3D11_BUFFER_UAV_FLAG_COUNTER))) {
            D3D11_BUFFER_DESC count = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS, 0, 0, 0};
            counter = new Buffer(device(), gpu, count);
            if (!counter->create(nullptr)) return E_OUTOFMEMORY;
        }
        return hr;
    }
    Image* seen = planeFor(*r->image(), d.Format);
    if (!seen) return E_INVALIDARG;
    View::resource = seen;
    Image& i = *seen;
    if (!(i.desc.bind & D3D11_BIND_UNORDERED_ACCESS) || i.plain) return E_INVALIDARG;
    if (!given) {
        d.Format = i.desc.format;
        bool array = i.desc.layers > 1;
        if (i.desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
            d.ViewDimension = array ? D3D11_UAV_DIMENSION_TEXTURE1DARRAY : D3D11_UAV_DIMENSION_TEXTURE1D;
            d.Texture1DArray = {0, 0, i.desc.layers};
        } else if (i.desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
            d.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE3D;
            d.Texture3D = {0, 0, UINT(-1)};
        } else {
            d.ViewDimension = array ? D3D11_UAV_DIMENSION_TEXTURE2DARRAY : D3D11_UAV_DIMENSION_TEXTURE2D;
            d.Texture2DArray = {0, 0, i.desc.layers, 0};
        }
    } else if (d.Format == DXGI_FORMAT_UNKNOWN) {
        d.Format = i.desc.format;
    }
    VkImageViewType type;
    UINT askedLayers = 1;
    switch (d.ViewDimension) {
    case D3D11_UAV_DIMENSION_TEXTURE1D: type = VK_IMAGE_VIEW_TYPE_1D; mip = d.Texture1D.MipSlice; break;
    case D3D11_UAV_DIMENSION_TEXTURE1DARRAY:
        type = VK_IMAGE_VIEW_TYPE_1D_ARRAY; mip = d.Texture1DArray.MipSlice; layer = d.Texture1DArray.FirstArraySlice; askedLayers = d.Texture1DArray.ArraySize; break;
    case D3D11_UAV_DIMENSION_TEXTURE2D: type = VK_IMAGE_VIEW_TYPE_2D; mip = d.Texture2D.MipSlice; break;
    case D3D11_UAV_DIMENSION_TEXTURE2DARRAY:
        type = VK_IMAGE_VIEW_TYPE_2D_ARRAY; mip = d.Texture2DArray.MipSlice; layer = d.Texture2DArray.FirstArraySlice; askedLayers = d.Texture2DArray.ArraySize; break;
    // Of a volume all slices are there; which of them the game named only narrows it.
    case D3D11_UAV_DIMENSION_TEXTURE3D: type = VK_IMAGE_VIEW_TYPE_3D; mip = d.Texture3D.MipSlice; break;
    default: return E_INVALIDARG;
    }
    layers = countFrom(askedLayers, layer, i.desc.layers);
    View::format = formatOf(d.Format, false);
    if (mip >= i.desc.mips || !layers || !View::format) return E_INVALIDARG;
    return look(type, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_USAGE_STORAGE_BIT, false) ? S_OK : E_INVALIDARG;
}
HRESULT Uav::QueryInterface(REFIID iid, void** out) {
    return answer<ID3D11UnorderedAccessView1, ID3D11UnorderedAccessView, ID3D11View, ID3D11DeviceChild>(this, iid, out);
}

HRESULT Rtv::create(const D3D11_RENDER_TARGET_VIEW_DESC1* given) {
    Resource* r = View::resource.get();
    auto& d = desc_;
    if (given) d = *given;
    if (!r->image()) {
        GD_LOG_SOME("drawing into a buffer");
        return E_INVALIDARG;
    }
    Image* seen = planeFor(*r->image(), d.Format);
    if (!seen) return E_INVALIDARG;
    View::resource = seen;
    Image& i = *seen;
    if (!(i.desc.bind & D3D11_BIND_RENDER_TARGET) || i.plain) return E_INVALIDARG;
    if (!given) {
        d.Format = i.desc.format;
        bool array = i.desc.layers > 1;
        if (i.desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE1D) {
            d.ViewDimension = array ? D3D11_RTV_DIMENSION_TEXTURE1DARRAY : D3D11_RTV_DIMENSION_TEXTURE1D;
            d.Texture1DArray = {0, 0, i.desc.layers};
        } else if (i.desc.dimension == D3D11_RESOURCE_DIMENSION_TEXTURE3D) {
            d.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
            d.Texture3D = {0, 0, UINT(-1)};
        } else if (i.desc.samples > 1) {
            d.ViewDimension = array ? D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY : D3D11_RTV_DIMENSION_TEXTURE2DMS;
            d.Texture2DMSArray = {0, i.desc.layers};
        } else {
            d.ViewDimension = array ? D3D11_RTV_DIMENSION_TEXTURE2DARRAY : D3D11_RTV_DIMENSION_TEXTURE2D;
            d.Texture2DArray = {0, 0, i.desc.layers, 0};
        }
    } else if (d.Format == DXGI_FORMAT_UNKNOWN) {
        d.Format = i.desc.format;
    }
    UINT askedLayers = 1, all = i.desc.layers;
    VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    switch (d.ViewDimension) {
    case D3D11_RTV_DIMENSION_TEXTURE1D: type = VK_IMAGE_VIEW_TYPE_1D; mip = d.Texture1D.MipSlice; break;
    case D3D11_RTV_DIMENSION_TEXTURE1DARRAY:
        type = VK_IMAGE_VIEW_TYPE_1D_ARRAY; mip = d.Texture1DArray.MipSlice; layer = d.Texture1DArray.FirstArraySlice; askedLayers = d.Texture1DArray.ArraySize; break;
    case D3D11_RTV_DIMENSION_TEXTURE2D: type = VK_IMAGE_VIEW_TYPE_2D; mip = d.Texture2D.MipSlice; break;
    case D3D11_RTV_DIMENSION_TEXTURE2DARRAY: mip = d.Texture2DArray.MipSlice; layer = d.Texture2DArray.FirstArraySlice; askedLayers = d.Texture2DArray.ArraySize; break;
    case D3D11_RTV_DIMENSION_TEXTURE2DMS: type = VK_IMAGE_VIEW_TYPE_2D; break;
    case D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY: layer = d.Texture2DMSArray.FirstArraySlice; askedLayers = d.Texture2DMSArray.ArraySize; break;
    case D3D11_RTV_DIMENSION_TEXTURE3D:
        // The slices of a volume are drawn into as if they were layers.
        mip = d.Texture3D.MipSlice; layer = d.Texture3D.FirstWSlice; askedLayers = d.Texture3D.WSize; all = i.extent(std::min(mip, 14u)).depth; break;
    default: return E_INVALIDARG;
    }
    layers = countFrom(askedLayers, layer, all);
    View::format = formatOf(d.Format, false);
    if (mip >= i.desc.mips || !layers || !View::format) return E_INVALIDARG;
    size = {i.extent(mip).width, i.extent(mip).height};
    return look(type, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false) ? S_OK : E_INVALIDARG;
}
HRESULT Rtv::QueryInterface(REFIID iid, void** out) {
    return answer<ID3D11RenderTargetView1, ID3D11RenderTargetView, ID3D11View, ID3D11DeviceChild>(this, iid, out);
}

HRESULT Dsv::create(const D3D11_DEPTH_STENCIL_VIEW_DESC* given) {
    Resource* r = View::resource.get();
    auto& d = desc_;
    if (given) d = *given;
    if (!r->image() || !(r->image()->desc.bind & D3D11_BIND_DEPTH_STENCIL)) return E_INVALIDARG;
    Image& i = *r->image();
    if (!given) {
        d.Format = i.desc.format;
        d.ViewDimension = i.desc.samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY : D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
        if (i.desc.samples > 1) d.Texture2DMSArray = {0, i.desc.layers};
        else d.Texture2DArray = {0, 0, i.desc.layers};
    } else if (d.Format == DXGI_FORMAT_UNKNOWN) {
        d.Format = i.desc.format;
    }
    UINT askedLayers = 1;
    VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    switch (d.ViewDimension) {
    case D3D11_DSV_DIMENSION_TEXTURE1D: type = VK_IMAGE_VIEW_TYPE_1D; mip = d.Texture1D.MipSlice; break;
    case D3D11_DSV_DIMENSION_TEXTURE1DARRAY:
        type = VK_IMAGE_VIEW_TYPE_1D_ARRAY; mip = d.Texture1DArray.MipSlice; layer = d.Texture1DArray.FirstArraySlice; askedLayers = d.Texture1DArray.ArraySize; break;
    case D3D11_DSV_DIMENSION_TEXTURE2D: type = VK_IMAGE_VIEW_TYPE_2D; mip = d.Texture2D.MipSlice; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DARRAY: mip = d.Texture2DArray.MipSlice; layer = d.Texture2DArray.FirstArraySlice; askedLayers = d.Texture2DArray.ArraySize; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMS: type = VK_IMAGE_VIEW_TYPE_2D; break;
    case D3D11_DSV_DIMENSION_TEXTURE2DMSARRAY: layer = d.Texture2DMSArray.FirstArraySlice; askedLayers = d.Texture2DMSArray.ArraySize; break;
    default: return E_INVALIDARG;
    }
    layers = countFrom(askedLayers, layer, i.desc.layers);
    View::format = i.format;
    if (mip >= i.desc.mips || !layers) return E_INVALIDARG;
    size = {i.extent(mip).width, i.extent(mip).height};
    readOnly = (d.Flags & D3D11_DSV_READ_ONLY_DEPTH) && (!(i.format.aspects & VK_IMAGE_ASPECT_STENCIL_BIT) || (d.Flags & D3D11_DSV_READ_ONLY_STENCIL));
    return look(type, i.format.aspects, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, false) ? S_OK : E_INVALIDARG;
}
HRESULT Dsv::QueryInterface(REFIID iid, void** out) { return answer<ID3D11DepthStencilView, ID3D11View, ID3D11DeviceChild>(this, iid, out); }

}  // namespace gd
