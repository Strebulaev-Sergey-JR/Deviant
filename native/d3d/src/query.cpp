#include "query.h"

#include "device.h"

namespace gd {

QueryPools::~QueryPools() {
    for (auto p : pools_) gpu_.vk.DestroyQueryPool(gpu_.device, p, nullptr);
}

QueryPools::Shared QueryPools::take(Kind kind) {
    Guard guard(lock_);
    auto& free = free_[kind];
    if (free.empty()) {
        constexpr uint32_t COUNT = 64;
        VkQueryPoolCreateInfo info = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryCount = COUNT;
        switch (kind) {
        case Timestamp: info.queryType = VK_QUERY_TYPE_TIMESTAMP; break;
        case Stream: info.queryType = VK_QUERY_TYPE_TRANSFORM_FEEDBACK_STREAM_EXT; break;
        case Statistics:
            info.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
            info.pipelineStatistics = 0x7FF;
            break;
        default: info.queryType = VK_QUERY_TYPE_OCCLUSION; break;
        }
        VkQueryPool pool = VK_NULL_HANDLE;
        if (gpu_.vk.CreateQueryPool(gpu_.device, &info, nullptr, &pool) != VK_SUCCESS) return {};
        pools_.push_back(pool);
        for (uint32_t i = COUNT; i--;) free.push_back({pool, i});
    }
    Slot s = free.back();
    free.pop_back();
    gpu_.vk.ResetQueryPool(gpu_.device, s.pool, s.index, 1);
    return Shared(new Slot(s), [this, kind](const Slot* slot) {
        gpu_.later([this, kind, s = *slot] {
            Guard guard(lock_);
            free_[kind].push_back(s);
        });
        delete slot;
    });
}

HRESULT Query::QueryInterface(REFIID iid, void** out) {
    if (desc.Query == D3D11_QUERY_OCCLUSION_PREDICATE || desc.Query >= D3D11_QUERY_SO_OVERFLOW_PREDICATE) {
        // A predicate has nothing of its own beyond what every query has.
        if (iid == __uuidof(ID3D11Predicate)) {
            AddRef();
            *out = static_cast<ID3D11Query*>(this);
            return S_OK;
        }
    }
    return answer<ID3D11Query1, ID3D11Query, ID3D11Asynchronous, ID3D11DeviceChild>(this, iid, out);
}

bool Query::spans() const { return desc.Query != D3D11_QUERY_EVENT && desc.Query != D3D11_QUERY_TIMESTAMP && desc.Query != D3D11_QUERY_TIMESTAMP_DISJOINT; }

QueryPools::Kind Query::kind() const {
    switch (desc.Query) {
    case D3D11_QUERY_OCCLUSION: case D3D11_QUERY_OCCLUSION_PREDICATE: return QueryPools::Occlusion;
    case D3D11_QUERY_PIPELINE_STATISTICS: return QueryPools::Statistics;
    case D3D11_QUERY_TIMESTAMP: return QueryPools::Timestamp;
    default: return QueryPools::Stream;
    }
}

uint32_t Query::stream() const {
    switch (desc.Query) {
    case D3D11_QUERY_SO_STATISTICS_STREAM1: case D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM1: return 1;
    case D3D11_QUERY_SO_STATISTICS_STREAM2: case D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM2: return 2;
    case D3D11_QUERY_SO_STATISTICS_STREAM3: case D3D11_QUERY_SO_OVERFLOW_PREDICATE_STREAM3: return 3;
    default: return 0;
    }
}

UINT Query::GetDataSize() {
    switch (desc.Query) {
    case D3D11_QUERY_EVENT: case D3D11_QUERY_OCCLUSION_PREDICATE: return sizeof(BOOL);
    case D3D11_QUERY_OCCLUSION: case D3D11_QUERY_TIMESTAMP: return sizeof(UINT64);
    case D3D11_QUERY_TIMESTAMP_DISJOINT: return sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT);
    case D3D11_QUERY_PIPELINE_STATISTICS: return sizeof(D3D11_QUERY_DATA_PIPELINE_STATISTICS);
    case D3D11_QUERY_SO_STATISTICS: case D3D11_QUERY_SO_STATISTICS_STREAM0: case D3D11_QUERY_SO_STATISTICS_STREAM1:
    case D3D11_QUERY_SO_STATISTICS_STREAM2: case D3D11_QUERY_SO_STATISTICS_STREAM3: return sizeof(D3D11_QUERY_DATA_SO_STATISTICS);
    default: return sizeof(BOOL);
    }
}

HRESULT Query::sum(uint64_t (&sums)[11]) {
    if (submission > gpu.completed()) return S_FALSE;
    if (gpu.lost) return DXGI_ERROR_DEVICE_REMOVED;
    uint32_t count = kind() == QueryPools::Statistics ? 11 : kind() == QueryPools::Stream ? 2 : 1;
    for (auto& [s, weight] : slots) {
        uint64_t values[11] = {};
        VkResult result = gpu.vk.GetQueryPoolResults(gpu.device, s->pool, s->index, 1, sizeof(uint64_t) * count, values, sizeof values,
                                                     VK_QUERY_RESULT_64_BIT);
        if (result == VK_NOT_READY) return S_FALSE;
        if (result != VK_SUCCESS) return E_FAIL;
        if (weight != 1 && values[0]) values[0] = std::max<uint64_t>(1, uint64_t(double(values[0]) * double(weight)));
        for (uint32_t i = 0; i < count; i++) sums[i] += values[i];
    }
    return S_OK;
}

HRESULT Query::verdict(bool& yes) {
    Guard guard(lock);
    uint64_t sums[11] = {};
    const HRESULT hr = sum(sums);
    if (hr == S_OK) yes = desc.Query == D3D11_QUERY_OCCLUSION_PREDICATE ? sums[0] != 0 : sums[0] != sums[1];
    return hr;
}

HRESULT Query::read(void* data, UINT size) {
    if (done != asked) return S_FALSE;
    Guard guard(lock);
    uint64_t sums[11] = {};
    if (const HRESULT hr = sum(sums); hr != S_OK) return hr;
    if (!data) return S_OK;
    union {
        BOOL yes;
        UINT64 number;
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock;
        D3D11_QUERY_DATA_PIPELINE_STATISTICS statistics;
        D3D11_QUERY_DATA_SO_STATISTICS stream;
    } out = {};
    switch (desc.Query) {
    case D3D11_QUERY_EVENT: out.yes = TRUE; break;
    case D3D11_QUERY_OCCLUSION: case D3D11_QUERY_TIMESTAMP: out.number = sums[0]; break;
    case D3D11_QUERY_OCCLUSION_PREDICATE: out.yes = sums[0] != 0; break;
    case D3D11_QUERY_TIMESTAMP_DISJOINT:
        out.clock.Frequency = UINT64(1e9 / double(gpu.caps.properties.limits.timestampPeriod));
        out.clock.Disjoint = FALSE;
        break;
    case D3D11_QUERY_PIPELINE_STATISTICS:
        // Both count the same things in the same order.
        out.statistics = {sums[0], sums[1], sums[2], sums[3], sums[4], sums[5], sums[6], sums[7], sums[8], sums[9], sums[10]};
        break;
    case D3D11_QUERY_SO_STATISTICS: case D3D11_QUERY_SO_STATISTICS_STREAM0: case D3D11_QUERY_SO_STATISTICS_STREAM1:
    case D3D11_QUERY_SO_STATISTICS_STREAM2: case D3D11_QUERY_SO_STATISTICS_STREAM3:
        out.stream = {sums[0], sums[1]};
        break;
    default: out.yes = sums[0] != sums[1]; break;
    }
    memcpy(data, &out, std::min(size, GetDataSize()));
    return S_OK;
}

}  // namespace gd
