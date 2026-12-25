// Sets of what shaders look at, each made once. Games draw with the same textures frame after frame, and
// what does change from one thing to the next are numbers, which only lie elsewhere in the same buffer:
// that is told with the set and is no part of it.
#pragma once
#include "gpu.h"

#include <unordered_map>

namespace gd {

class Sets {
public:
    explicit Sets(Gpu& gpu) : gpu_(gpu) {}
    ~Sets();
    Sets(const Sets&) = delete;

    // What is in the set is told by [words], in which nothing may stand that could come to mean something
    // else. [fresh] is one that has yet to be written. It holds for the submission being put together.
    VkDescriptorSet find(VkDescriptorSetLayout layout, const uint64_t* words, size_t count, bool& fresh);

private:
    struct Pool {
        VkDescriptorPool pool = VK_NULL_HANDLE;
        uint64_t submission = 0;       // the last that uses any of it
        std::vector<uint64_t> words;   // what its sets were made of, one after the other
        std::vector<uint64_t> names;
    };
    struct Known {
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        Pool* pool = nullptr;
        size_t start = 0, count = 0;
    };
    Pool* another();

    Gpu& gpu_;
    std::vector<std::unique_ptr<Pool>> pools_;
    Pool* filling_ = nullptr;
    std::unordered_map<uint64_t, Known> known_;
};

}  // namespace gd
