// The chip's memory. What is large has some of its own, of which nothing is left over; what is small
// shares pieces. Buffers live in pieces that are one buffer for the chip from end to end: a game's
// buffers are places in it, so that telling the chip of another one is telling it of another number.
#include "gpu.h"
#include "log.h"

#include <algorithm>
#include <bit>

namespace gd {

namespace {

constexpr VkDeviceSize LARGE = 1 << 20;
// Where a buffer may begin, whatever it is used as, and what shaders read of it at once at the end.
constexpr VkDeviceSize GRAIN = 256;
// A texture below this is never moved, see Store::add. It has pieces of its own: one of them in a
// piece of large ones would keep that from ever being emptied and given back.
constexpr VkDeviceSize LITTLE = 64 << 10;
constexpr ULONGLONG IDLE_MS = 2000;

}  // namespace

int Gpu::memoryType(uint32_t allowed, Use use) const {
    constexpr VkMemoryPropertyFlags LOCAL = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, SEEN = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
                                    COHERENT = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, CACHED = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    static const VkMemoryPropertyFlags wishes[3][3] = {
        {LOCAL, 0, 0},
        {LOCAL | SEEN | COHERENT, SEEN | COHERENT, SEEN},
        {SEEN | COHERENT | CACHED, SEEN | CACHED, SEEN | COHERENT},
    };
    for (auto wish : wishes[int(use)]) {
        int best = -1;
        for (uint32_t i = 0; i < caps.memory.memoryTypeCount; i++) {
            auto flags = caps.memory.memoryTypes[i].propertyFlags;
            if (!(allowed >> i & 1) || (flags & wish) != wish || (flags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) ||
                (flags & VK_MEMORY_PROPERTY_PROTECTED_BIT))
                continue;
            // Writing goes faster past the cache than through it.
            if (best < 0 || (use == Use::Upload && (caps.memory.memoryTypes[best].propertyFlags & CACHED) && !(flags & CACHED))) best = int(i);
        }
        if (best >= 0) return best;
    }
    return -1;
}

// ================ Pieces ================

bool Gpu::allocate(const VkMemoryRequirements& needs, Use use, bool alone, VkImage image, Memory& out, bool grow) {
    int type = memoryType(needs.memoryTypeBits, use);
    if (type < 0) return false;
    bool coherent = caps.memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    // What is flushed or read back must not share its last bytes with a neighbour.
    VkDeviceSize alignment = std::max<VkDeviceSize>(needs.alignment, coherent ? 16 : caps.properties.limits.nonCoherentAtomSize);
    VkDeviceSize size = alignUp(needs.size, alignment);

    Guard guard(memoryLock_);
    const bool asked = alone;
    // A driver may allow only so many pieces, and then the pieces have to be larger.
    const bool crowded = chunks_.size() > caps.properties.limits.maxMemoryAllocationCount / 2;
    const bool little = use == Use::Image && size < LITTLE;
    VkDeviceSize shared = 0;
    for (auto& c : chunks_)
        if (c->type == uint32_t(type) && c->use == use && c->little == little && !c->alone) shared += c->size;
    // The more there is of a kind, the larger the pieces it is taken in: about an eighth may lie unused.
    const VkDeviceSize whole = crowded ? 32 << 20 : std::clamp<VkDeviceSize>(std::bit_floor(shared / 8), 4 << 20, 16 << 20);
    alone |= size >= (crowded ? whole / 2 : LARGE);
    auto take = [&](Chunk& c, std::map<VkDeviceSize, VkDeviceSize>::iterator at) {
        VkDeviceSize start = alignUp(at->first, alignment), from = at->first, length = at->second;
        c.free.erase(at);
        if (start > from) c.free[from] = start - from;
        if (from + length > start + size) c.free[start + size] = from + length - start - size;
        c.used += size;
        out = {c.memory, start, size, c.mapped ? c.mapped + start : nullptr, &c, coherent};
    };
    if (!asked) {
        // The tightest place there is: large ones stay whole for what is large.
        Chunk* tightest = nullptr;
        std::map<VkDeviceSize, VkDeviceSize>::iterator place;
        for (auto& c : chunks_) {
            if (c->type != uint32_t(type) || c->use != use || c->little != little || c->alone || c->leaving) continue;
            for (auto at = c->free.begin(); at != c->free.end(); ++at) {
                if (alignUp(at->first, alignment) + size > at->first + at->second) continue;
                if (tightest && at->second >= place->second) continue;
                tightest = c.get();
                place = at;
            }
        }
        if (tightest) {
            take(*tightest, place);
            return true;
        }
    }
    if (!grow) return false;
    auto chunk = std::make_unique<Chunk>();
    chunk->type = uint32_t(type);
    chunk->use = use;
    chunk->alone = alone;
    chunk->little = little && !alone;
    VkMemoryAllocateInfo info = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image = image;
    if (alone && image) info.pNext = &dedicated;
    info.memoryTypeIndex = uint32_t(type);
    VkResult result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    // When memory runs short a smaller piece may still be had.
    for (VkDeviceSize ask = alone ? size : whole; ask >= size && result != VK_SUCCESS; ask /= 2) {
        chunk->size = ask;
        // A buffer over all of it may want a little more than its own length.
        info.allocationSize = ask + (use == Use::Image ? 0 : wideRest_);
        result = vk.AllocateMemory(device, &info, nullptr, &chunk->memory);
    }
    if (result != VK_SUCCESS) {
        GD_LOG_SOME("no memory for %llu bytes: %d", static_cast<unsigned long long>(size), result);
        return false;
    }
    if (use != Use::Image) {
        void* mapped = nullptr;
        if (vk.MapMemory(device, chunk->memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
            vk.FreeMemory(device, chunk->memory, nullptr);
            return false;
        }
#ifdef GD_APART
        // A 32-bit game is given addresses in this: none of them may lie where it cannot see.
        if (reinterpret_cast<uintptr_t>(mapped) + info.allocationSize > 0x100000000ull) {
            GD_LOG_SOME("memory mapped where a 32-bit game cannot see it: %p", mapped);
            vk.FreeMemory(device, chunk->memory, nullptr);  // which also unmaps it
            return false;
        }
#endif
        chunk->mapped = static_cast<uint8_t*>(mapped);
    }
    chunk->free[0] = chunk->size;
    taken += chunk->size;
    chunks_.push_back(std::move(chunk));
    take(*chunks_.back(), chunks_.back()->free.begin());
    return true;
}

void Gpu::drop(const Chunk& c) {
    taken -= c.size;
    if (c.buffer) vk.DestroyBuffer(device, c.buffer, nullptr);
    vk.FreeMemory(device, c.memory, nullptr);
}

void Gpu::release(const Memory& memory) {
    if (!memory.chunk) return;
    if (memory.target) targets -= memory.size;
    Guard guard(memoryLock_);
    Chunk& c = *memory.chunk;
    c.used -= memory.size;
    auto [at, fresh] = c.free.emplace(memory.offset, memory.size);
    auto next = std::next(at);
    if (next != c.free.end() && at->first + at->second == next->first) {
        at->second += next->second;
        c.free.erase(next);
    }
    if (at != c.free.begin()) {
        auto before = std::prev(at);
        if (before->first + before->second == at->first) {
            before->second += at->second;
            c.free.erase(at);
        }
    }
    if (c.used) return;
    // One empty piece of a kind is kept for a moment: a game that frees a level loads the next.
    c.emptySince = GetTickCount64();
    bool spare = c.leaving;
    for (auto& other : chunks_) spare |= other.get() != &c && !other->alone && !other->used && other->type == c.type && other->use == c.use;
    if (!spare && !c.alone) return;
    drop(c);
    std::erase_if(chunks_, [&](auto& other) { return other.get() == &c; });
}

void Gpu::giveBack() {
    const ULONGLONG now = GetTickCount64();
    {
        Guard guard(memoryLock_);
        std::erase_if(chunks_, [&](auto& c) {
            if (c->used || now - c->emptySince < IDLE_MS) return false;
            drop(*c);
            return true;
        });
    }
    std::vector<std::unique_ptr<Slab>> empty;
    {
        Guard guard(shelvesLock_);
        while (!parted_.empty() && parted_.front().submission <= completed_) {
            empty.push_back(std::move(parted_.front().slab));
            parted_.pop_front();
        }
        if (now - shelvesAt_ >= IDLE_MS / 4) {
            shelvesAt_ = now;
            for (auto& [kind, shelf] : shelves_) {
                Guard inner(shelf->lock);
                takeBack(*shelf);
                for (auto& s : shelf->slabs)
                    if (!s->out && now - s->idleSince >= IDLE_MS) empty.push_back(std::move(s));
                std::erase_if(shelf->slabs, [](auto& s) { return !s; });
                for (size_t i = 0; i < shelf->slabs.size(); i++) shelf->slabs[i]->index = i;
                shelf->first = 0;
            }
        }
    }
    for (auto& s : empty) release(s->memory);
}

Gpu::Account Gpu::account() {
    Account a;
    a.targets = targets;
    {
        Guard guard(stagingLock_);
        for (auto& b : staging_) a.staging += b->memory.size;
    }
    a.stagingLeft = stagingLeft_;
    a.stagingMost = stagingMost_;
    a.gaveUp = gaveUp_;
    a.quiet = GetTickCount64() - submittedAt_;
    VkDeviceSize unused = 0, changing = 0, retired = 0;
    {
        Guard guard(shelvesLock_);
        for (auto& [kind, shelf] : shelves_) {
            Guard inner(shelf->lock);
            VkDeviceSize out = 0;
            for (auto& s : shelf->slabs) {
                unused += (s->count - s->out) * shelf->stride;
                out += s->out;
            }
            const VkDeviceSize waits = std::min<VkDeviceSize>(out, shelf->retired.size());
            retired += waits * shelf->stride;
            // Those for reading back are counted with the others of that.
            if (shelf->use != Use::Readback) changing += (out - waits) * shelf->stride;
        }
        for (auto& p : parted_) retired += p.slab->memory.size;
    }
    a.changing = changing;
    a.waiting = waiting_ + retired;
    Guard guard(memoryLock_);
    a.loose = a.looseShelves = unused;
    for (auto& c : chunks_) {
        (c->use == Use::Image ? a.images : a.buffers) += c->used;
        (c->use == Use::Image ? a.looseImages : a.looseBuffers) += c->size - c->used;
        a.loose += c->size - c->used;
        if (c->use == Use::Readback) a.readback += c->used;
    }
    a.images -= std::min(a.images, a.targets);
    a.buffers -= std::min(a.buffers, a.staging + unused);
    a.fixed = a.buffers - std::min(a.buffers, a.changing + a.readback + retired);
    return a;
}

Chunk* Gpu::leaving() {
    Guard guard(memoryLock_);
    for (auto& c : chunks_)
        if (c->leaving) return c.get();
    return nullptr;
}

Chunk* Gpu::clearOut(const std::map<Chunk*, VkDeviceSize>& ours) {
    Guard guard(memoryLock_);
    Chunk* found = nullptr;
    for (auto& c : chunks_) {
        auto known = ours.find(c.get());
        // More than three quarters full it is not worth the way.
        if (c->alone || !c->used || c->used * 4 > c->size * 3 || known == ours.end() || known->second != c->used) continue;
        if (!found || c->used * found->size < found->used * c->size) found = c.get();
    }
    if (!found) return nullptr;
    // Only if the others have room for it, and not all of that is of the right size.
    VkDeviceSize room = 0;
    for (auto& c : chunks_)
        if (c.get() != found && !c->alone && c->little == found->little && c->type == found->type && c->use == found->use) room += c->size - c->used;
    if (room < found->used + found->used / 2) return nullptr;
    found->leaving = true;
    return found;
}

void Gpu::stay() {
    Guard guard(memoryLock_);
    for (auto& c : chunks_) c->leaving = false;
}

bool Gpu::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, Use use, VkBuffer& buffer, Memory& memory) {
    VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    if (vk.CreateBuffer(device, &info, nullptr, &buffer) != VK_SUCCESS) return false;
    VkBufferMemoryRequirementsInfo2 which = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, nullptr, buffer};
    VkMemoryRequirements2 needs = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vk.GetBufferMemoryRequirements2(device, &which, &needs);
    if (allocate(needs.memoryRequirements, use, false, VK_NULL_HANDLE, memory) &&
        vk.BindBufferMemory(device, buffer, memory.memory, memory.offset) == VK_SUCCESS)
        return true;
    vk.DestroyBuffer(device, buffer, nullptr);
    release(memory);
    buffer = VK_NULL_HANDLE;
    memory = {};
    return false;
}

// ================ Places for buffers ================

VkBuffer Gpu::createWide(VkDeviceSize size) const {
    VkBufferCreateInfo info = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = ALL_BUFFER_USES;
    if (caps.transformFeedback) info.usage |= VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_BUFFER_BIT_EXT | VK_BUFFER_USAGE_TRANSFORM_FEEDBACK_COUNTER_BUFFER_BIT_EXT;
    VkBuffer buffer = VK_NULL_HANDLE;
    vk.CreateBuffer(device, &info, nullptr, &buffer);
    return buffer;
}

void Gpu::measureWide() {
    VkBuffer buffer = createWide(LARGE);
    if (!buffer) return;
    VkBufferMemoryRequirementsInfo2 which = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2, nullptr, buffer};
    VkMemoryRequirements2 needs = {VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2};
    vk.GetBufferMemoryRequirements2(device, &which, &needs);
    vk.DestroyBuffer(device, buffer, nullptr);
    wide_ = needs.memoryRequirements;
    wideRest_ = alignUp(wide_.size - LARGE, GRAIN);
    wide_.alignment = std::max(wide_.alignment, GRAIN);
}

bool Gpu::wide(VkDeviceSize size, Use use, Memory& out) {
    VkMemoryRequirements needs = wide_;
    needs.size = size;
    if (!allocate(needs, use, false, VK_NULL_HANDLE, out)) return false;
    Guard guard(memoryLock_);
    Chunk& c = *out.chunk;
    if (!c.buffer) {
        c.buffer = createWide(c.size);
        c.serial = serial();
        if (c.buffer && vk.BindBufferMemory(device, c.buffer, c.memory, 0) != VK_SUCCESS) {
            vk.DestroyBuffer(device, c.buffer, nullptr);
            c.buffer = VK_NULL_HANDLE;
        }
    }
    return c.buffer;
}

Slice Gpu::sliceOf(Slab& s, uint32_t place, VkDeviceSize stride) const {
    const VkDeviceSize at = s.memory.offset + place * stride;
    return {s.memory.chunk->buffer, at, s.memory.mapped + place * stride, s.memory.memory, s.memory.chunk->serial, &s, place};
}

bool Gpu::place(VkDeviceSize size, Use use, Slice& out) {
    auto slab = std::make_unique<Slab>();
    if (!wide(alignUp(size, GRAIN), use, slab->memory)) {
        release(slab->memory);
        return false;
    }
    out = sliceOf(*slab, 0, 0);
    slab.release();
    return true;
}

Shelf& Gpu::shelf(VkDeviceSize size, Use use) {
    // An eighth lies unused at the most, and there are not too many kinds.
    size = alignUp(size, std::max(GRAIN, std::bit_floor(size) / 8));
    Guard guard(shelvesLock_);
    auto& known = shelves_[{use, size}];
    if (!known) known = std::make_unique<Shelf>(size, use);
    return *known;
}

void Gpu::takeBack(Shelf& shelf) {
    while (!shelf.retired.empty() && shelf.retired.front().submission <= completed_) {
        auto& r = shelf.retired.front();
        r.slab->free.push_back(r.place);
        if (!--r.slab->out) r.slab->idleSince = GetTickCount64();
        shelf.first = std::min(shelf.first, r.slab->index);
        shelf.retired.pop_front();
    }
}

bool Gpu::fresh(Shelf& shelf, Slice& out) {
    Guard guard(shelf.lock);
    auto find = [&] {
        while (shelf.first < shelf.slabs.size() && shelf.slabs[shelf.first]->free.empty()) shelf.first++;
        return shelf.first < shelf.slabs.size();
    };
    if (!find()) {
        takeBack(shelf);
        if (!find() && !shelf.retired.empty()) {
            completed();
            takeBack(shelf);
        }
    }
    if (!find()) {
        // Twice as many each time, up to half a megabyte at once.
        auto slab = std::make_unique<Slab>();
        const VkDeviceSize bytes = std::min<VkDeviceSize>(VkDeviceSize(32 << 10) << std::min<size_t>(shelf.slabs.size(), 4), LARGE / 2);
        slab->count = uint32_t(std::max<VkDeviceSize>(1, bytes / shelf.stride));
        slab->shelf = &shelf;
        slab->index = shelf.slabs.size();
        if (!wide(slab->count * shelf.stride, shelf.use, slab->memory)) {
            release(slab->memory);
            return false;
        }
        for (uint32_t i = slab->count; i--;) slab->free.push_back(i);
        shelf.slabs.push_back(std::move(slab));
    }
    find();
    Slab& s = *shelf.slabs[shelf.first];
    const uint32_t place = s.free.back();
    s.free.pop_back();
    s.out++;
    out = sliceOf(s, place, shelf.stride);
    return true;
}

void Gpu::retire(const Slice& slice, uint64_t submission) {
    if (!slice.slab) return;
    if (Shelf* shelf = slice.slab->shelf) {
        Guard guard(shelf->lock);
        shelf->retired.push_back({slice.slab, slice.place, submission});
    } else {
        Guard guard(shelvesLock_);
        parted_.push_back({submission, std::unique_ptr<Slab>(slice.slab)});
    }
}

void Gpu::closeMemory() {
    parted_.clear();
    shelves_.clear();
    for (auto& c : chunks_) drop(*c);
    chunks_.clear();
}

}  // namespace gd
