// What happens in command buffers: decoding at upload, and remembering the application's compute
// state so that it can be put back afterwards.
#include "layer.h"

#include <algorithm>
#include <cstring>

namespace bcn {
namespace {

const uint32_t kShader[] = {
#include "decode.spv.inc"
};

constexpr VkDeviceSize kChunkSize = 4 << 20;
constexpr uint32_t kSetsPerPool = 64;
constexpr VkDeviceSize kAlign = 256;  // no driver asks more of a storage buffer offset
// The most one dispatch writes: every driver takes storage buffers of twice this.
constexpr VkDeviceSize kPiece = 64 << 20;

struct Push {
    uint32_t offset, rowStride, sliceStride, blocksX, blocksY, slices;
};

// One region to decode: blocks in a buffer, texels in an image.
struct Job {
    VkBuffer source;
    VkDeviceSize offset, rowStride, sliceStride;  // bytes
    VkImageSubresourceLayers subresource;
    VkOffset3D imageOffset;
    VkExtent3D imageExtent;
    uint32_t slices;
};

VkDeviceSize alignUp(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

VkResult createScratch(Device* d, VkDeviceSize size, CommandState::Chunk* chunk) {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                 VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkResult res = d->CreateBuffer(d->handle, &info, nullptr, &chunk->buffer);
    if (res) return res;
    VkMemoryRequirements req;
    d->GetBufferMemoryRequirements(d->handle, chunk->buffer, &req);
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc.allocationSize = req.size;
    res = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    // device-local types first, any other when those are full
    for (int any = 0; any < 2 && res; any++) {
        for (uint32_t i = 0; i < d->memory.memoryTypeCount && res; i++) {
            bool local = d->memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            if (!(req.memoryTypeBits & (1u << i)) || local == (any != 0)) continue;
            alloc.memoryTypeIndex = i;
            res = d->AllocateMemory(d->handle, &alloc, nullptr, &chunk->memory);
        }
    }
    if (!res) {
        res = d->BindBufferMemory(d->handle, chunk->buffer, chunk->memory, 0);
        if (res) d->FreeMemory(d->handle, chunk->memory, nullptr);
    }
    if (res) d->DestroyBuffer(d->handle, chunk->buffer, nullptr);
    chunk->size = size;
    return res;
}

void destroyScratch(Device* d, const CommandState::Chunk& chunk) {
    d->DestroyBuffer(d->handle, chunk.buffer, nullptr);
    d->FreeMemory(d->handle, chunk.memory, nullptr);
}

bool allocateScratch(Device* d, CommandState* s, VkDeviceSize size, VkBuffer* buffer, VkDeviceSize* offset) {
    for (; s->chunk < s->chunks.size(); s->chunk++, s->used = 0) {
        VkDeviceSize at = alignUp(s->used, kAlign);
        if (at + size > s->chunks[s->chunk].size) continue;
        *buffer = s->chunks[s->chunk].buffer;
        *offset = at;
        s->used = at + size;
        return true;
    }
    CommandState::Chunk chunk;
    if (VkResult res = createScratch(d, std::max(size, kChunkSize), &chunk)) {
        s->error = res;
        return false;
    }
    s->chunks.push_back(chunk);
    s->chunk = s->chunks.size() - 1;
    s->used = size;
    *buffer = chunk.buffer;
    *offset = 0;
    return true;
}

VkDescriptorSet allocateSet(Device* d, CommandState* s) {
    uint32_t pool = s->sets / kSetsPerPool;
    if (pool == s->descriptorPools.size()) {
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kSetsPerPool};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = kSetsPerPool;
        info.poolSizeCount = 1;
        info.pPoolSizes = &size;
        VkDescriptorPool created;
        if (VkResult res = d->CreateDescriptorPool(d->handle, &info, nullptr, &created)) {
            s->error = res;
            return VK_NULL_HANDLE;
        }
        s->descriptorPools.push_back(created);
    }
    VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    info.descriptorPool = s->descriptorPools[pool];
    info.descriptorSetCount = 1;
    info.pSetLayouts = &d->setLayout;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (VkResult res = d->AllocateDescriptorSets(d->handle, &info, &set)) s->error = res;
    else s->sets++;
    return set;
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
    for (const auto& [set, pushed] : s->pushed) {
        std::vector<VkWriteDescriptorSet> writes;
        for (const auto& w : pushed.writes) {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstBinding = w.binding;
            write.dstArrayElement = w.element;
            write.descriptorCount = w.count;
            write.descriptorType = w.type;
            write.pImageInfo = w.images.data();
            write.pBufferInfo = w.buffers.data();
            write.pTexelBufferView = w.views.data();
            writes.push_back(write);
        }
        d->CmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pushed.layout, set,
                                static_cast<uint32_t>(writes.size()), writes.data());
    }
    for (const auto& c : s->constants)
        d->CmdPushConstants(cmd, c.layout, c.stages, c.offset, static_cast<uint32_t>(c.data.size()), c.data.data());
}

// Cuts the jobs that are too large for one dispatch into single slices, and those into bands of blocks.
std::vector<Job> split(const std::vector<Job>& jobs, const Image& image) {
    std::vector<Job> pieces;
    for (const Job& job : jobs) {
        uint32_t blocksX = (job.imageExtent.width + 3) / 4, blocksY = (job.imageExtent.height + 3) / 4;
        VkDeviceSize row = VkDeviceSize(blocksX) * 16 * texelBytes(image.format);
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

// Decodes every job into scratch memory with the compute shader, then copies from there into the image.
void decode(Device* d, CommandState* s, VkCommandBuffer cmd, const Image& image, VkImage target,
            VkImageLayout layout, const std::vector<Job>& jobs) {
    if (jobs.empty()) return;
    // chains with whatever barrier made the source readable to transfers
    barrier(d, cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_HOST_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT);
    d->CmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                       d->pipelines[image.format - VK_FORMAT_BC1_RGB_UNORM_BLOCK]);

    std::vector<std::pair<VkBuffer, VkBufferImageCopy>> copies;
    for (const Job& job : split(jobs, image)) {
        uint32_t blocksX = (job.imageExtent.width + 3) / 4, blocksY = (job.imageExtent.height + 3) / 4;
        VkDeviceSize size = VkDeviceSize(blocksX) * blocksY * 16 * texelBytes(image.format) * job.slices;
        VkBuffer scratch;
        VkDeviceSize scratchOffset;
        if (!allocateScratch(d, s, size, &scratch, &scratchOffset)) break;
        VkDescriptorSet set = allocateSet(d, s);
        if (!set) break;

        VkDeviceSize start = job.offset / kAlign * kAlign;
        VkDeviceSize end = job.offset + (job.slices - 1) * job.sliceStride + (blocksY - 1) * job.rowStride +
                           VkDeviceSize(blocksX) * blockBytes(image.format);
        VkDescriptorBufferInfo buffers[2] = {{job.source, start, end - start}, {scratch, scratchOffset, size}};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set;
        write.descriptorCount = 2;  // bindings 0 and 1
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

CommandState* state(Device* d, VkCommandBuffer cmd) {
    std::lock_guard<std::mutex> guard(d->lock);
    auto it = d->commands.find(cmd);
    return it == d->commands.end() ? nullptr : it->second.get();
}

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
    decode(d, s, cmd, image, target, layout, jobs);
}

VKAPI_ATTR void VKAPI_CALL CmdCopyBufferToImage(VkCommandBuffer cmd, VkBuffer buffer, VkImage target,
                                                VkImageLayout layout, uint32_t count,
                                                const VkBufferImageCopy* regions) {
    Device* d = findDevice(cmd);
    Image image;
    if (!d->emulate || !d->findImage(target, &image))
        return d->CmdCopyBufferToImage(cmd, buffer, target, layout, count, regions);
    bufferToImage(d, cmd, buffer, image, target, layout, count, regions);
}

VKAPI_ATTR void VKAPI_CALL CmdCopyBufferToImage2(VkCommandBuffer cmd, const VkCopyBufferToImageInfo2* info) {
    Device* d = findDevice(cmd);
    Image image;
    if (!d->emulate || !d->findImage(info->dstImage, &image)) return d->CmdCopyBufferToImage2(cmd, info);
    bufferToImage(d, cmd, info->srcBuffer, image, info->dstImage, info->dstImageLayout, info->regionCount,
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
    Image image;
    if (!d->emulate || !d->findImage(source, &image))
        return d->CmdCopyImageToBuffer(cmd, source, layout, buffer, count, regions);
    zeroBuffer(d, cmd, image, buffer, count, regions);
}

VKAPI_ATTR void VKAPI_CALL CmdCopyImageToBuffer2(VkCommandBuffer cmd, const VkCopyImageToBufferInfo2* info) {
    Device* d = findDevice(cmd);
    Image image;
    if (!d->emulate || !d->findImage(info->srcImage, &image)) return d->CmdCopyImageToBuffer2(cmd, info);
    zeroBuffer(d, cmd, image, info->dstBuffer, info->regionCount, info->pRegions);
}

bool sameBlocks(VkFormat a, VkFormat b) {
    auto family = [](VkFormat f) {
        return f <= VK_FORMAT_BC1_RGBA_SRGB_BLOCK ? 0 : (f - VK_FORMAT_BC1_RGB_UNORM_BLOCK) / 2;
    };
    return family(a) == family(b);
}

// Handles an image copy that involves an emulated image; false when it is a plain copy.
template <class Region>
bool imageToImage(Device* d, VkCommandBuffer cmd, VkImage source, VkImageLayout sourceLayout, VkImage target,
                  VkImageLayout targetLayout, uint32_t count, const Region* regions) {
    Image src, dst;
    bool fromBC = d->findImage(source, &src), toBC = d->findImage(target, &dst);
    // between images of the same blocks the decoded texels are copied as they are
    if (fromBC == toBC && (!toBC || sameBlocks(src.format, dst.format))) return false;
    // blocks cannot be made out of decoded texels, so such a copy does nothing
    if (fromBC) return true;

    // from an uncompressed image that holds one block in each texel: through a buffer, then decoded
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
    decode(d, s, cmd, dst, target, targetLayout, jobs);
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

// Ready for new recording. One ordinary chunk of scratch memory is kept for the next upload.
void reset(Device* d, CommandState* s) {
    size_t keep = !s->chunks.empty() && s->chunks[0].size == kChunkSize ? 1 : 0;
    for (size_t i = keep; i < s->chunks.size(); i++) destroyScratch(d, s->chunks[i]);
    s->chunks.resize(keep);
    s->chunk = 0;
    s->used = 0;
    for (VkDescriptorPool pool : s->descriptorPools) d->ResetDescriptorPool(d->handle, pool, 0);
    s->sets = 0;
    s->error = VK_SUCCESS;
    forgetBindings(s);
}

VKAPI_ATTR VkResult VKAPI_CALL AllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info,
                                                      VkCommandBuffer* buffers) {
    Device* d = findDevice(device);
    VkResult res = d->AllocateCommandBuffers(device, info, buffers);
    if (res || !d->emulate) return res;
    std::lock_guard<std::mutex> guard(d->lock);
    for (uint32_t i = 0; i < info->commandBufferCount; i++) {
        auto s = std::make_unique<CommandState>();
        s->pool = info->commandPool;
        d->commands[buffers[i]] = std::move(s);
    }
    return res;
}

VKAPI_ATTR void VKAPI_CALL FreeCommandBuffers(VkDevice device, VkCommandPool pool, uint32_t count,
                                              const VkCommandBuffer* buffers) {
    Device* d = findDevice(device);
    if (d->emulate) {
        std::lock_guard<std::mutex> guard(d->lock);
        for (uint32_t i = 0; i < count; i++) {
            auto it = d->commands.find(buffers[i]);
            if (it == d->commands.end()) continue;
            releaseCommands(d, it->second.get());
            d->commands.erase(it);
        }
    }
    d->FreeCommandBuffers(device, pool, count, buffers);
}

VKAPI_ATTR void VKAPI_CALL DestroyCommandPool(VkDevice device, VkCommandPool pool,
                                              const VkAllocationCallbacks* allocator) {
    Device* d = findDevice(device);
    if (d->emulate) {
        std::lock_guard<std::mutex> guard(d->lock);
        for (auto it = d->commands.begin(); it != d->commands.end();) {
            if (it->second->pool != pool) {
                ++it;
                continue;
            }
            releaseCommands(d, it->second.get());
            it = d->commands.erase(it);
        }
    }
    d->DestroyCommandPool(device, pool, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL ResetCommandPool(VkDevice device, VkCommandPool pool, VkCommandPoolResetFlags flags) {
    Device* d = findDevice(device);
    if (d->emulate) {
        std::lock_guard<std::mutex> guard(d->lock);
        for (auto& [cmd, s] : d->commands)
            if (s->pool == pool) reset(d, s.get());
    }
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
    auto& list = s->bindings;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const CommandState::Binding& b) {
                                  return b.first >= first && b.first + b.count <= first + count;
                              }),
               list.end());
    list.push_back({layout, first, count, {sets, sets + count}, {offsets, offsets + offsetCount}});
    for (uint32_t i = first; i < first + count; i++) s->pushed.erase(i);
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

void trackWrite(CommandState::Pushed& pushed, const VkWriteDescriptorSet& w) {
    CommandState::Write copy{w.dstBinding, w.dstArrayElement, w.descriptorCount, w.descriptorType, {}, {}, {}};
    switch (w.descriptorType) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
        copy.images.assign(w.pImageInfo, w.pImageInfo + w.descriptorCount);
        break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
        copy.views.assign(w.pTexelBufferView, w.pTexelBufferView + w.descriptorCount);
        break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        copy.buffers.assign(w.pBufferInfo, w.pBufferInfo + w.descriptorCount);
        break;
    default:
        return;  // nothing else is pushed by what runs here
    }
    auto& list = pushed.writes;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const CommandState::Write& old) {
                                  return old.binding == copy.binding && old.element == copy.element &&
                                         old.count <= copy.count;
                              }),
               list.end());
    list.push_back(std::move(copy));
}

void trackPush(CommandState* s, VkPipelineLayout layout, uint32_t set, uint32_t count,
               const VkWriteDescriptorSet* writes) {
    CommandState::Pushed& pushed = s->pushed[set];
    pushed.layout = layout;
    for (uint32_t i = 0; i < count; i++) trackWrite(pushed, writes[i]);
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
    std::vector<VkDescriptorUpdateTemplateEntry> entries;
    {
        std::lock_guard<std::mutex> guard(d->lock);
        auto it = d->templates.find(handle);
        if (it == d->templates.end()) return;  // a graphics template
        entries = it->second.second;
    }
    CommandState::Pushed& pushed = s->pushed[set];
    pushed.layout = layout;
    for (const auto& e : entries) {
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
            trackWrite(pushed, write);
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
    std::lock_guard<std::mutex> guard(d->lock);
    d->templates[*update] = {info->set, {info->pDescriptorUpdateEntries,
                                         info->pDescriptorUpdateEntries + info->descriptorUpdateEntryCount}};
    return res;
}

VKAPI_ATTR void VKAPI_CALL DestroyDescriptorUpdateTemplate(VkDevice device, VkDescriptorUpdateTemplate update,
                                                           const VkAllocationCallbacks* allocator) {
    Device* d = findDevice(device);
    {
        std::lock_guard<std::mutex> guard(d->lock);
        d->templates.erase(update);
    }
    d->DestroyDescriptorUpdateTemplate(device, update, allocator);
}

void trackConstants(CommandState* s, VkPipelineLayout layout, VkShaderStageFlags stages, uint32_t offset,
                    uint32_t size, const void* data) {
    auto& list = s->constants;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const CommandState::Constants& c) {
                                  return c.stages == stages && c.offset >= offset &&
                                         c.offset + c.data.size() <= offset + size;
                              }),
               list.end());
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    list.push_back({layout, stages, offset, {bytes, bytes + size}});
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
    VkDescriptorSetLayoutBinding bindings[2] = {};
    for (uint32_t i = 0; i < 2; i++)
        bindings[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    set.bindingCount = 2;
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

    VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    module.codeSize = sizeof(kShader);
    module.pCode = kShader;
    VkShaderModule shader;
    res = d->CreateShaderModule(d->handle, &module, nullptr, &shader);
    if (res) return res;

    // one pipeline per format, so that the driver drops the other decoders from each
    int32_t formats[kFormats];
    VkSpecializationMapEntry entry{0, 0, sizeof(int32_t)};
    VkSpecializationInfo specializations[kFormats];
    VkComputePipelineCreateInfo pipelines[kFormats];
    for (uint32_t i = 0; i < kFormats; i++) {
        formats[i] = static_cast<int32_t>(i);
        specializations[i] = {1, &entry, sizeof(int32_t), &formats[i]};
        pipelines[i] = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipelines[i].stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipelines[i].stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelines[i].stage.module = shader;
        pipelines[i].stage.pName = "main";
        pipelines[i].stage.pSpecializationInfo = &specializations[i];
        pipelines[i].layout = d->pipelineLayout;
    }
    res = d->CreateComputePipelines(d->handle, VK_NULL_HANDLE, kFormats, pipelines, nullptr, d->pipelines);
    d->DestroyShaderModule(d->handle, shader, nullptr);
    return res;
}

void destroyDecoder(Device* d) {
    for (auto& [cmd, s] : d->commands) releaseCommands(d, s.get());
    d->commands.clear();
    for (VkPipeline pipeline : d->pipelines)
        if (pipeline) d->DestroyPipeline(d->handle, pipeline, nullptr);
    if (d->pipelineLayout) d->DestroyPipelineLayout(d->handle, d->pipelineLayout, nullptr);
    if (d->setLayout) d->DestroyDescriptorSetLayout(d->handle, d->setLayout, nullptr);
}

void releaseCommands(Device* d, CommandState* s) {
    for (const auto& chunk : s->chunks) destroyScratch(d, chunk);
    for (VkDescriptorPool pool : s->descriptorPools) d->DestroyDescriptorPool(d->handle, pool, nullptr);
    s->chunks.clear();
    s->descriptorPools.clear();
}

PFN_vkVoidFunction commandHook(const char* name) {
#define HOOK(fn) {"vk" #fn, reinterpret_cast<PFN_vkVoidFunction>(fn)}
#define ALIAS(fn, suffix) {"vk" #fn #suffix, reinterpret_cast<PFN_vkVoidFunction>(fn)}
    static const std::unordered_map<std::string_view, PFN_vkVoidFunction> hooks = {
        HOOK(AllocateCommandBuffers), HOOK(FreeCommandBuffers), HOOK(DestroyCommandPool), HOOK(ResetCommandPool),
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
