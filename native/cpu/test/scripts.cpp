// What the scripts of a game do in each frame, the way a runtime of C# compiles them: small functions
// that stay functions, vectors that go through memory, checks of types and of bounds, calls through
// tables, and many ways into the engine and back.
#include <stdint.h>

#if defined(__clang__)
#define SCRIPT __attribute__((noinline))
#else
#define SCRIPT __attribute__((noipa))
#endif
// The way of Windows: vectors are given back through memory, and ten vector registers belong to the caller.
#if defined(__x86_64__) && !defined(_WIN64)
#define WAY __attribute__((ms_abi))
#else
#define WAY
#endif

namespace {

struct Vector { float x, y, z; };
struct Turn { float x, y, z, w; };
struct Matrix { float at[16]; };

struct Object;
struct Kind { const Kind* const* above; uint32_t depth; };
struct Table {
    const Kind* kind;
    void (WAY* update)(Object*, float);
    uint32_t (WAY* sumOf)(Object*);
    int32_t (WAY* hashOf)(Object*, int32_t);
    bool (WAY* areEqual)(Object*, int32_t, int32_t);
};
struct Object { const Table* table; void* lock; };
template <typename T, int COUNT> struct Array { Object head; void* bounds; uint32_t length; T items[COUNT]; };
struct List { Object head; Array<Object*, 64>* items; uint32_t size, version; };

struct Body { Object head; uint32_t handle; Vector place, speed; float drag; };
struct Spinner { Body body; Turn turn; float around; };
struct Follower { Body body; Body* target; float nearest; };
struct Timer { Object head; float left, each; uint32_t rings; };

struct Entry { int32_t hash, next, key; Object* value; };
struct Dictionary { Object head; Array<int32_t, 67>* buckets; Array<Entry, 64>* entries; Object* comparer; int32_t count, version; };
struct Walk { List* list; uint32_t index, version; Object* now; };

uint32_t seed;
uint32_t random() { return seed = seed * 1664525 + 1013904223; }
float fraction() { return float(random() >> 16) / 65536.0f; }

[[noreturn]] SCRIPT WAY void wrong() { __builtin_trap(); }

// C# works fractions out with twice the digits and rounds what it stores.
inline double wide(float value) {
    double result = value;
#if defined(__x86_64__)
    asm("" : "+x"(result));
#elif defined(__aarch64__)
    asm("" : "+w"(result));
#endif
    return result;
}

inline double root(double value) {
#if defined(__x86_64__)
    asm("sqrtsd %0, %0" : "+x"(value));
#elif defined(__i386__)
    asm("fsqrt" : "+t"(value));
#else
    asm("fsqrt %d0, %d0" : "+w"(value));
#endif
    return value;
}

uint32_t bitsOf(float value) {
    uint32_t bits;
    __builtin_memcpy(&bits, &value, 4);
    return bits;
}

// Every place that holds an object is marked when it changes, for the collector.
uint8_t marks[1 << 12];
template <typename T> inline void put(T** place, T* value) {
    *place = value;
    marks[uintptr_t(place) >> 9 & (sizeof(marks) - 1)] = 1;
}

const Kind* const ABOVE_THING[] = {nullptr};
extern const Kind THING, BODY, SPINNER, FOLLOWER, TIMER;
const Kind* const ABOVE_BODY[] = {&THING};
const Kind* const ABOVE_SPINNER[] = {&THING, &BODY};
const Kind* const ABOVE_FOLLOWER[] = {&THING, &BODY};
const Kind THING = {ABOVE_THING, 0}, BODY = {ABOVE_BODY, 1}, SPINNER = {ABOVE_SPINNER, 2}, FOLLOWER = {ABOVE_FOLLOWER, 2}, TIMER = {ABOVE_BODY, 1};

inline bool isA(const Object* object, const Kind& kind) {
    const Kind* const own = object->table->kind;
    return own == &kind || (own->depth > kind.depth && own->above[kind.depth] == &kind);
}

SCRIPT WAY Object* get(List* list, uint32_t index) {
    if (index >= list->size) wrong();
    Array<Object*, 64>* const items = list->items;
    if (index >= items->length) wrong();
    return items->items[index];
}

SCRIPT WAY void add(List* list, Object* object) {
    if (list->size >= list->items->length) wrong();
    list->version++;
    put(&list->items->items[list->size++], object);
}

SCRIPT WAY bool goOn(Walk* walk) {
    List* const list = walk->list;
    if (walk->version != list->version) wrong();
    if (walk->index >= list->size) return false;
    if (walk->index >= list->items->length) wrong();
    put(&walk->now, list->items->items[walk->index++]);
    return true;
}

// ---- Vectors ----

SCRIPT WAY Vector vector(float x, float y, float z) { return {x, y, z}; }
SCRIPT WAY Vector plus(Vector a, Vector b) { return vector(float(wide(a.x) + wide(b.x)), float(wide(a.y) + wide(b.y)), float(wide(a.z) + wide(b.z))); }
SCRIPT WAY Vector minus(Vector a, Vector b) { return vector(float(wide(a.x) - wide(b.x)), float(wide(a.y) - wide(b.y)), float(wide(a.z) - wide(b.z))); }
SCRIPT WAY Vector times(Vector a, float by) { return vector(float(wide(a.x) * wide(by)), float(wide(a.y) * wide(by)), float(wide(a.z) * wide(by))); }
SCRIPT WAY float dot(Vector a, Vector b) { return float(wide(a.x) * wide(b.x) + wide(a.y) * wide(b.y) + wide(a.z) * wide(b.z)); }
SCRIPT WAY float lengthOf(Vector a) { return float(root(wide(dot(a, a)))); }
SCRIPT WAY float within(float value, float least, float most) { return value < least ? least : value > most ? most : value; }

SCRIPT WAY Turn turned(Turn a, Turn b) {
    return {float(wide(a.w) * wide(b.x) + wide(a.x) * wide(b.w) + wide(a.y) * wide(b.z) - wide(a.z) * wide(b.y)),
        float(wide(a.w) * wide(b.y) + wide(a.y) * wide(b.w) + wide(a.z) * wide(b.x) - wide(a.x) * wide(b.z)),
        float(wide(a.w) * wide(b.z) + wide(a.z) * wide(b.w) + wide(a.x) * wide(b.y) - wide(a.y) * wide(b.x)),
        float(wide(a.w) * wide(b.w) - wide(a.x) * wide(b.x) - wide(a.y) * wide(b.y) - wide(a.z) * wide(b.z))};
}

SCRIPT WAY Matrix product(const Matrix* a, const Matrix* b) {
    Matrix result;
    for (int row = 0; row < 4; row++) for (int column = 0; column < 4; column++) {
        result.at[column * 4 + row] = float(wide(a->at[row]) * wide(b->at[column * 4]) + wide(a->at[4 + row]) * wide(b->at[column * 4 + 1]) +
            wide(a->at[8 + row]) * wide(b->at[column * 4 + 2]) + wide(a->at[12 + row]) * wide(b->at[column * 4 + 3]));
    }
    return result;
}

SCRIPT WAY Vector placed(const Matrix* m, Vector p) {
    return vector(float(wide(m->at[0]) * wide(p.x) + wide(m->at[4]) * wide(p.y) + wide(m->at[8]) * wide(p.z) + wide(m->at[12])),
        float(wide(m->at[1]) * wide(p.x) + wide(m->at[5]) * wide(p.y) + wide(m->at[9]) * wide(p.z) + wide(m->at[13])),
        float(wide(m->at[2]) * wide(p.x) + wide(m->at[6]) * wide(p.y) + wide(m->at[10]) * wide(p.z) + wide(m->at[14])));
}

// ---- What happens in each frame ----

SCRIPT WAY void updateBody(Object* object, float passed) {
    Body* const self = reinterpret_cast<Body*>(object);
    self->place = plus(self->place, times(self->speed, passed));
    self->speed = times(self->speed, within(float(1 - wide(self->drag) * wide(passed)), 0, 1));
    if (lengthOf(self->place) > 20) self->speed = times(self->place, -0.5f);
}

SCRIPT WAY void updateSpinner(Object* object, float passed) {
    updateBody(object, passed);
    Spinner* const self = reinterpret_cast<Spinner*>(object);
    const float half = float(wide(self->around) * wide(passed) * 0.5);
    self->turn = turned(self->turn, {0, half, 0, float(1 - wide(half) * wide(half) * 0.5)});
}

SCRIPT WAY void updateFollower(Object* object, float passed) {
    Follower* const self = reinterpret_cast<Follower*>(object);
    if (self->target && isA(&self->target->head, BODY)) {
        const Vector way = minus(self->target->place, self->body.place);
        const float distance = lengthOf(way);
        if (distance > self->nearest) self->body.speed = plus(self->body.speed, times(way, float(wide(passed) / wide(distance))));
    }
    updateBody(object, passed);
}

SCRIPT WAY void updateTimer(Object* object, float passed) {
    Timer* const self = reinterpret_cast<Timer*>(object);
    self->left = float(wide(self->left) - wide(passed));
    if (self->left > 0) return;
    self->left = float(wide(self->left) + wide(self->each));
    self->rings++;
}

SCRIPT WAY uint32_t sumOfBody(Object* object) {
    const Body* const self = reinterpret_cast<const Body*>(object);
    return bitsOf(self->place.x) * 31 + bitsOf(self->place.y) * 7 + bitsOf(self->place.z);
}
SCRIPT WAY uint32_t sumOfSpinner(Object* object) { return sumOfBody(object) ^ bitsOf(reinterpret_cast<Spinner*>(object)->turn.y); }
SCRIPT WAY uint32_t sumOfTimer(Object* object) { return reinterpret_cast<Timer*>(object)->rings; }
SCRIPT WAY int32_t hashOfNumber(Object*, int32_t key) { return key; }
SCRIPT WAY bool areEqualNumbers(Object*, int32_t a, int32_t b) { return a == b; }

const Table BODIES = {&BODY, updateBody, sumOfBody, hashOfNumber, areEqualNumbers};
const Table SPINNERS = {&SPINNER, updateSpinner, sumOfSpinner, hashOfNumber, areEqualNumbers};
const Table FOLLOWERS = {&FOLLOWER, updateFollower, sumOfBody, hashOfNumber, areEqualNumbers};
const Table TIMERS = {&TIMER, updateTimer, sumOfTimer, hashOfNumber, areEqualNumbers};

Array<Object*, 64> held[2];
List lists[2];
Body bodies[16];
Spinner spinners[16];
Follower followers[16];
Timer timers[16];

void fill() {
    for (int n = 0; n < 2; n++) {
        held[n].length = 64;
        lists[n].items = &held[n];
        lists[n].size = lists[n].version = 0;
    }
    const auto place = [](Body& body, const Table& table, uint32_t handle) {
        body.head.table = &table;
        body.handle = handle;
        body.place = {fraction() * 8 - 4, fraction() * 8 - 4, fraction() * 8 - 4};
        body.speed = {fraction() - 0.5f, fraction() - 0.5f, fraction() - 0.5f};
        body.drag = fraction() / 8;
    };
    for (uint32_t n = 0; n < 16; n++) {
        place(bodies[n], BODIES, n * 4);
        place(spinners[n].body, SPINNERS, n * 4 + 1);
        spinners[n].turn = {0, 0, 0, 1};
        spinners[n].around = fraction() * 3;
        place(followers[n].body, FOLLOWERS, n * 4 + 2);
        followers[n].target = n % 5 ? &spinners[n * 7 % 16].body : nullptr;
        followers[n].nearest = fraction();
        timers[n].head.table = &TIMERS;
        timers[n].left = timers[n].each = fraction() + 0.1f;
        timers[n].rings = 0;
        add(&lists[0], &bodies[n].head);
        add(&lists[0], &spinners[n].body.head);
        add(&lists[0], &followers[n].body.head);
        add(&lists[0], &timers[n].head);
    }
}

uint32_t sumOfAll() {
    uint32_t sum = 0;
    for (uint32_t n = 0; n < lists[0].size; n++) {
        Object* const object = get(&lists[0], n);
        sum = sum * 31 + object->table->sumOf(object);
    }
    return sum;
}

uint32_t objects() {
    fill();
    for (int frame = 0; frame < 60; frame++) {
        for (uint32_t n = 0; n < lists[0].size; n++) {
            Object* const object = get(&lists[0], n);
            object->table->update(object, 1 / 60.0f);
        }
    }
    return sumOfAll();
}

// ---- Lists and dictionaries ----

Array<int32_t, 67> buckets;
Array<Entry, 64> entries;
Object comparer;
Dictionary dictionary;

SCRIPT WAY int32_t find(Dictionary* in, int32_t key) {
    Object* const by = in->comparer;
    const int32_t hash = by->table->hashOf(by, key) & 0x7FFFFFFF;
    const uint32_t bucket = uint32_t(hash % int32_t(in->buckets->length));
    if (bucket >= in->buckets->length) wrong();
    for (int32_t n = in->buckets->items[bucket] - 1; n >= 0;) {
        if (uint32_t(n) >= in->entries->length) wrong();
        const Entry& entry = in->entries->items[n];
        if (entry.hash == hash && by->table->areEqual(by, entry.key, key)) return n;
        n = entry.next;
    }
    return -1;
}

SCRIPT WAY void set(Dictionary* in, int32_t key, Object* value) {
    int32_t n = find(in, key);
    in->version++;
    if (n < 0) {
        n = in->count++;
        if (uint32_t(n) >= in->entries->length) wrong();
        Object* const by = in->comparer;
        const int32_t hash = by->table->hashOf(by, key) & 0x7FFFFFFF;
        int32_t& bucket = in->buckets->items[hash % int32_t(in->buckets->length)];
        in->entries->items[n].hash = hash;
        in->entries->items[n].key = key;
        in->entries->items[n].next = bucket - 1;
        bucket = n + 1;
    }
    put(&in->entries->items[n].value, value);
}

SCRIPT WAY bool tryGet(Dictionary* in, int32_t key, Object** value) {
    const int32_t n = find(in, key);
    if (n < 0) {
        *value = nullptr;
        return false;
    }
    put(value, in->entries->items[n].value);
    return true;
}

SCRIPT WAY int32_t hashOfText(const uint16_t* text, int32_t length) {
    uint32_t one = 5381, two = one;
    for (int32_t n = 0; n < length; n += 2) {
        one = ((one << 5) + one) ^ text[n];
        if (n + 1 < length) two = ((two << 5) + two) ^ text[n + 1];
    }
    return int32_t(one + two * 1566083941);
}

uint32_t tables() {
    fill();
    buckets.length = 67;
    entries.length = 64;
    for (int32_t& bucket : buckets.items) bucket = 0;
    comparer.table = &BODIES;
    dictionary = {{}, &buckets, &entries, &comparer, 0, 0};
    static uint16_t names[64][16];
    static int32_t keys[64];
    for (uint32_t n = 0; n < 64; n++) {
        for (uint16_t& letter : names[n]) letter = uint16_t('a' + (random() >> 24) % 26);
        keys[n] = hashOfText(names[n], int32_t(8 + n % 9));
    }
    uint32_t sum = 0;
    for (int frame = 0; frame < 50; frame++) {
        lists[1].size = 0;
        lists[1].version++;
        Walk walk = {&lists[0], 0, lists[0].version, nullptr};
        for (uint32_t n = 0; goOn(&walk); n++) {
            Object* const object = walk.now;
            if (!isA(object, BODY)) continue;
            set(&dictionary, keys[n % 48], object);
            if (isA(object, FOLLOWER)) add(&lists[1], object);
        }
        for (uint32_t n = 0; n < 64; n++) {
            Object* value;
            if (tryGet(&dictionary, keys[(n * 5 + uint32_t(frame)) % 64], &value)) sum = sum * 31 + reinterpret_cast<Body*>(value)->handle;
        }
        sum += uint32_t(hashOfText(names[frame], 16)) + lists[1].size;
    }
    return sum;
}

// ---- Where things are ----

uint32_t spaces() {
    struct Node { Matrix own, all; int32_t parent; };
    static Node nodes[40];
    for (int n = 0; n < 40; n++) {
        for (int k = 0; k < 16; k++) nodes[n].own.at[k] = k == 15 ? 1 : k % 4 == 3 ? 0 : (fraction() - 0.5f) * (k < 12 ? 1.2f : 6);
        nodes[n].parent = n ? int32_t((random() >> 8) % uint32_t(n)) : -1;
    }
    Vector sum = {0, 0, 0};
    for (int frame = 0; frame < 24; frame++) {
        for (int n = 0; n < 40; n++) {
            Node& node = nodes[n];
            node.own.at[12] = float(wide(node.own.at[12]) + 0.01);
            node.all = node.parent < 0 ? node.own : product(&nodes[node.parent].all, &node.own);
            for (int corner = 0; corner < 4; corner++) sum = plus(sum, placed(&node.all, vector(float(corner & 1), float(corner >> 1), 0)));
        }
    }
    return bitsOf(sum.x) * 31 + bitsOf(sum.y) * 7 + bitsOf(sum.z);
}

// ---- Into the engine and back ----

// What a thread keeps for whoever has to look through its calls.
struct Frame { Frame* before; const void* place; void* stack; };
struct Thread { Frame* last; uint32_t stopped; uint32_t calls; };
Thread mainThread;
Thread* volatile threadOfNow = &mainThread;
SCRIPT WAY Thread* thread() { return threadOfNow; }
SCRIPT WAY void stopHere(Thread* self) { self->stopped = 0; }

struct Inside { uint32_t handle; Object* outside; Vector place; uint8_t changed; };
Inside insides[64];

// The engine works on vectors with registers that belong to whoever called it.
inline void useAll() {
#if defined(__x86_64__)
    asm("" : : : "xmm6", "xmm7", "xmm8", "xmm9");
#endif
}

SCRIPT WAY void readPlace(uint32_t handle, Vector* place) {
    if (handle >= 64 || insides[handle].handle != handle) wrong();
    *place = insides[handle].place;
}
SCRIPT WAY void writePlace(uint32_t handle, const Vector* place) {
    useAll();
    if (handle >= 64 || insides[handle].handle != handle) wrong();
    insides[handle].place = *place;
    insides[handle].changed = 1;
}
void (WAY* volatile const read)(uint32_t, Vector*) = readPlace;
void (WAY* volatile const write)(uint32_t, const Vector*) = writePlace;

template <typename Call> inline void cross(Call call) {
    Thread* const self = thread();
    Frame frame = {self->last, __builtin_return_address(0), __builtin_frame_address(0)};
    self->last = &frame;
    call();
    self->last = frame.before;
    if (self->stopped) stopHere(self);
}

SCRIPT WAY Vector getPlace(Body* self) {
    Vector result = {0, 0, 0};
    cross([&] { read(self->handle, &result); });
    return result;
}
SCRIPT WAY void setPlace(Body* self, Vector place) {
    cross([&] { write(self->handle, &place); });
}

SCRIPT WAY void step(Object* object, float passed) {
    Body* const self = reinterpret_cast<Body*>(object);
    if (!isA(object, BODY)) return;
    setPlace(self, plus(getPlace(self), times(self->speed, passed)));
}

// The engine calls a script: its arguments come as a list of places, and what it throws would be kept.
SCRIPT WAY void invoke(void (WAY* method)(Object*, float), Object* object, void** arguments, Object** thrown) {
    useAll();
    Thread* const self = thread();
    Frame frame = {self->last, __builtin_return_address(0), __builtin_frame_address(0)};
    self->last = &frame;
    self->calls++;
    method(object, *static_cast<float*>(arguments[0]));
    self->last = frame.before;
    *thrown = nullptr;
}

uint32_t borders() {
    fill();
    mainThread = {nullptr, 0, 0};
    for (uint32_t n = 0; n < 64; n++) {
        Object* const object = get(&lists[0], n);
        insides[n] = {n, object, isA(object, BODY) ? reinterpret_cast<Body*>(object)->place : Vector{0, 0, 0}, 0};
    }
    uint32_t sum = 0;
    for (int frame = 0; frame < 60; frame++) {
        float passed = 1 / 60.0f;
        void* arguments[] = {&passed};
        for (Inside& inside : insides) {
            Object* thrown;
            invoke(step, inside.outside, arguments, &thrown);
            if (thrown) wrong();
            sum += inside.changed;
            inside.changed = 0;
        }
    }
    for (const Inside& inside : insides) sum = sum * 31 + bitsOf(inside.place.x) + bitsOf(inside.place.y) * 7;
    return sum + mainThread.calls;
}

}  // namespace

extern "C" uint32_t scripts(uint32_t which) {
    seed = 54321 + which;
    switch (which) {
        case 0: return objects();
        case 1: return tables();
        case 2: return spaces();
        default: return borders();
    }
}
