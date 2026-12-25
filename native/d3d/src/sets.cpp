#include "sets.h"

#include <cstring>

namespace gd {
namespace {

constexpr uint32_t SETS = 256;
constexpr size_t KEPT = 12;  // pools; more only while the chip is at work with all of these

}  // namespace

Sets::~Sets() {
    for (auto& p : pools_) gpu_.vk.DestroyDescriptorPool(gpu_.device, p->pool, nullptr);
}

VkDescriptorSet Sets::find(VkDescriptorSetLayout layout, const uint64_t* words, size_t count, bool& fresh) {
    uint64_t name = uint64_t(layout) ^ count;
    for (size_t i = 0; i < count; i++) {
        name = (name ^ words[i]) * 0x9E3779B97F4A7C15ull;
        name ^= name >> 32;
    }
    fresh = false;
    auto at = known_.find(name);
    if (at != known_.end()) {
        Known& k = at->second;
        if (k.layout == layout && k.count == count && !memcmp(k.pool->words.data() + k.start, words, count * sizeof *words)) {
            k.pool->submission = gpu_.recording;
            return k.set;
        }
    }
    VkDescriptorSet set = VK_NULL_HANDLE;
    for (int attempt = 0; attempt < 2 && !set; attempt++) {
        if (!filling_ || attempt) filling_ = another();
        if (!filling_) return VK_NULL_HANDLE;
        VkDescriptorSetAllocateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, filling_->pool, 1, &layout};
        if (gpu_.vk.AllocateDescriptorSets(gpu_.device, &info, &set) != VK_SUCCESS) set = VK_NULL_HANDLE;
    }
    if (!set) return set;
    Pool& p = *filling_;
    p.submission = gpu_.recording;
    known_[name] = {set, layout, &p, p.words.size(), count};
    p.words.insert(p.words.end(), words, words + count);
    p.names.push_back(name);
    fresh = true;
    return set;
}

// A new pool, or the one that nobody has used for longest, with all that was in it forgotten.
Sets::Pool* Sets::another() {
    Pool* oldest = nullptr;
    for (auto& p : pools_)
        if (!oldest || p->submission < oldest->submission) oldest = p.get();
    const bool idle = oldest && oldest->submission <= gpu_.completed();
    if (!idle || pools_.size() < KEPT) {
        const VkDescriptorPoolSize sizes[] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1024}, {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 128}, {VK_DESCRIPTOR_TYPE_SAMPLER, 512},
            {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 768}, {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 128}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 256},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64}, {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 64},
        };
        VkDescriptorPoolCreateInfo info = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets = SETS;
        info.poolSizeCount = std::size(sizes);
        info.pPoolSizes = sizes;
        auto pool = std::make_unique<Pool>();
        if (gpu_.vk.CreateDescriptorPool(gpu_.device, &info, nullptr, &pool->pool) == VK_SUCCESS) {
            pools_.push_back(std::move(pool));
            return pools_.back().get();
        }
        if (!idle) return nullptr;
    }
    for (uint64_t name : oldest->names)
        if (auto at = known_.find(name); at != known_.end() && at->second.pool == oldest) known_.erase(at);
    oldest->names.clear();
    oldest->words.clear();
    gpu_.vk.ResetDescriptorPool(gpu_.device, oldest->pool, 0);
    return oldest;
}

}  // namespace gd
