// What happens in command buffers: turning blocks into what stands in for them at upload, and remembering
// the application's compute state so that it can be put back afterwards.
#include "layer.h"

#include <sys/resource.h>

#include <algorithm>
#include <cstring>

namespace bcn {
namespace {

constexpr uint32_t kDecode[] = {
#include "decode.spv.inc"
};
constexpr uint32_t kEtc2[] = {
#include "etc2.spv.inc"
};
constexpr uint32_t kEac[] = {
#include "eac.spv.inc"
};
constexpr uint32_t kAstc[] = {
#include "astc.spv.inc"
};

constexpr VkDeviceSize kScratch = 1 << 20;
constexpr VkDeviceSize kSpare = 8 << 20;  // the most that is kept for uploads to come
constexpr uint32_t kSets = 64;            // for each piece of scratch memory
constexpr VkDeviceSize kAlign = 256;      // no driver asks more of a storage buffer offset
// The most one dispatch writes: every driver takes storage buffers of twice this.
constexpr VkDeviceSize kPiece = 64 << 20;

struct Push {
    uint32_t offset, rowStride, sliceStride, blocksX, blocksY, slices;
};

// One region to turn: blocks in a buffer, texels in an image.
struct Job {
    VkBuffer source;
    VkDeviceSize offset, rowStride, sliceStride;  // bytes
    VkImageSubresourceLayers subresource;
    VkOffset3D imageOffset;
    VkExtent3D imageExtent;
    uint32_t slices;
};

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

void destroy(Device* d, const Scratch& s) {
    if (s.descriptors) d->DestroyDescriptorPool(d->handle, s.descriptors, nullptr);
    if (s.buffer) d->DestroyBuffer(d->handle, s.buffer, nullptr);
    if (s.memory) d->FreeMemory(d->handle, s.memory, nullptr);
}

VkResult create(Device* d, VkDeviceSize size, VkMemoryPropertyFlags wanted, Scratch* out) {
    Scratch made;
    made.size = size;
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkResult res = d->CreateBuffer(d->handle, &info, nullptr, &made.buffer);
    if (res) return res;
    VkMemoryRequirements req;
    d->GetBufferMemoryRequirements(d->handle, made.buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    res = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    // the wanted types first, then, unless it has to be written from here, any other when those are full
    const bool must = wanted & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
    for (int any = 0; any < (must ? 1 : 2) && res; any++) {
        for (uint32_t i = 0; i < d->memory.memoryTypeCount && res; i++) {
            bool fits = (d->memory.memoryTypes[i].propertyFlags & wanted) == wanted;
            if (!(req.memoryTypeBits & (1u << i)) || fits == (any != 0)) continue;
            alloc.memoryTypeIndex = i;
            res = d->AllocateMemory(d->handle, &alloc, nullptr, &made.memory);
        }
    }
    if (!res) res = d->BindBufferMemory(d->handle, made.buffer, made.memory, 0);
    if (res) destroy(d, made);
    else *out = made;
    return res;
}

// Lends memory with room for [size] and for one more descriptor set.
Scratch* borrow(Device* d, CommandState* s, VkDeviceSize size) {
    if (!s->scratch.empty()) {
        Scratch& last = s->scratch.back();
        if (alignUp(last.used, kAlign) + size <= last.size && last.sets < kSets) return &last;
    }
    {
        std::lock_guard<std::mutex> guard(d->spareLock);
        for (size_t i = 0; i < d->spare.size(); i++) {
            if (d->spare[i].size < size) continue;
            s->scratch.push_back(d->spare[i]);
            d->spare.erase(d->spare.begin() + std::ptrdiff_t(i));
            return &s->scratch.back();
        }
    }
    Scratch made;
    s->error = create(d, std::max(size, kScratch), VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &made);
    if (s->error) return nullptr;
    VkDescriptorPoolSize buffers{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * kSets};
    VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    info.maxSets = kSets;
    info.poolSizeCount = 1;
    info.pPoolSizes = &buffers;
    s->error = d->CreateDescriptorPool(d->handle, &info, nullptr, &made.descriptors);
    if (s->error) {
        destroy(d, made);
        return nullptr;
    }
    s->scratch.push_back(made);
    return &s->scratch.back();
}

void giveBack(Device* d, CommandState* s) {
    if (s->scratch.empty()) return;
    std::vector<Scratch> gone;
    {
        std::lock_guard<std::mutex> guard(d->spareLock);
        for (Scratch& one : s->scratch) {
            if (one.sets) d->ResetDescriptorPool(d->handle, one.descriptors, 0);
            one.used = 0;
            one.sets = 0;
            d->spare.push_back(one);
        }
        VkDeviceSize all = 0;
        for (const Scratch& one : d->spare) all += one.size;
        size_t old = 0;
        while (all > kSpare) all -= d->spare[old++].size;
        gone.assign(d->spare.begin(), d->spare.begin() + std::ptrdiff_t(old));
        d->spare.erase(d->spare.begin(), d->spare.begin() + std::ptrdiff_t(old));
    }
    s->scratch.clear();
    for (const Scratch& one : gone) destroy(d, one);
}

bool allocateScratch(Device* d, CommandState* s, VkDeviceSize size, VkBuffer* buffer, VkDeviceSize* offset) {
    Scratch* from = borrow(d, s, size);
    if (!from) return false;
    *buffer = from->buffer;
    *offset = alignUp(from->used, kAlign);
    from->used = *offset + size;
    return true;
}

// Follows allocateScratch, which made sure that there is one left.
VkDescriptorSet allocateSet(Device* d, CommandState* s) {
    Scratch& from = s->scratch.back();
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = from.descriptors;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &d->setLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (VkResult res = d->AllocateDescriptorSets(d->handle, &info, &set)) s->error = res;
    else from.sets++;
    return set;
}

// With sRGB or without, the blocks are the same.
VkFormat plain(VkFormat f) {
    const int32_t i = f - VK_FORMAT_BC1_RGB_UNORM_BLOCK;
    const bool pair = f <= VK_FORMAT_BC3_SRGB_BLOCK || f >= VK_FORMAT_BC7_UNORM_BLOCK;
    return pair ? VkFormat(VK_FORMAT_BC1_RGB_UNORM_BLOCK + (i & ~1)) : f;
}

bool usesTables(VkFormat f, Chip chip) {
    const VkFormat to = storageFormat(plain(f), chip);
    return to == VK_FORMAT_ASTC_4x4_UNORM_BLOCK || (to >= VK_FORMAT_EAC_R11_UNORM_BLOCK && to <= VK_FORMAT_EAC_R11G11_SNORM_BLOCK);
}

VkResult makePipeline(Device* d, VkFormat f, VkPipeline* out) {
    const bool tables = usesTables(f, d->chip);
    if (tables) {
        std::call_once(d->tablesOnce, [d] {
            const std::vector<uint32_t> all = makeTables();
            void* to = nullptr;
            Scratch made;
            if (create(d, all.size() * 4, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &made)) return;
            if (d->MapMemory(d->handle, made.memory, 0, VK_WHOLE_SIZE, 0, &to)) return destroy(d, made);
            std::memcpy(to, all.data(), all.size() * 4);
            d->UnmapMemory(d->handle, made.memory);
            d->tables = made;
        });
        if (!d->tables.buffer) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    const VkFormat to = storageFormat(f, d->chip);
    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    if (to == VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK) module.codeSize = sizeof(kEtc2), module.pCode = kEtc2;
    else if (to == VK_FORMAT_ASTC_4x4_UNORM_BLOCK) module.codeSize = sizeof(kAstc), module.pCode = kAstc;
    else if (tables) module.codeSize = sizeof(kEac), module.pCode = kEac;
    else module.codeSize = sizeof(kDecode), module.pCode = kDecode;
    VkShaderModule shader;
    VkResult res = d->CreateShaderModule(d->handle, &module, nullptr, &shader);
    if (res) return res;

    // Each format has its own, so that the driver drops what it has no use for.
    const int32_t format = f - VK_FORMAT_BC1_RGB_UNORM_BLOCK;
    const VkSpecializationMapEntry entry{0, 0, sizeof(int32_t)};
    const VkSpecializationInfo specialization{1, &entry, sizeof(int32_t), &format};
    VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = shader;
    info.stage.pName = "main";
    info.stage.pSpecializationInfo = &specialization;
    info.layout = d->pipelineLayout;
    res = d->CreateComputePipelines(d->handle, VK_NULL_HANDLE, 1, &info, nullptr, out);
    d->DestroyShaderModule(d->handle, shader, nullptr);
    return res;
}

VkPipeline pipelineFor(Device* d, VkFormat f, VkResult* result) {
    f = plain(f);
    Device::Making& m = d->pipelines[f - VK_FORMAT_BC1_RGB_UNORM_BLOCK];
    std::call_once(m.once, [&] { m.result = makePipeline(d, f, &m.pipeline); });
    if (m.result) *result = m.result;
    return m.result ? VK_NULL_HANDLE : m.pipeline;
}

void barrier(Device* d, VkCommandBuffer cmd, VkPipelineStageFlags from, VkAccessFlags written,
             VkPipelineStageFlags to, VkAccessFlags read) {
    VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    memory.srcAccessMask = written;
    memory.dstAccessMask = read;
    d->CmdPipelineBarrier(cmd, from, to, 0, 1, &memory, 0, nullptr, 0, nullptr);
}

void restore(Device* d, VkCommandBuffer cmd, const CommandState* s) {
    if (s->pipeline) d->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s->pipeline);
    for (const auto& b : s->bindings)
        d->CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, b.layout, b.first, b.count, b.sets.data(),
                                 static_cast<uint32_t>(b.offsets.size()), b.offsets.data());
    for (const auto& w : s->pushed) {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstBinding = w.binding;
        write.dstArrayElement = w.element;
        write.descriptorCount = w.count;
        write.descriptorType = w.type;
        write.pImageInfo = w.images.data();
        write.pBufferInfo = w.buffers.data();
        write.pTexelBufferView = w.views.data();
        d->CmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, w.layout, w.set, 1, &write);
    }
    for (const auto& c : s->constants)
        d->CmdPushConstants(cmd, c.layout, c.stages, c.offset, static_cast<uint32_t>(c.data.size()), c.data.data());
}

// Cuts the jobs that are too large for one dispatch into single slices, and those into bands of blocks.
std::vector<Job> split(const std::vector<Job>& jobs, const Image& image, Chip chip) {
    std::vector<Job> pieces;
    for (const Job& job : jobs) {
        uint32_t blocksX = (job.imageExtent.width + 3) / 4, blocksY = (job.imageExtent.height + 3) / 4;
        VkDeviceSize row = VkDeviceSize(blocksX) * storedBytes(image.format, chip);
        if (row * blocksY * job.slices <= kPiece) {
            pieces.push_back(job);
            continue;
        }
        uint32_t rows = static_cast<uint32_t>(std::max<VkDeviceSize>(kPiece / row, 1));
        for (uint32_t z = 0; z < job.slices; z++) {
            for (uint32_t y = 0; y < blocksY; y += rows) {
                Job piece = job;
                piece.offset += z * job.sliceStride + y * job.rowStride;
                piece.slices = 1;
                piece.imageOffset.y += 4 * y;
                piece.imageExtent.height = std::min(job.imageExtent.height - 4 * y, 4 * rows);
                piece.imageExtent.depth = 1;
                if (image.type == VK_IMAGE_TYPE_3D) {
                    piece.imageOffset.z += z;
                } else {
                    piece.subresource.baseArrayLayer += z;
                    piece.subresource.layerCount = 1;
                }
                pieces.push_back(piece);
            }
        }
    }
    return pieces;
}

// Turns every job into scratch memory with the compute shader, then copies from there into the image.
void turn(Device* d, CommandState* s, VkCommandBuffer cmd, const Image& image, VkImage target,
            VkImageLayout layout, const std::vector<Job>& jobs) {
    if (jobs.empty()) return;
    const VkPipeline pipeline = pipelineFor(d, image.format, &s->error);
    if (!pipeline) return;
    const bool tables = usesTables(image.format, d->chip);
    // chains with whatever barrier made the source readable to transfers
    barrier(d, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    d->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);

    std::vector<std::pair<VkBuffer, VkBufferImageCopy>> copies;
    for (const Job& job : split(jobs, image, d->chip)) {
        uint32_t blocksX = (job.imageExtent.width + 3) / 4, blocksY = (job.imageExtent.height + 3) / 4;
        VkDeviceSize size = VkDeviceSize(blocksX) * blocksY * storedBytes(image.format, d->chip) * job.slices;
        VkBuffer scratch;
        VkDeviceSize scratchOffset;
        if (!allocateScratch(d, s, size, &scratch, &scratchOffset)) break;
        VkDescriptorSet set = allocateSet(d, s);
        if (!set) break;

        VkDeviceSize start = job.offset / kAlign * kAlign;
        VkDeviceSize end = job.offset + (job.slices - 1) * job.sliceStride + (blocksY - 1) * job.rowStride +
                           VkDeviceSize(blocksX) * blockBytes(image.format);
        VkDescriptorBufferInfo buffers[3] = {
            {job.source, start, end - start}, {scratch, scratchOffset, size}, {d->tables.buffer, 0, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.descriptorCount = tables ? 3 : 2;  // one binding after another
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = buffers;
        d->UpdateDescriptorSets(d->handle, 1, &write, 0, nullptr);

        Push push{static_cast<uint32_t>((job.offset - start) / 4), static_cast<uint32_t>(job.rowStride / 4),
                  static_cast<uint32_t>(job.sliceStride / 4), blocksX, blocksY, job.slices};
        d->CmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, d->pipelineLayout, 0, 1, &set, 0, nullptr);
        d->CmdPushConstants(cmd, d->pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
        d->CmdDispatch(cmd, (blocksX + 7) / 8, (blocksY + 7) / 8, job.slices);

        VkBufferImageCopy copy{};
        copy.bufferOffset = scratchOffset;
        copy.bufferRowLength = blocksX * 4;
        copy.bufferImageHeight = blocksY * 4;
        copy.imageSubresource = job.subresource;
        copy.imageOffset = job.imageOffset;
        copy.imageExtent = job.imageExtent;
        copies.emplace_back(scratch, copy);
    }

    barrier(d, cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT);
    for (const auto& [buffer, copy] : copies) d->CmdCopyBufferToImage(cmd, buffer, target, layout, 1, &copy);
    restore(d, cmd, s);
}

uint32_t layerCount(const Image& image, const VkImageSubresourceLayers& sub) {
    return sub.layerCount == VK_REMAINING_ARRAY_LAYERS ? image.layers - sub.baseArrayLayer : sub.layerCount;
}

CommandState* state(Device* d, VkCommandBuffer cmd) { return d->commands.find(cmd); }

template <class Region>
void bufferToImage(Device* d, VkCommandBuffer cmd, VkBuffer buffer, const Image& image, VkImage target,
                   VkImageLayout layout, uint32_t count, const Region* regions) {
    CommandState* s = state(d, cmd);
    if (!s) return;
    std::vector<Job> jobs;
    for (uint32_t i = 0; i < count; i++) {
        const Region& r = regions[i];
        uint32_t rowLength = r.bufferRowLength ? r.bufferRowLength : r.imageExtent.width;
        uint32_t height = r.bufferImageHeight ? r.bufferImageHeight : r.imageExtent.height;
        VkDeviceSize row = VkDeviceSize((rowLength + 3) / 4) * blockBytes(image.format);
        jobs.push_back({buffer, r.bufferOffset, row, row * ((height + 3) / 4), r.imageSubresource, r.imageOffset,
                        r.imageExtent, layerCount(image, r.imageSubresource) * r.imageExtent.depth});
    }
    turn(d, s, cmd, image, target, layout, jobs);
}

VKAPI_ATTR void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer cmd, VkBuffer buffer, VkImage target,
                                                VkImageLayout layout, uint32_t count,
                                                const VkBufferImageCopy* regions) {
    Device* d = findDevice(cmd);
    const Image* image = d->emulate ? d->images.find(target) : nullptr;
    if (!image) return d->CmdCopyBufferToImage(cmd, buffer, target, layout, count, regions);
    bufferToImage(d, cmd, buffer, *image, target, layout, count, regions);
}

VKAPI_ATTR void VKAPI_CALL CmdCopyBufferToImage2(VkCommandBuffer cmd, const VkCopyBufferToImageInfo2* info) {
    Device* d = findDevice(cmd);
    const Image* image = d->emulate ? d->images.find(info->dstImage) : nullptr;
    if (!image) return d->CmdCopyBufferToImage2(cmd, info);
    bufferToImage(d, cmd, info->srcBuffer, *image, info->dstImage, info->dstImageLayout, info->regionCount,
                  info->pRegions);
}

// Reading a BC image back cannot be done: the blocks are gone. The destination gets zeros.
template <class Region>
void zeroBuffer(Device* d, VkCommandBuffer cmd, const Image& image, VkBuffer buffer, uint32_t count,
                const Region* regions) {
    for (uint32_t i = 0; i < count; i++) {
        const Region& r = regions[i];
        uint32_t rowLength = r.bufferRowLength ? r.bufferRowLength : r.imageExtent.width;
        uint32_t height = r.bufferImageHeight ? r.bufferImageHeight : r.imageExtent.height;
        VkDeviceSize row = VkDeviceSize((rowLength + 3) / 4) * blockBytes(image.format);
        VkDeviceSize slice = row * ((height + 3) / 4);
        VkDeviceSize bytes = VkDeviceSize((r.imageExtent.width + 3) / 4) * blockBytes(image.format);
        uint32_t slices = layerCount(image, r.imageSubresource) * r.imageExtent.depth;
        for (uint32_t z = 0; z < slices; z++)
            for (uint32_t y = 0; y < (r.imageExtent.height + 3) / 4; y++)
                d->CmdFillBuffer(cmd, buffer, r.bufferOffset + z * slice + y * row, bytes, 0);
    }
}

VKAPI_ATTR void VKAPI_CALL CmdCopyImageToBuffer(VkCommandBuffer cmd, VkImage source, VkImageLayout layout,
                                                VkBuffer buffer, uint32_t count, const VkBufferImageCopy* regions) {
    Device* d = findDevice(cmd);
    const Image* image = d->emulate ? d->images.find(source) : nullptr;
    if (!image) return d->CmdCopyImageToBuffer(cmd, source, layout, buffer, count, regions);
    zeroBuffer(d, cmd, *image, buffer, count, regions);
}

VKAPI_ATTR void VKAPI_CALL CmdCopyImageToBuffer2(VkCommandBuffer cmd, const VkCopyImageToBufferInfo2* info) {
    Device* d = findDevice(cmd);
    const Image* image = d->emulate ? d->images.find(info->srcImage) : nullptr;
    if (!image) return d->CmdCopyImageToBuffer2(cmd, info);
    zeroBuffer(d, cmd, *image, info->dstBuffer, info->regionCount, info->pRegions);
}

bool sameBlocks(VkFormat a, VkFormat b) {
    auto family = [](VkFormat f) { return f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK ? VK_FORMAT_BC1_RGB_UNORM_BLOCK : plain(f); };
    return family(a) == family(b);
}

// Handles an image copy that involves an emulated image; false when it is a plain copy.
template <class Region>
bool imageToImage(Device* d, VkCommandBuffer cmd, VkImage source, VkImageLayout sourceLayout, VkImage target,
                  VkImageLayout targetLayout, uint32_t count, const Region* regions) {
    const Image *src = d->images.find(source), *to = d->images.find(target);
    // between images of the same blocks what stands in for them is copied as it is
    if (!src == !to && (!to || sameBlocks(src->format, to->format))) return false;
    // the blocks cannot be had back, so such a copy does nothing
    if (src) return true;
    const Image& dst = *to;

    // from an uncompressed image that holds one block in each texel: through a buffer, then turned
    CommandState* s = state(d, cmd);
    if (!s) return true;
    std::vector<Job> jobs;
    std::vector<std::pair<VkBuffer, VkBufferImageCopy>> copies;
    for (uint32_t i = 0; i < count; i++) {
        const Region& r = regions[i];
        uint32_t layers = r.srcSubresource.layerCount == VK_REMAINING_ARRAY_LAYERS
                              ? layerCount(dst, r.dstSubresource) : r.srcSubresource.layerCount;
        uint32_t slices = layers * r.extent.depth;
        VkDeviceSize row = VkDeviceSize(r.extent.width) * blockBytes(dst.format);
        VkDeviceSize slice = row * r.extent.height;
        VkBuffer scratch;
        VkDeviceSize offset;
        if (!allocateScratch(d, s, slice * slices, &scratch, &offset)) return true;

        VkBufferImageCopy copy{};
        copy.bufferOffset = offset;
        copy.imageSubresource = r.srcSubresource;
        copy.imageOffset = r.srcOffset;
        copy.imageExtent = r.extent;
        copies.emplace_back(scratch, copy);

        uint32_t mip = r.dstSubresource.mipLevel;
        VkExtent3D extent = {
            std::min(r.extent.width * 4, std::max(dst.extent.width >> mip, 1u) - r.dstOffset.x),
            std::min(r.extent.height * 4, std::max(dst.extent.height >> mip, 1u) - r.dstOffset.y),
            dst.type == VK_IMAGE_TYPE_3D ? slices : 1};
        jobs.push_back({scratch, offset, row, slice, r.dstSubresource, r.dstOffset, extent, slices});
    }
    for (const auto& [buffer, copy] : copies)
        d->CmdCopyImageToBuffer(cmd, source, sourceLayout, buffer, 1, &copy);
    turn(d, s, cmd, dst, target, targetLayout, jobs);
    return true;
}

VKAPI_ATTR void VKAPI_CALL CmdCopyImage(VkCommandBuffer cmd, VkImage source, VkImageLayout sourceLayout,
                                        VkImage target, VkImageLayout targetLayout, uint32_t count,
                                        const VkImageCopy* regions) {
    Device* d = findDevice(cmd);
    if (!d->emulate || !imageToImage(d, cmd, source, sourceLayout, target, targetLayout, count, regions))
        d->CmdCopyImage(cmd, source, sourceLayout, target, targetLayout, count, regions);
}

VKAPI_ATTR void VKAPI_CALL CmdCopyImage2(VkCommandBuffer cmd, const VkCopyImageInfo2* info) {
    Device* d = findDevice(cmd);
    if (!d->emulate || !imageToImage(d, cmd, info->srcImage, info->srcImageLayout, info->dstImage,
                                     info->dstImageLayout, info->regionCount, info->pRegions))
        d->CmdCopyImage2(cmd, info);
}

// Command buffer lifetime

void forgetBindings(CommandState* s) {
    s->pipeline = VK_NULL_HANDLE;
    s->bindings.clear();
    s->pushed.clear();
    s->constants.clear();
}

// Ready for new recording.
void reset(Device* d, CommandState* s) {
    giveBack(d, s);
    s->error = VK_SUCCESS;
    forgetBindings(s);
}

void forget(Device* d, VkCommandBuffer cmd) {
    CommandState* s = state(d, cmd);
    if (!s) return;
    reset(d, s);
    d->commands.remove(cmd);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateCommandPool(VkDevice device, const VkCommandPoolCreateInfo* info,
                                                 const VkAllocationCallbacks* allocator, VkCommandPool* pool) {
    Device* d = findDevice(device);
    VkResult res = d->CreateCommandPool(device, info, allocator, pool);
    if (!res && d->emulate) d->pools.add(*pool, [](std::vector<VkCommandBuffer>& all) { all.clear(); });
    return res;
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info,
                                                      VkCommandBuffer* buffers) {
    Device* d = findDevice(device);
    VkResult res = d->AllocateCommandBuffers(device, info, buffers);
    if (res || !d->emulate) return res;
    std::vector<VkCommandBuffer>* all = d->pools.find(info->commandPool);
    for (uint32_t i = 0; i < info->commandBufferCount; i++) {
        d->commands.add(buffers[i], [](CommandState&) {});
        if (all) all->push_back(buffers[i]);
    }
    return res;
}

VKAPI_ATTR void VKAPI_CALL FreeCommandBuffers(VkDevice device, VkCommandPool pool, uint32_t count,
                                              const VkCommandBuffer* buffers) {
    Device* d = findDevice(device);
    if (d->emulate) {
        std::vector<VkCommandBuffer>* all = d->pools.find(pool);
        for (uint32_t i = 0; i < count; i++) {
            if (!buffers[i]) continue;
            forget(d, buffers[i]);
            if (all) all->erase(std::remove(all->begin(), all->end(), buffers[i]), all->end());
        }
    }
    d->FreeCommandBuffers(device, pool, count, buffers);
}

VKAPI_ATTR void VKAPI_CALL DestroyCommandPool(VkDevice device, VkCommandPool pool,
                                              const VkAllocationCallbacks* allocator) {
    Device* d = findDevice(device);
    if (std::vector<VkCommandBuffer>* all = d->emulate ? d->pools.find(pool) : nullptr) {
        for (VkCommandBuffer cmd : *all) forget(d, cmd);
        d->pools.remove(pool);
    }
    d->DestroyCommandPool(device, pool, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL ResetCommandPool(VkDevice device, VkCommandPool pool, VkCommandPoolResetFlags flags) {
    Device* d = findDevice(device);
    if (std::vector<VkCommandBuffer>* all = d->emulate ? d->pools.find(pool) : nullptr)
        for (VkCommandBuffer cmd : *all) reset(d, state(d, cmd));
    return d->ResetCommandPool(device, pool, flags);
}

VKAPI_ATTR VkResult VKAPI_CALL ResetCommandBuffer(VkCommandBuffer cmd, VkCommandBufferResetFlags flags) {
    Device* d = findDevice(cmd);
    if (CommandState* s = d->emulate ? state(d, cmd) : nullptr) reset(d, s);
    return d->ResetCommandBuffer(cmd, flags);
}

VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info) {
    Device* d = findDevice(cmd);
    if (CommandState* s = d->emulate ? state(d, cmd) : nullptr) reset(d, s);
    return d->BeginCommandBuffer(cmd, info);
}

VKAPI_ATTR VkResult VKAPI_CALL EndCommandBuffer(VkCommandBuffer cmd) {
    Device* d = findDevice(cmd);
    VkResult res = d->EndCommandBuffer(cmd);
    CommandState* s = d->emulate ? state(d, cmd) : nullptr;
    // an upload that found no memory has nowhere else to report it
    return !res && s ? s->error : res;
}

VKAPI_ATTR void VKAPI_CALL CmdExecuteCommands(VkCommandBuffer cmd, uint32_t count, const VkCommandBuffer* buffers) {
    Device* d = findDevice(cmd);
    d->CmdExecuteCommands(cmd, count, buffers);
    if (CommandState* s = d->emulate ? state(d, cmd) : nullptr) forgetBindings(s);
}

// Tracking the application's compute state

VKAPI_ATTR void VKAPI_CALL CmdBindPipeline(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    Device* d = findDevice(cmd);
    d->CmdBindPipeline(cmd, point, pipeline);
    if (point != VK_PIPELINE_BIND_POINT_COMPUTE || !d->emulate) return;
    if (CommandState* s = state(d, cmd)) s->pipeline = pipeline;
}

void trackSets(CommandState* s, VkPipelineLayout layout, uint32_t first, uint32_t count, const VkDescriptorSet* sets,
               uint32_t offsetCount, const uint32_t* offsets) {
    // what this call covers entirely need not be bound again
    s->bindings.drop([&](const CommandState::Binding& b) { return b.first >= first && b.first + b.count <= first + count; });
    s->pushed.drop([&](const CommandState::Write& w) { return w.set >= first && w.set < first + count; });
    CommandState::Binding& b = s->bindings.add();
    b.layout = layout;
    b.first = first;
    b.count = count;
    b.sets.assign(sets, sets + count);
    b.offsets.assign(offsets, offsets + offsetCount);
}

VKAPI_ATTR void VKAPI_CALL CmdBindDescriptorSets(VkCommandBuffer cmd, VkPipelineBindPoint point,
                                                 VkPipelineLayout layout, uint32_t first, uint32_t count,
                                                 const VkDescriptorSet* sets, uint32_t offsetCount,
                                                 const uint32_t* offsets) {
    Device* d = findDevice(cmd);
    d->CmdBindDescriptorSets(cmd, point, layout, first, count, sets, offsetCount, offsets);
    if (point != VK_PIPELINE_BIND_POINT_COMPUTE || !d->emulate) return;
    if (CommandState* s = state(d, cmd)) trackSets(s, layout, first, count, sets, offsetCount, offsets);
}

VKAPI_ATTR void VKAPI_CALL CmdBindDescriptorSets2(VkCommandBuffer cmd, const VkBindDescriptorSetsInfoKHR* info) {
    Device* d = findDevice(cmd);
    d->CmdBindDescriptorSets2(cmd, info);
    if (!(info->stageFlags & VK_SHADER_STAGE_COMPUTE_BIT) || !info->layout || !d->emulate) return;
    if (CommandState* s = state(d, cmd))
        trackSets(s, info->layout, info->firstSet, info->descriptorSetCount, info->pDescriptorSets,
                  info->dynamicOffsetCount, info->pDynamicOffsets);
}

void trackWrite(CommandState* s, VkPipelineLayout layout, uint32_t set, const VkWriteDescriptorSet& w) {
    enum { Images, Views, Buffers } kind;
    switch (w.descriptorType) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT: kind = Images; break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER: kind = Views; break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER: kind = Buffers; break;
    default: return;  // nothing else is pushed by what runs here
    }
    s->pushed.drop([&](const CommandState::Write& old) {
        return old.set == set && old.binding == w.dstBinding && old.element == w.dstArrayElement && old.count <= w.descriptorCount;
    });
    CommandState::Write& copy = s->pushed.add();
    copy.layout = layout;
    copy.set = set;
    copy.binding = w.dstBinding;
    copy.element = w.dstArrayElement;
    copy.count = w.descriptorCount;
    copy.type = w.descriptorType;
    copy.images.clear();
    copy.views.clear();
    copy.buffers.clear();
    if (kind == Images) copy.images.assign(w.pImageInfo, w.pImageInfo + w.descriptorCount);
    if (kind == Views) copy.views.assign(w.pTexelBufferView, w.pTexelBufferView + w.descriptorCount);
    if (kind == Buffers) copy.buffers.assign(w.pBufferInfo, w.pBufferInfo + w.descriptorCount);
}

void trackPush(CommandState* s, VkPipelineLayout layout, uint32_t set, uint32_t count,
               const VkWriteDescriptorSet* writes) {
    for (uint32_t i = 0; i < count; i++) trackWrite(s, layout, set, writes[i]);
}

VKAPI_ATTR void VKAPI_CALL CmdPushDescriptorSet(VkCommandBuffer cmd, VkPipelineBindPoint point,
                                                VkPipelineLayout layout, uint32_t set, uint32_t count,
                                                const VkWriteDescriptorSet* writes) {
    Device* d = findDevice(cmd);
    d->CmdPushDescriptorSet(cmd, point, layout, set, count, writes);
    if (point != VK_PIPELINE_BIND_POINT_COMPUTE || !d->emulate) return;
    if (CommandState* s = state(d, cmd)) trackPush(s, layout, set, count, writes);
}

VKAPI_ATTR void VKAPI_CALL CmdPushDescriptorSet2(VkCommandBuffer cmd, const VkPushDescriptorSetInfoKHR* info) {
    Device* d = findDevice(cmd);
    d->CmdPushDescriptorSet2(cmd, info);
    if (!(info->stageFlags & VK_SHADER_STAGE_COMPUTE_BIT) || !info->layout || !d->emulate) return;
    if (CommandState* s = state(d, cmd))
        trackPush(s, info->layout, info->set, info->descriptorWriteCount, info->pDescriptorWrites);
}

// A push through a template, turned into the writes it stands for.
void trackTemplate(Device* d, VkCommandBuffer cmd, VkDescriptorUpdateTemplate handle, VkPipelineLayout layout,
                   uint32_t set, const void* data) {
    CommandState* s = state(d, cmd);
    if (!s) return;
    const std::vector<VkDescriptorUpdateTemplateEntry>* entries = d->templates.find(handle);
    if (!entries) return;  // a graphics template
    for (const auto& e : *entries) {
        for (uint32_t i = 0; i < e.descriptorCount; i++) {
            const char* at = static_cast<const char*>(data) + e.offset + i * e.stride;
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstBinding = e.dstBinding;
            write.dstArrayElement = e.dstArrayElement + i;
            write.descriptorCount = 1;
            write.descriptorType = e.descriptorType;
            write.pImageInfo = reinterpret_cast<const VkDescriptorImageInfo*>(at);
            write.pBufferInfo = reinterpret_cast<const VkDescriptorBufferInfo*>(at);
            write.pTexelBufferView = reinterpret_cast<const VkBufferView*>(at);
            trackWrite(s, layout, set, write);
        }
    }
}

VKAPI_ATTR void VKAPI_CALL CmdPushDescriptorSetWithTemplate(VkCommandBuffer cmd, VkDescriptorUpdateTemplate update,
                                                            VkPipelineLayout layout, uint32_t set, const void* data) {
    Device* d = findDevice(cmd);
    d->CmdPushDescriptorSetWithTemplate(cmd, update, layout, set, data);
    if (d->emulate) trackTemplate(d, cmd, update, layout, set, data);
}

VKAPI_ATTR void VKAPI_CALL CmdPushDescriptorSetWithTemplate2(VkCommandBuffer cmd,
                                                             const VkPushDescriptorSetWithTemplateInfoKHR* info) {
    Device* d = findDevice(cmd);
    d->CmdPushDescriptorSetWithTemplate2(cmd, info);
    if (d->emulate && info->layout)
        trackTemplate(d, cmd, info->descriptorUpdateTemplate, info->layout, info->set, info->pData);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDescriptorUpdateTemplate(VkDevice device,
                                                              const VkDescriptorUpdateTemplateCreateInfo* info,
                                                              const VkAllocationCallbacks* allocator,
                                                              VkDescriptorUpdateTemplate* update) {
    Device* d = findDevice(device);
    VkResult res = d->CreateDescriptorUpdateTemplate(device, info, allocator, update);
    if (res || !d->emulate || info->templateType != VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR ||
        info->pipelineBindPoint != VK_PIPELINE_BIND_POINT_COMPUTE)
        return res;
    d->templates.add(*update, [&](std::vector<VkDescriptorUpdateTemplateEntry>& entries) {
        entries.assign(info->pDescriptorUpdateEntries, info->pDescriptorUpdateEntries + info->descriptorUpdateEntryCount);
    });
    return res;
}

VKAPI_ATTR void VKAPI_CALL DestroyDescriptorUpdateTemplate(VkDevice device, VkDescriptorUpdateTemplate update,
                                                           const VkAllocationCallbacks* allocator) {
    Device* d = findDevice(device);
    if (d->emulate) d->templates.remove(update);
    d->DestroyDescriptorUpdateTemplate(device, update, allocator);
}

void trackConstants(CommandState* s, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset,
                    uint32_t size, const void* data) {
    s->constants.drop([&](const CommandState::Constants& c) {
        return c.stages == stages && c.offset >= offset && c.offset + c.data.size() <= offset + size;
    });
    CommandState::Constants& c = s->constants.add();
    c.layout = layout;
    c.stages = stages;
    c.offset = offset;
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    c.data.assign(bytes, bytes + size);
}

VKAPI_ATTR void VKAPI_CALL CmdPushConstants(VkCommandBuffer cmd, VkPipelineLayout layout, VkShaderStageFlags stages,
                                            uint32_t offset, uint32_t size, const void* data) {
    Device* d = findDevice(cmd);
    d->CmdPushConstants(cmd, layout, stages, offset, size, data);
    if (!d->emulate) return;
    if (CommandState* s = state(d, cmd)) trackConstants(s, layout, stages, offset, size, data);
}

VKAPI_ATTR void VKAPI_CALL CmdPushConstants2(VkCommandBuffer cmd, const VkPushConstantsInfoKHR* info) {
    Device* d = findDevice(cmd);
    d->CmdPushConstants2(cmd, info);
    if (!d->emulate || !info->layout) return;
    if (CommandState* s = state(d, cmd))
        trackConstants(s, info->layout, info->stageFlags, info->offset, info->size, info->pValues);
}

}  // namespace

VkResult createDecoder(Device* d) {
    VkDescriptorSetLayoutBinding bindings[3] = {};
    for (uint32_t i = 0; i < 3; i++)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = 3;
    set.pBindings = bindings;
    VkResult res = d->CreateDescriptorSetLayout(d->handle, &set, nullptr, &d->setLayout);
    if (res) return res;

    VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount = 1;
    layout.pSetLayouts = &d->setLayout;
    layout.pushConstantRangeCount = 1;
    layout.pPushConstantRanges = &range;
    res = d->CreatePipelineLayout(d->handle, &layout, nullptr, &d->pipelineLayout);
    if (res) return res;

    // What nearly every game needs is made while it is still starting; the rest when somebody asks for it.
    d->ahead = std::thread([d] {
        setpriority(PRIO_PROCESS, 0, 10);  // of this thread alone
        VkResult ignored;
        for (VkFormat f : {VK_FORMAT_BC7_UNORM_BLOCK, VK_FORMAT_BC1_RGBA_UNORM_BLOCK, VK_FORMAT_BC3_UNORM_BLOCK,
                           VK_FORMAT_BC5_UNORM_BLOCK, VK_FORMAT_BC4_UNORM_BLOCK, VK_FORMAT_BC6H_UFLOAT_BLOCK})
            if (!d->leaving) pipelineFor(d, f, &ignored);
    });
    return VK_SUCCESS;
}

void destroyDecoder(Device* d) {
    d->leaving = true;
    if (d->ahead.joinable()) d->ahead.join();
    for (const Scratch& one : d->spare) destroy(d, one);
    destroy(d, d->tables);
    for (const auto& m : d->pipelines)
        if (m.pipeline) d->DestroyPipeline(d->handle, m.pipeline, nullptr);
    if (d->pipelineLayout) d->DestroyPipelineLayout(d->handle, d->pipelineLayout, nullptr);
    if (d->setLayout) d->DestroyDescriptorSetLayout(d->handle, d->setLayout, nullptr);
}

PFN_vkVoidFunction commandHook(const char* name) {
#define HOOK(fn) {"vk" #fn, reinterpret_cast<PFN_vkVoidFunction>(fn)}
#define ALIAS(fn, suffix) {"vk" #fn #suffix, reinterpret_cast<PFN_vkVoidFunction>(fn)}
    static const std::unordered_map<std::string_view, PFN_vkVoidFunction> hooks = {
        HOOK(CreateCommandPool), HOOK(AllocateCommandBuffers), HOOK(FreeCommandBuffers), HOOK(DestroyCommandPool), HOOK(ResetCommandPool),
        HOOK(ResetCommandBuffer), HOOK(BeginCommandBuffer), HOOK(EndCommandBuffer), HOOK(CmdExecuteCommands),
        HOOK(CmdCopyBufferToImage), HOOK(CmdCopyBufferToImage2), ALIAS(CmdCopyBufferToImage2, KHR),
        HOOK(CmdCopyImage), HOOK(CmdCopyImage2), ALIAS(CmdCopyImage2, KHR),
        HOOK(CmdCopyImageToBuffer), HOOK(CmdCopyImageToBuffer2), ALIAS(CmdCopyImageToBuffer2, KHR),
        HOOK(CmdBindPipeline), HOOK(CmdBindDescriptorSets), HOOK(CmdBindDescriptorSets2),
        ALIAS(CmdBindDescriptorSets2, KHR), HOOK(CmdPushDescriptorSet), ALIAS(CmdPushDescriptorSet, KHR),
        HOOK(CmdPushDescriptorSet2), ALIAS(CmdPushDescriptorSet2, KHR), HOOK(CmdPushDescriptorSetWithTemplate),
        ALIAS(CmdPushDescriptorSetWithTemplate, KHR), HOOK(CmdPushDescriptorSetWithTemplate2),
        ALIAS(CmdPushDescriptorSetWithTemplate2, KHR), HOOK(CreateDescriptorUpdateTemplate),
        ALIAS(CreateDescriptorUpdateTemplate, KHR), HOOK(DestroyDescriptorUpdateTemplate),
        ALIAS(DestroyDescriptorUpdateTemplate, KHR), HOOK(CmdPushConstants), HOOK(CmdPushConstants2),
        ALIAS(CmdPushConstants2, KHR),
    };
#undef HOOK
#undef ALIAS
    auto it = hooks.find(name);
    return it == hooks.end() ? nullptr : it->second;
}

}  // namespace bcn
