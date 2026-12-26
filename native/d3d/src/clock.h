// How fast the chip runs just now, for the app's report: not every phone lets an app know, and a chip that
// is busy at half its speed looks just like one that has too much to do.
//
// Now and then it is given a little work of its own, some fifty microseconds of nothing but multiplying,
// with nothing else going on beside it. The same work takes longer the slower the chip runs.
#pragma once
#include "query.h"

#include <deque>

namespace gd {

class ChipClock {
public:
    ChipClock(Gpu& gpu, QueryPools& pools) : gpu_(gpu), pools_(pools) {}
    ~ChipClock();
    ChipClock(const ChipClock&) = delete;

    // At the beginning of a submission. For each time the figures are written down it measures until that has
    // succeeded once, else it does nothing.
    void measure(VkCommandBuffer commands);
    // What came of those the chip is done with, into the figures.
    void read(uint64_t completed);

private:
    bool prepare();

    Gpu& gpu_;
    QueryPools& pools_;
    bool prepared_ = false;
    uint32_t period_ = 0, tries_ = 0;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkDescriptorPool pool_ = VK_NULL_HANDLE;
    VkDescriptorSet set_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkBuffer nowhere_ = VK_NULL_HANDLE;
    Memory memory_;
    struct Run {
        uint64_t submission;
        QueryPools::Shared stamps[3];
    };
    std::deque<Run> runs_;
    double best_ = 0;  // the most work in a nanosecond there ever was
};

}  // namespace gd
