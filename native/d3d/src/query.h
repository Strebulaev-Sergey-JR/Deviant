// Questions a game asks the graphics chip.
#pragma once
#include "resource.h"

namespace gd {

// Single answers of the chip, handed out one by one and used again.
class QueryPools {
public:
    explicit QueryPools(Gpu& gpu) : gpu_(gpu) {}
    ~QueryPools();

    struct Slot {
        VkQueryPool pool = VK_NULL_HANDLE;
        uint32_t index = 0;
    };
    enum Kind : uint8_t { Occlusion, Statistics, Stream, Timestamp, KINDS };
    // Several queries may add the same slot to what they count. It is used again once the last of
    // them has let go of it and the chip is done with it. Null when there is none to be had.
    using Shared = std::shared_ptr<const Slot>;
    Shared take(Kind kind);

private:
    Gpu& gpu_;
    Mutex lock_;
    std::vector<VkQueryPool> pools_;
    std::vector<Slot> free_[KINDS];
};

class Query final : public Child<ID3D11Query1> {
public:
    Query(Device* device, Gpu& gpu, QueryPools& pools, const D3D11_QUERY_DESC1& desc) : Child(device), gpu(gpu), pools(pools), desc(desc) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override;
    UINT STDMETHODCALLTYPE GetDataSize() override;
    void STDMETHODCALLTYPE GetDesc(D3D11_QUERY_DESC* out) override { memcpy(out, &desc, sizeof *out); }
    void STDMETHODCALLTYPE GetDesc1(D3D11_QUERY_DESC1* out) override { *out = desc; }

    // Whether it spans draws, rather than marking one moment.
    bool spans() const;
    QueryPools::Kind kind() const;
    bool precise() const { return desc.Query == D3D11_QUERY_OCCLUSION; }
    uint32_t stream() const;
    // The answer, S_FALSE when the chip has not got there.
    HRESULT read(void* data, UINT size);
    // For the recording thread, which has carried out every end of it that came before: what a predicate
    // says, S_FALSE when the chip has not got there.
    HRESULT verdict(bool& yes);
    // It was ended, and what was asked before is of no interest any more.
    void ask() { asked++, patience = 0; }

    Gpu& gpu;
    QueryPools& pools;
    D3D11_QUERY_DESC1 desc;

    // By the recording thread, under the lock where the game reads them as well.
    Mutex lock;
    struct Part {
        QueryPools::Shared slot;
        float weight = 1;  // how many pixels the game would have seen for each that was drawn
    };
    std::vector<Part> slots;
    uint64_t submission = 0;
    // By the thread that draws:
    std::atomic<uint64_t> asked = 0;   // how often it was ended,
    uint64_t flushed = 0;              // for how many of these it was seen to that the chip gets to them,
    uint32_t patience = 0;             // how often it was only looked whether the answer is there, and
    std::atomic<uint64_t> done = 0;   // how many of these the recording thread has seen

private:
    // Adds up what the chip counted. Under the lock.
    HRESULT sum(uint64_t (&sums)[11]);
};

}  // namespace gd
