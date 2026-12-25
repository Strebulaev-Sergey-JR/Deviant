// What was there before is told by how far back and how long, and all numbers that takes, like the bytes
// that were not there before, are written the shorter the more often they come. Bytes are counted apart by
// where in a block they lie: the ends of a line of colours have little in common with the places on it.
#include "squeeze.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>

namespace gd {
namespace {

constexpr size_t PIECE = 256 << 10;     // each is by itself, so that one can begin in the middle
constexpr uint32_t PLAIN = 1u << 31;    // in front of a piece that is as it was
constexpr uint32_t LONGEST = 11;        // bits of a code
constexpr uint32_t SHORTEST = 4;        // bytes worth looking back for
constexpr uint32_t SLOTS = 76;          // kinds of numbers, by their size
constexpr uint32_t AGAIN = 3;           // distances that are remembered

// Small numbers are kinds of their own, larger ones share a kind and say in a few bits which they are.
struct Slot {
    uint32_t kind, bits, rest;
};
Slot slotOf(uint32_t v) {
    if (v < 8) return {v, 0, 0};
    const uint32_t e = 31 - uint32_t(std::countl_zero(v));
    return {8 + (e - 3) * 4 + (v >> (e - 2) & 3), e - 2, v & ((1u << (e - 2)) - 1)};
}

// ================ Writing ================

struct Writer {
    std::vector<uint8_t>& out;
    uint64_t held = 0;
    uint32_t count = 0;
    void put(uint32_t value, uint32_t bits) {
        held |= uint64_t(value) << count;
        for (count += bits; count >= 8; count -= 8, held >>= 8) out.push_back(uint8_t(held));
    }
    void end() {
        if (count) out.push_back(uint8_t(held));
        held = count = 0;
    }
};

struct Codes {
    std::vector<uint32_t> times;
    std::vector<uint8_t> length;
    std::vector<uint16_t> code;
    explicit Codes(size_t kinds) : times(kinds) {}

    void make() {
        const size_t kinds = times.size();
        length.assign(kinds, 0);
        code.assign(kinds, 0);
        struct Node {
            uint32_t times;
            int32_t left, right;  // or the kind, and nothing
        };
        std::vector<Node> nodes;
        std::vector<uint32_t> order;
        for (uint32_t k = 0; k < kinds; k++)
            if (times[k]) order.push_back(uint32_t(nodes.size())), nodes.push_back({times[k], int32_t(k), -1});
        if (order.empty()) return;
        if (order.size() == 1) {
            length[size_t(nodes[0].left)] = 1;
            return;
        }
        auto later = [&](uint32_t a, uint32_t b) { return nodes[a].times != nodes[b].times ? nodes[a].times > nodes[b].times : a > b; };
        std::make_heap(order.begin(), order.end(), later);
        while (order.size() > 1) {
            uint32_t two[2];
            for (auto& one : two) {
                std::pop_heap(order.begin(), order.end(), later);
                one = order.back();
                order.pop_back();
            }
            nodes.push_back({nodes[two[0]].times + nodes[two[1]].times, int32_t(two[0]), int32_t(two[1])});
            order.push_back(uint32_t(nodes.size() - 1));
            std::push_heap(order.begin(), order.end(), later);
        }
        std::vector<uint8_t> depth(nodes.size());
        uint32_t room = 0;  // what the codes take of all there are of the longest kind
        for (size_t n = nodes.size(); n--;) {
            if (nodes[n].right >= 0) {
                depth[size_t(nodes[n].left)] = depth[size_t(nodes[n].right)] = uint8_t(std::min(depth[n] + 1, 250));
                continue;
            }
            const uint32_t l = std::min<uint32_t>(depth[n], LONGEST);
            length[size_t(nodes[n].left)] = uint8_t(l);
            room += 1u << (LONGEST - l);
        }
        // Those that were cut short took too much: the rarest of the others become longer.
        while (room > 1u << LONGEST) {
            size_t rarest = kinds;
            for (size_t k = 0; k < kinds; k++)
                if (length[k] && length[k] < LONGEST && (rarest == kinds || length[k] > length[rarest] || (length[k] == length[rarest] && times[k] < times[rarest]))) rarest = k;
            room -= 1u << (LONGEST - length[rarest] - 1);
            length[rarest]++;
        }
        uint32_t next = 0;
        for (uint32_t l = 1; l <= LONGEST; l++) {
            for (size_t k = 0; k < kinds; k++) {
                if (length[k] != l) continue;
                // The first bit of a code is read first.
                uint32_t turned = 0;
                for (uint32_t i = 0; i < l; i++) turned |= (next >> i & 1) << (l - 1 - i);
                code[k] = uint16_t(turned);
                next++;
            }
            next <<= 1;
        }
    }
    void tell(Writer& w) const {
        for (size_t k = 0; k < length.size();) {
            w.put(length[k], 4);
            if (length[k++]) continue;
            uint32_t more = 0;
            while (more < 15 && k < length.size() && !length[k]) k++, more++;
            w.put(more, 4);
        }
    }
    void put(Writer& w, uint32_t kind) const { w.put(code[kind], length[kind]); }
};

struct Step {
    uint32_t bytes, again, distance;  // new ones, and then so many from so far back; [distance] as it is told
};

uint32_t hashed(const uint8_t* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v * 2654435761u >> 17;
}

uint32_t alike(const uint8_t* a, const uint8_t* b, const uint8_t* end) {
    const uint8_t* from = b;
    while (b + 8 <= end) {
        uint64_t x, y;
        memcpy(&x, a, 8);
        memcpy(&y, b, 8);
        if (x != y) return uint32_t(b - from) + uint32_t(std::countr_zero(x ^ y)) / 8;
        a += 8, b += 8;
    }
    while (b < end && *a == *b) a++, b++;
    return uint32_t(b - from);
}

// Roughly how many bits a match saves over telling its bytes one by one.
int gain(uint32_t length, uint32_t told) { return int(std::min(length, 4096u)) * 6 - 6 - int(std::bit_width(told)); }

void steps(const uint8_t* data, uint32_t size, uint32_t stride, std::vector<Step>& out) {
    std::vector<int32_t> last(1 << 15, -1), before(size);
    uint32_t known[AGAIN] = {stride, stride * 2, stride * 4}, from = 0;
    const uint8_t* const end = data + size;
    auto tell = [&](uint32_t distance) {
        for (uint32_t i = 0; i < AGAIN; i++)
            if (known[i] == distance) return i;
        return AGAIN + (distance % stride ? (distance - 1) * 2 + 1 : (distance / stride - 1) * 2);
    };
    auto add = [&](uint32_t at) {
        if (at + 4 > size) return;
        int32_t& head = last[hashed(data + at)];
        before[at] = head;
        head = int32_t(at);
    };
    struct Found {
        uint32_t length = 0, distance = 0;
        int gain = 0;
    };
    auto find = [&](uint32_t at) {
        Found best;
        if (at + SHORTEST > size) return best;
        auto look = [&](uint32_t distance) {
            const uint32_t n = alike(data + at - distance, data + at, end);
            if (n < SHORTEST) return;
            if (int g = gain(n, tell(distance)); g > best.gain) best = {n, distance, g};
        };
        for (uint32_t distance : known)
            if (distance <= at) look(distance);
        int32_t other = last[hashed(data + at)];
        for (int turn = 0; turn < 12 && other >= 0 && best.length < 512; turn++, other = before[size_t(other)]) look(at - uint32_t(other));
        return best;
    };
    for (uint32_t at = 0; at < size;) {
        Found best = find(at);
        add(at);
        if (!best.length) {
            at++;
            continue;
        }
        // One byte later there may be a much longer one.
        if (best.length < 64 && at + 1 < size) {
            Found next = find(at + 1);
            if (next.gain > best.gain + 6) {
                best = next;
                add(++at);
            }
        }
        const uint32_t told = tell(best.distance);
        out.push_back({at - from, best.length, told});
        // The one used last comes first.
        uint32_t place = std::min(told, AGAIN - 1);
        for (; place; place--) known[place] = known[place - 1];
        known[0] = best.distance;
        // Within what is long and even there is nothing new to be found.
        const uint32_t stop = at + best.length, every = best.length > 1024 ? 16 : 1;
        for (uint32_t i = at + 1; i < stop; i += every) add(i);
        at = from = stop;
    }
    if (from < size) out.push_back({size - from, 0, 0});
}

// How many bits the bytes would take one by one.
double weight(const uint8_t* data, size_t size, uint32_t stride) {
    std::vector<uint32_t> times(size_t(stride) * 256);
    for (size_t i = 0; i < size; i += 3) times[(i & (stride - 1)) * 256 + data[i]]++;
    double bits = 0;
    for (uint32_t k = 0; k < stride; k++) {
        double all = 0;
        for (uint32_t v = 0; v < 256; v++) all += times[k * 256 + v];
        for (uint32_t v = 0; v < 256; v++)
            if (uint32_t n = times[k * 256 + v]) bits -= n * std::log2(n / all);
    }
    return bits;
}

void piece(const uint8_t* data, uint32_t size, uint32_t stride, std::vector<uint8_t>& out) {
    const size_t head = out.size();
    // Texels often differ little from the one in front.
    std::vector<uint8_t> differences;
    if (stride == 4 && size > 4) {
        differences.assign(data, data + size);
        for (uint32_t i = 4; i < size; i++) differences[i] = uint8_t(data[i] - data[i - 4]);
        if (weight(differences.data(), size, 4) < weight(data, size, 4) * 0.9) data = differences.data();
        else differences.clear();
    }
    std::vector<Step> all;
    steps(data, size, stride, all);
    std::vector<Codes> bytes(stride, Codes(256));
    Codes news(SLOTS), agains(SLOTS), distances(SLOTS);
    uint32_t at = 0;
    for (auto& s : all) {
        news.times[slotOf(s.bytes).kind]++;
        for (uint32_t i = 0; i < s.bytes; i++, at++) bytes[at & (stride - 1)].times[data[at]]++;
        if (!s.again) break;
        agains.times[slotOf(s.again - SHORTEST).kind]++;
        distances.times[slotOf(s.distance).kind]++;
        at += s.again;
    }
    out.resize(head + 8);
    memcpy(&out[head + 4], &size, 4);
    Writer w{out};
    w.put(stride - 1, 4);
    w.put(!differences.empty(), 1);
    for (Codes* c : {&news, &agains, &distances}) c->make(), c->tell(w);
    for (auto& c : bytes) c.make(), c.tell(w);
    auto number = [&](const Codes& c, uint32_t v) {
        const Slot s = slotOf(v);
        c.put(w, s.kind);
        w.put(s.rest, s.bits);
    };
    at = 0;
    for (auto& s : all) {
        number(news, s.bytes);
        for (uint32_t i = 0; i < s.bytes; i++, at++) bytes[at & (stride - 1)].put(w, data[at]);
        if (!s.again) break;
        number(agains, s.again - SHORTEST);
        number(distances, s.distance);
        at += s.again;
    }
    w.end();
    const uint32_t length = uint32_t(out.size() - head - 4);
    memcpy(&out[head], &length, 4);
}

// ================ Reading ================

struct Reader {
    const uint8_t *at, *end;
    uint64_t held = 0;
    uint32_t count = 0;
    bool over = false;

    // At least 56 bits, or all there are.
    void fill() {
        if (end - at >= 8) {
            uint64_t more;
            memcpy(&more, at, 8);
            held |= more << count;
            at += (63 - count) >> 3;
            count |= 56;
            return;
        }
        while (count <= 56) {
            // Behind the end there are zeros; whoever reads many of them has gone wrong.
            if (at < end) held |= uint64_t(*at) << count;
            else if (at - end > 16) over = true;
            at++;
            count += 8;
        }
    }
    uint32_t take(uint32_t bits) {
        const uint32_t v = uint32_t(held) & ((1u << bits) - 1);
        held >>= bits;
        count -= bits;
        return v;
    }
};

struct Table {
    uint16_t entries[1 << LONGEST];  // the kind, and in the lowest four bits how long its code is

    bool read(Reader& r, uint32_t kinds) {
        uint8_t length[256] = {};
        for (uint32_t k = 0; k < kinds;) {
            r.fill();
            length[k++] = uint8_t(r.take(4));
            if (length[k - 1] > LONGEST) return false;
            if (!length[k - 1]) k += r.take(4);
            if (k > kinds || r.over) return false;
        }
        memset(entries, 0, sizeof entries);
        uint32_t next = 0;
        for (uint32_t l = 1; l <= LONGEST; l++, next <<= 1)
            for (uint32_t k = 0; k < kinds; k++) {
                if (length[k] != l) continue;
                if (next >> l) return false;
                uint32_t turned = 0;
                for (uint32_t i = 0; i < l; i++) turned |= (next >> i & 1) << (l - 1 - i);
                for (; turned < 1u << LONGEST; turned += 1u << l) entries[turned] = uint16_t(k << 4 | l);
                next++;
            }
        return true;
    }
    uint32_t take(Reader& r) const {
        const uint16_t e = entries[r.held & ((1u << LONGEST) - 1)];
        r.over |= !(e & 15);
        r.held >>= e & 15;
        r.count -= e & 15;
        return e >> 4;
    }
    uint32_t number(Reader& r) const {
        r.fill();
        const uint32_t kind = take(r);
        if (kind < 8) return kind;
        const uint32_t bits = (kind - 8) / 4 + 1;
        return (4 + (kind & 3)) << bits | r.take(bits);
    }
};

struct Tables {
    Table news, agains, distances, bytes[16];
};

bool unpiece(const uint8_t* from, size_t length, uint8_t* to, size_t wanted, Tables& t) {
    uint32_t size;
    if (length < 4) return false;
    memcpy(&size, from, 4);
    if (size > PIECE || size < wanted) return false;
    Reader r{from + 4, from + length};
    r.fill();
    const uint32_t stride = r.take(4) + 1;
    const bool differences = r.take(1);
    if (!std::has_single_bit(stride)) return false;
    if (!t.news.read(r, SLOTS) || !t.agains.read(r, SLOTS) || !t.distances.read(r, SLOTS)) return false;
    for (uint32_t i = 0; i < stride; i++)
        if (!t.bytes[i].read(r, 256)) return false;
    uint32_t known[AGAIN] = {stride, stride * 2, stride * 4}, at = 0;
    while (at < size) {
        uint32_t bytes = t.news.number(r);
        if (bytes > size - at || r.over) return false;
        for (; bytes >= 4; bytes -= 4, at += 4) {
            r.fill();
            to[at] = uint8_t(t.bytes[at & (stride - 1)].take(r));
            to[at + 1] = uint8_t(t.bytes[(at + 1) & (stride - 1)].take(r));
            to[at + 2] = uint8_t(t.bytes[(at + 2) & (stride - 1)].take(r));
            to[at + 3] = uint8_t(t.bytes[(at + 3) & (stride - 1)].take(r));
        }
        r.fill();
        for (; bytes; bytes--, at++) to[at] = uint8_t(t.bytes[at & (stride - 1)].take(r));
        if (at == size) break;
        uint32_t again = t.agains.number(r) + SHORTEST;
        const uint32_t told = t.distances.number(r);
        const uint32_t distance = told < AGAIN ? known[told] : (told - AGAIN) & 1 ? (told - AGAIN) / 2 + 1 : ((told - AGAIN) / 2 + 1) * stride;
        if (r.over || !distance || distance > at || again > size - at) return false;
        for (uint32_t place = std::min(told, AGAIN - 1); place; place--) known[place] = known[place - 1];
        known[0] = distance;
        uint8_t* out = to + at;
        const uint8_t* in = out - distance;
        at += again;
        if (distance >= 16) {
            for (; again >= 16; again -= 16, in += 16, out += 16) memcpy(out, in, 16);
        }
        for (; again; again--) *out++ = *in++;
    }
    if (differences)
        for (uint32_t i = 4; i < size; i++) to[i] = uint8_t(to[i] + to[i - 4]);
    return !r.over;
}

}  // namespace

std::vector<uint8_t> squeeze(const uint8_t* data, size_t size, uint32_t stride) {
    std::vector<uint8_t> out;
    for (size_t at = 0; at < size; at += PIECE) {
        const uint32_t part = uint32_t(std::min(PIECE, size - at));
        const size_t head = out.size();
        piece(data + at, part, stride, out);
        // For little less it is not worth taking apart again.
        if (out.size() - head < part - part / 12) continue;
        const uint32_t length = part | PLAIN;
        out.resize(head + 4 + part);
        memcpy(&out[head], &length, 4);
        memcpy(&out[head + 4], data + at, part);
    }
    return out;
}

bool spread(const uint8_t* from, size_t length, size_t start, uint8_t* to, size_t size) {
    std::vector<uint8_t> aside;
    std::unique_ptr<Tables> tables;
    const uint8_t* const end = from + length;
    for (size_t at = 0; size; at += PIECE) {
        uint32_t head;
        if (size_t(end - from) < 4) return false;
        memcpy(&head, from, 4);
        from += 4;
        const uint32_t bytes = head & ~PLAIN;
        if (size_t(end - from) < bytes) return false;
        const uint8_t* in = from;
        from += bytes;
        if (at + PIECE <= start) continue;
        const size_t skip = start - at, wanted = std::min(PIECE - skip, size);
        if (head & PLAIN) {
            if (skip + wanted > bytes) return false;
            memcpy(to, in + skip, wanted);
        } else {
            if (!tables) tables = std::make_unique<Tables>();
            aside.resize(PIECE);
            if (!unpiece(in, bytes, aside.data(), skip + wanted, *tables)) return false;
            memcpy(to, aside.data() + skip, wanted);
        }
        to += wanted;
        start += wanted;
        size -= wanted;
    }
    return true;
}

}  // namespace gd
