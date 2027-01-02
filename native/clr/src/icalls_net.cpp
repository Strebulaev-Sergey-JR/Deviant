// Connections to other machines, as the class library asks for them. The functions have two names:
// the distribution's library and that of games end them differently.
#include <algorithm>

#include "files.h"
#include "icalls.h"
#include "locks.h"
#include "net.h"
#include "rights.h"
#include "threads.h"

namespace clr {

namespace {

using namespace sys::net;

i32 result(bool good) { return good ? 0 : lastError(); }

// ---- Addresses: an object with the bytes, whose first two are the family

struct Address { u8 data[128] = {}; i32 size = sizeof(data); };

Class* addressClass() {
    static Class* const cls = [] {
        Assembly* const system = loadedAssembly("System");
        return system ? findClass(system->image, "System.Net", "SocketAddress") : nullptr;
    }();
    if (!cls) raise("TypeLoadException", "System.Net.SocketAddress");
    return cls;
}
i32 read(Object* from, Address& out) {
    if (!from) raiseNull("address");
    // The old library keeps an address in an array of exactly its length.
    Array* const bytes = get<Array*>(from, CLR_EITHER(addressClass(), "m_Buffer", "data"));
    out.size = std::min<i32>({known.mono2 ? i32(bytes->length) : get<i32>(from, CLR_FIELD(addressClass(), "m_Size")), i32(bytes->length), i32(sizeof(out.data))});
    if (out.size < 2) return NO_FAMILY;
    memcpy(out.data, bytes->data, size_t(out.size));
    const i32 family = out.data[0] | out.data[1] << 8;
    return family == IPV4 ? (out.size >= 8 ? 0 : INVALID) : family == IPV6 ? (out.size >= 28 ? 0 : INVALID) : NO_FAMILY;
}
Object* addressObject(const Address& from, i32* error) {
    const i32 family = from.data[0] | from.data[1] << 8, size = family == IPV4 ? 8 : family == IPV6 ? 28 : 0;
    if (!size) { *error = NO_FAMILY; return nullptr; }
    Object* const made = newObject(addressClass());
    Array* const bytes = newArray(known.u1, known.mono2 ? u64(size) : u64(from.size) + 2);
    memcpy(bytes->data, from.data, size_t(size));
    // Any address of the old kind is told as any address.
    static const u8 ANY[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    if (family == IPV6) { memset(bytes->data + 4, 0, 4); if (!memcmp(bytes->data + 8, ANY, 16)) memset(bytes->data + 8, 0, 16); }
    store(&made->at<Array*>(CLR_EITHER(addressClass(), "m_Buffer", "data")->offset), bytes);
    if (!known.mono2) made->at<i32>(CLR_FIELD(addressClass(), "m_Size")->offset) = size;
    return made;
}

// ---- Calls that may take long. They wait here in steps, so that another thread can end them: by
// closing the socket, or by ending the thread itself.

constexpr i32 STEP = 100;

i32 waitUntil(Socket socket, u8 event, i32 timeout = 0) {
    Thread* const thread = self();
    i32 most = 0, size = sizeof(most);
    if (timeout && !getOption(socket, OF_SOCKET, timeout, &most, &size)) return lastError();
    thread->socketClosed = false;
    const u64 begun = sys::ticks();
    for (;;) {
        Watch one{socket, event, 0};
        const i32 passed = i32(std::min<u64>((sys::ticks() - begun) / 10000, 1u << 30));
        const i32 found = watch(&one, 1, most > 0 ? std::clamp(most - passed, 0, STEP) : STEP);
        if (thread->socketClosed.exchange(false)) return INTERRUPTED;
        checkEnding();
        // What is wrong with it the call itself tells.
        if (found) return 0;
        if (most > 0 && passed >= most) return TIMED_OUT;
    }
}

i64 newSocket(i32 family, i32 type, i32 protocol, i32* error) {
    const Socket made = open(family, type, protocol);
    *error = result(made != NONE);
    return *error ? 0 : made;
}
i64 acceptOne(Socket socket, i32* error, bool blocking) {
    *error = blocking ? waitUntil(socket, READ) : 0;
    if (*error) return 0;
    const Socket made = accept(socket);
    *error = result(made != NONE);
    return *error ? 0 : made;
}
void connectTo(Socket socket, Object* address, i32* error, bool blocking) {
    Address to;
    if ((*error = read(address, to))) return;
    if (!blocking) { *error = result(connect(socket, to.data, to.size)); return; }
    setBlocking(socket, false);
    *error = result(connect(socket, to.data, to.size));
    if (*error == WOULD_BLOCK && !(*error = waitUntil(socket, WRITE))) {
        i32 size = sizeof(*error);
        if (!getOption(socket, OF_SOCKET, FAILURE, error, &size)) *error = lastError();
    }
    setBlocking(socket, true);
}
i32 receiveInto(Socket socket, const Piece* pieces, i32 count, i32 flags, Address* from, i32* error, bool blocking) {
    *error = blocking ? waitUntil(socket, READ, RECEIVE_TIMEOUT) : 0;
    if (*error) return 0;
    const i32 got = receive(socket, pieces, count, flags, from ? from->data : nullptr, from ? &from->size : nullptr);
    *error = result(got >= 0);
    return std::max(got, 0);
}
i32 sendFrom(Socket socket, const Piece* pieces, i32 count, i32 flags, const Address* to, i32* error, bool blocking) {
    *error = blocking ? waitUntil(socket, WRITE, SEND_TIMEOUT) : 0;
    if (*error) return 0;
    const i32 sent = send(socket, pieces, count, flags, to ? to->data : nullptr, to ? to->size : 0);
    *error = result(sent >= 0);
    return std::max(sent, 0);
}
bool sendAll(Socket socket, const u8* from, u64 size, i32* error, bool blocking) {
    while (size) {
        const Piece piece{u32(std::min<u64>(size, 1 << 20)), const_cast<u8*>(from)};
        const i32 sent = sendFrom(socket, &piece, 1, 0, nullptr, error, blocking);
        if (*error) return false;
        from += sent;
        size -= u64(sent);
    }
    return true;
}
bool sendFile(Socket socket, String* name, Array* before, Array* after, i32 flags, i32* error, bool blocking) {
    *error = 0;
    if (!name) return false;
    const std::u16string path(name->chars, size_t(name->length));
    const sys::Handle file = sys::files::open(path.c_str(), 3, 1, 1, 0, error);
    if (file == -1) return false;
    if (before && !sendAll(socket, before->data, before->length, error, blocking)) { i32 none; sys::files::close(file, &none); return false; }
    Array* const room = newArray(known.u1, 1 << 16);
    for (;;) {
        const i32 got = sys::files::read(file, room->data, i32(room->length), error);
        if (got <= 0 || !sendAll(socket, room->data, u64(got), error, blocking)) break;
    }
    i32 none;
    sys::files::close(file, &none);
    if (*error || (after && !sendAll(socket, after->data, after->length, error, blocking))) return false;
    if (flags & 1) shutdown(socket, 2);
    return true;
}

// ---- Which of many sockets have something: three lists with a null behind each

i64 handleOf(Object* socket) {
    Object* const handle = get<Object*>(socket, fieldOf(socket->cls(), "m_Handle"));
    return handle ? get<iptr>(handle, CLR_FIELD(KNOWN("System.Runtime.InteropServices", "SafeHandle"), "handle")) : -1;
}
i32 watchFor(std::vector<Watch>& all, i32 microseconds) {
    const u64 begun = sys::ticks();
    const i32 most = microseconds < 0 ? -1 : microseconds / 1000;
    for (;;) {
        const i32 passed = i32(std::min<u64>((sys::ticks() - begun) / 10000, 1u << 30));
        const i32 found = watch(all.data(), all.size(), most < 0 ? STEP : std::clamp(most - passed, 0, STEP));
        if (found || (most >= 0 && passed >= most)) return found;
        if (self()->ending) return 0;
    }
}
void select(Array** sockets, i32 microseconds, i32* error) {
    *error = 0;
    Array* const all = *sockets;
    Object** const each = all->items<Object*>();
    constexpr u8 KINDS[] = {READ, WRITE, FAILED};
    std::vector<Watch> list;
    std::vector<Object*> chosen;
    u32 kind = 0;
    for (u64 n = 0; n < all->length; n++) {
        if (!each[n]) kind++;
        else if (kind < 3) list.push_back({handleOf(each[n]), KINDS[kind], 0});
    }
    if (kind != 3) { *error = 10014; return; }
    const i32 found = watchFor(list, microseconds);
    if (found < 0) { *error = lastError(); return; }
    size_t at = 0;
    kind = 0;
    for (u64 n = 0; n < all->length; n++) {
        if (!each[n]) { kind++; chosen.push_back(nullptr); }
        else if (list[at++].got & (KINDS[kind] | FAILED)) chosen.push_back(each[n]);
    }
    // They are all held by the array they come from.
    Array* const made = found ? newArrayOf(all->cls(), chosen.size()) : nullptr;
    for (size_t n = 0; made && n < chosen.size(); n++) store(&made->items<Object*>()[n], chosen[n]);
    store(sockets, made);
}
bool pollOne(Socket socket, i32 mode, i32 microseconds, i32* error) {
    std::vector<Watch> one = {{socket, mode == 0 ? READ : mode == 1 ? WRITE : FAILED, 0}};
    const i32 found = watchFor(one, microseconds);
    *error = result(found >= 0);
    return found > 0;
}

// ---- Options

struct Linger { u16 on, seconds; };
constexpr i32 DONT_LINGER = ~LINGER;

Object* number(i32 value) { return box(known.i4, &value); }

void optionObject(Socket socket, i32 level, i32 name, Object** out, i32* error) {
    const bool lingers = level == OF_SOCKET && (name == LINGER || name == DONT_LINGER);
    i32 value = 0, size = sizeof(value);
    *error = result(getOption(socket, level, lingers ? LINGER : name, &value, &size));
    if (*error) return;
    const auto linger = std::bit_cast<Linger>(value);
    if (lingers && name == LINGER) {
        static Class* const cls = findClass(addressClass()->image, "System.Net.Sockets", "LingerOption");
        if (!cls) raise("TypeLoadException", "System.Net.Sockets.LingerOption");
        Object* const made = newObject(cls);
        made->at<u8>(CLR_FIELD(cls, "enabled")->offset) = linger.on != 0;
        made->at<i32>(CLR_FIELD(cls, "lingerTime")->offset) = linger.seconds;
        store(out, made);
        return;
    }
    store(out, number(lingers ? !linger.on : value));
}
void optionBytes(Socket socket, i32 level, i32 name, Array* out, i32* error) {
    i32 size = i32(out->length);
    *error = result(getOption(socket, level, name, out->data, &size));
}
// The bytes of an address of the old kind, or all sixteen of the new. The fields have been renamed once.
void addressBytes(Object* address, u8* out, bool isNew) {
    if (!address) return;
    Class* const cls = address->cls();
    if (isNew) {
        Field* const numbers = findField(cls, "_numbers") ? findField(cls, "_numbers") : fieldOf(cls, "m_Numbers");
        Array* const all = get<Array*>(address, numbers);
        for (u64 n = 0; all && n < 8 && n < all->length; n++) { out[2 * n] = u8(all->items<u16>()[n] >> 8); out[2 * n + 1] = u8(all->items<u16>()[n]); }
    } else {
        Field* const whole = findField(cls, "_addressOrScopeId") ? findField(cls, "_addressOrScopeId") : fieldOf(cls, "m_Address");
        memcpy(out, &address->at<u8>(whole->offset), 4);
    }
}
void setOptionTo(Socket socket, i32 level, i32 name, Object* object, Array* bytes, i32 value, i32* error) {
    if (object) {
        Class* const cls = object->cls();
        if (level == OF_SOCKET && name == LINGER) {
            const Linger linger{u16(object->at<u8>(fieldOf(cls, "enabled")->offset)), u16(object->at<i32>(fieldOf(cls, "lingerTime")->offset))};
            *error = result(setOption(socket, level, name, &linger, sizeof(linger)));
        } else if (level == OF_IP && (name == 12 || name == 13)) {           // a group is joined, or left
            u8 group[8] = {};
            addressBytes(get<Object*>(object, fieldOf(cls, "group")), group, false);
            Object* const own = get<Object*>(object, fieldOf(cls, "localAddress"));
            addressBytes(own, group + 4, false);
            const i32 index = get<i32>(object, fieldOf(cls, "ifIndex"));
            if (!own) for (int n = 0; n < 4; n++) group[4 + n] = u8(index >> (24 - 8 * n));
            *error = result(setOption(socket, level, name, group, sizeof(group)));
        } else if (level == OF_IPV6 && (name == 12 || name == 13)) {
            struct { u8 group[16] = {}; u32 index = 0; } all;
            addressBytes(get<Object*>(object, fieldOf(cls, "m_Group")), all.group, true);
            all.index = u32(get<i64>(object, fieldOf(cls, "m_Interface")));
            *error = result(setOption(socket, level, name, &all, sizeof(all)));
        } else {
            *error = INVALID;
        }
        return;
    }
    if (level == OF_SOCKET && name == DONT_LINGER) {
        if (bytes && bytes->length != 1) { *error = INVALID; return; }
        const Linger linger{u16(bytes ? !bytes->data[0] : !value), 0};
        *error = result(setOption(socket, level, LINGER, &linger, sizeof(linger)));
        return;
    }
    *error = result(bytes ? setOption(socket, level, name, bytes->data, i32(bytes->length)) : setOption(socket, level, name, &value, sizeof(value)));
}
i32 controlWith(Socket socket, i32 code, Array* in, Array* out, i32* error) {
    *error = 0;
    if (u32(code) == 0x8004667E) return -1;             // whether it blocks is set in another way
    const i32 got = control(socket, u32(code), in ? in->data : nullptr, in ? i32(in->length) : 0, out ? out->data : nullptr, out ? i32(out->length) : 0);
    *error = result(got >= 0);
    return got;
}

// ---- Work that waits for a socket. One thread watches all of them and hands what can go on to the
// pool. Each piece of work wants to read or to write, and is handed over once.

struct Job { Socket socket; u8 event; u32 held; };
std::mutex jobLock;
std::vector<Job> jobs;
Socket bell = NONE;                                    // sends to itself, to wake the thread
bool watching;

void hand(u32 held) {
    Object* const job = handleTarget(held);
    static Method* const queue = findMethod(KNOWN("System.Threading", "ThreadPool"), "UnsafeQueueCustomWorkItem", 2);
    u8 global = 0;
    void* given[] = {job, &global};
    invoke(queue, nullptr, given, nullptr);
    freeHandle(held);
}
void ring() {
    u8 one = 1;
    const Piece piece{1, &one};
    send(bell, &piece, 1, 0, nullptr, 0);
}
bool makeBell() {
    Address own;
    own.data[0] = IPV4;
    own.data[4] = 127;
    own.data[7] = 1;
    own.size = 16;
    bell = open(IPV4, 2, 17);
    return bell != NONE && bind(bell, own.data, own.size) && addressOf(bell, false, own.data, &own.size) && connect(bell, own.data, own.size) && setBlocking(bell, false);
}
void watchAll(void*) {
    Thread* const thread = attach();
    changeState(internalOf(thread), BACKGROUND, 0);
    sys::nameThread("clr sockets");
    std::vector<Watch> list;
    std::vector<u32> ready;
    for (;;) {
        list.assign(1, {bell, READ, 0});
        {
            const std::lock_guard guard(jobLock);
            for (const Job& job : jobs) {
                const auto same = std::find_if(list.begin(), list.end(), [&](const Watch& one) { return one.socket == job.socket; });
                if (same == list.end()) list.push_back({job.socket, job.event, 0});
                else same->wanted |= job.event;
            }
        }
        if (watch(list.data(), list.size(), -1) <= 0) continue;
        if (list[0].got) {
            u8 room[64];
            const Piece piece{sizeof(room), room};
            while (receive(bell, &piece, 1, 0, nullptr, nullptr) > 0) {}
        }
        {
            const std::lock_guard guard(jobLock);
            for (size_t n = 1; n < list.size(); n++) for (const u8 event : {READ, WRITE}) {
                if (!(list[n].got & (event | FAILED))) continue;
                for (size_t at = 0; at < jobs.size();) {
                    if (jobs[at].socket != list[n].socket || jobs[at].event != event) { at++; continue; }
                    ready.push_back(jobs[at].held);
                    jobs.erase(jobs.begin() + long(at));
                    if (!(list[n].got & FAILED)) break;
                }
            }
        }
        for (const u32 held : ready) hand(held);
        ready.clear();
    }
}
void addJob(Socket socket, Object* job) {
    if (!job) raiseNull("job");
    const u32 held = newHandle(job, Hold::Strong);
    bool good = true;
    {
        const std::lock_guard guard(jobLock);
        if (!watching) good = watching = makeBell() && sys::start(watchAll, nullptr, 1 << 20);
        if (good) jobs.push_back({socket, u8(get<i32>(job, CLR_FIELD(job->cls(), "operation"))), held});
    }
    if (!good) { freeHandle(held); raise("OutOfMemoryException"); }
    ring();
}
// Whatever waited for a socket that goes away is told so by trying once more.
void removeJobs(Socket socket) {
    std::vector<u32> ready;
    {
        const std::lock_guard guard(jobLock);
        for (size_t at = 0; at < jobs.size();) {
            if (jobs[at].socket != socket) { at++; continue; }
            ready.push_back(jobs[at].held);
            jobs.erase(jobs.begin() + long(at));
        }
    }
    if (ready.empty()) return;
    ring();
    for (const u32 held : ready) hand(held);
}

// ---- Names

std::string textOf(const String* from) { return from ? toUtf8(from->chars, size_t(from->length)) : std::string(); }

bool tell(const Host& host, Object** name, Object** aliases, Object** addresses) {
    store(name, static_cast<Object*>(newString(host.name)));
    store(aliases, static_cast<Object*>(newArray(known.string, 0)));
    Array* const all = newArray(known.string, host.addresses.size());
    store(addresses, static_cast<Object*>(all));
    for (size_t n = 0; n < host.addresses.size(); n++) store(&all->items<Object*>()[n], static_cast<Object*>(newString(host.addresses[n])));
    return true;
}
bool hostByName(String* name, Object** real, Object** aliases, Object** addresses, i32 hint) {
    Host host;
    const std::string text = textOf(name);
    return lookUp(text.empty() ? ownName() : text, hint, host) && tell(host, real, aliases, addresses);
}
bool hostByAddress(String* address, Object** real, Object** aliases, Object** addresses, i32 hint) {
    Host host;
    std::string name;
    return nameOf(textOf(address), name) && lookUp(name, hint | ONLY_CONFIGURED, host) && tell(host, real, aliases, addresses);
}

#define BOTH(cls, name, ...) INTERNAL(cls "::" name "_internal", __VA_ARGS__), INTERNAL(cls "::" name "_icall", __VA_ARGS__)
#define SOCKET(name, ...) BOTH("System.Net.Sockets.Socket", name, __VA_ARGS__)

// The old library leaves it to the socket itself whether a call waits, and asks with fewer words.
Object* endPoint(iptr socket, bool other, i32* error) {
    Address found;
    *error = result(addressOf(socket, other, found.data, &found.size));
    return *error ? nullptr : addressObject(found, error);
}
// A part of an array, which has to lie within it.
Piece part(Array* array, i32 at, i32 count) {
    if (!array) raiseNull("buffer");
    if (at < 0 || count < 0 || u64(at) + u64(count) > array->length) raise("ArgumentOutOfRangeException");
    return {u32(count), array->data + at};
}
const Internal older[] = {
    INTERNAL("System.Net.Sockets.Socket::Receive_internal(intptr,byte[],int,int,System.Net.Sockets.SocketFlags,int&)", (iptr socket, Array* to, i32 at, i32 count, i32 flags, i32* error) -> i32 { const Piece piece = part(to, at, count); return receiveInto(socket, &piece, 1, flags, nullptr, error, false); }),
    INTERNAL("System.Net.Sockets.Socket::Send_internal(intptr,byte[],int,int,System.Net.Sockets.SocketFlags,int&)", (iptr socket, Array* from, i32 at, i32 count, i32 flags, i32* error) -> i32 { const Piece piece = part(from, at, count); return sendFrom(socket, &piece, 1, flags, nullptr, error, false); }),
    INTERNAL("System.Net.Dns::GetHostByName_internal(string,string&,string[]&,string[]&)", (String* name, Object** real, Object** aliases, Object** addresses) -> bool { return hostByName(name, real, aliases, addresses, 0); }),
    INTERNAL("System.Net.Dns::GetHostByAddr_internal(string,string&,string[]&,string[]&)", (String* address, Object** real, Object** aliases, Object** addresses) -> bool { return hostByAddress(address, real, aliases, addresses, 0); }),
    INTERNAL("System.Net.Sockets.Socket::Connect_internal_real", (iptr socket, Object* address, i32* error) -> void { connectTo(socket, address, error, false); }),
    INTERNAL("System.Net.Sockets.Socket::LocalEndPoint_internal(intptr,int&)", (iptr socket, i32* error) -> Object* { return endPoint(socket, false, error); }),
    INTERNAL("System.Net.Sockets.Socket::RemoteEndPoint_internal(intptr,int&)", (iptr socket, i32* error) -> Object* { return endPoint(socket, true, error); }),
    INTERNAL("System.Net.Sockets.Socket::Receive_internal(intptr,System.Net.Sockets.Socket/WSABUF[],System.Net.Sockets.SocketFlags,int&)", (iptr socket, Array* pieces, i32 flags, i32* error) -> i32 { return receiveInto(socket, pieces->items<Piece>(), i32(pieces->length), flags, nullptr, error, false); }),
    INTERNAL("System.Net.Sockets.Socket::Send_internal(intptr,System.Net.Sockets.Socket/WSABUF[],System.Net.Sockets.SocketFlags,int&)", (iptr socket, Array* pieces, i32 flags, i32* error) -> i32 { return sendFrom(socket, pieces->items<Piece>(), i32(pieces->length), flags, nullptr, error, false); }),
    INTERNAL("System.Net.Sockets.Socket::RecvFrom_internal", (iptr socket, Array* to, i32 at, i32 count, i32 flags, Object** address, i32* error) -> i32 {
        Address from;
        const Piece piece = part(to, at, count);
        const i32 got = receiveInto(socket, &piece, 1, flags, &from, error, false);
        if (!*error) store(address, from.size > 0 ? addressObject(from, error) : nullptr);
        return got;
    }),
    INTERNAL("System.Net.Sockets.Socket::SendTo_internal_real", (iptr socket, Array* from, i32 at, i32 count, i32 flags, Object* address, i32* error) -> i32 {
        Address to;
        if ((*error = read(address, to))) return 0;
        const Piece piece = part(from, at, count);
        return sendFrom(socket, &piece, 1, flags, &to, error, false);
    }),
};

const Internal internals[] = {
    INTERNAL("System.Net.Sockets.Socket::Socket_internal", (Object*, i32 family, i32 type, i32 protocol, i32* error) -> iptr { return iptr(newSocket(family, type, protocol, error)); }),
    INTERNAL("System.Net.Sockets.Socket::Socket_icall", (i32 family, i32 type, i32 protocol, i32* error) -> iptr { return iptr(newSocket(family, type, protocol, error)); }),
    SOCKET("Close", (iptr socket, i32* error) -> void { removeJobs(socket); *error = result(close(socket)); }),
    SOCKET("Blocking", (iptr socket, bool on, i32* error) -> void { *error = result(setBlocking(socket, on)); }),
    SOCKET("Available", (iptr socket, i32* error) -> i32 { u32 bytes = 0; *error = result(available(socket, &bytes)); return *error ? 0 : i32(bytes); }),
    SOCKET("Bind", (iptr socket, Object* address, i32* error) -> void { Address to; if (!(*error = read(address, to))) *error = result(bind(socket, to.data, to.size)); }),
    SOCKET("Listen", (iptr socket, i32 most, i32* error) -> void { *error = result(listen(socket, most)); }),
    SOCKET("Accept", (iptr socket, i32* error, bool blocking) -> iptr { return iptr(acceptOne(socket, error, blocking)); }),
    SOCKET("Connect", (iptr socket, Object* address, i32* error, bool blocking) -> void { connectTo(socket, address, error, blocking); }),
    SOCKET("Disconnect", (iptr socket, bool reuse, i32* error) -> void { *error = result(disconnect(socket, reuse)); }),
    SOCKET("Shutdown", (iptr socket, i32 how, i32* error) -> void { *error = result(shutdown(socket, how)); }),
    SOCKET("LocalEndPoint", (iptr socket, i32, i32* error) -> Object* { Address own; *error = result(addressOf(socket, false, own.data, &own.size)); return *error ? nullptr : addressObject(own, error); }),
    SOCKET("RemoteEndPoint", (iptr socket, i32, i32* error) -> Object* { Address other; *error = result(addressOf(socket, true, other.data, &other.size)); return *error ? nullptr : addressObject(other, error); }),
    SOCKET("Receive", (iptr socket, u8* to, i32 count, i32 flags, i32* error, bool blocking) -> i32 { const Piece piece{u32(count), to}; return receiveInto(socket, &piece, 1, flags, nullptr, error, blocking); }),
    INTERNAL("System.Net.Sockets.Socket::Receive_internal(intptr,System.Net.Sockets.Socket/WSABUF*,int,System.Net.Sockets.SocketFlags,int&,bool)", (iptr socket, const Piece* pieces, i32 count, i32 flags, i32* error, bool blocking) -> i32 { return receiveInto(socket, pieces, count, flags, nullptr, error, blocking); }),
    INTERNAL("System.Net.Sockets.Socket::Receive_array_icall", (iptr socket, const Piece* pieces, i32 count, i32 flags, i32* error, bool blocking) -> i32 { return receiveInto(socket, pieces, count, flags, nullptr, error, blocking); }),
    SOCKET("ReceiveFrom", (iptr socket, u8* to, i32 count, i32 flags, Object** address, i32* error, bool blocking) -> i32 {
        Address from;
        const Piece piece{u32(count), to};
        const i32 got = receiveInto(socket, &piece, 1, flags, &from, error, blocking);
        if (!*error) store(address, from.size > 0 ? addressObject(from, error) : nullptr);
        return got;
    }),
    SOCKET("Send", (iptr socket, u8* from, i32 count, i32 flags, i32* error, bool blocking) -> i32 { const Piece piece{u32(count), from}; return sendFrom(socket, &piece, 1, flags, nullptr, error, blocking); }),
    INTERNAL("System.Net.Sockets.Socket::Send_internal(intptr,System.Net.Sockets.Socket/WSABUF*,int,System.Net.Sockets.SocketFlags,int&,bool)", (iptr socket, const Piece* pieces, i32 count, i32 flags, i32* error, bool blocking) -> i32 { return sendFrom(socket, pieces, count, flags, nullptr, error, blocking); }),
    INTERNAL("System.Net.Sockets.Socket::Send_array_icall", (iptr socket, const Piece* pieces, i32 count, i32 flags, i32* error, bool blocking) -> i32 { return sendFrom(socket, pieces, count, flags, nullptr, error, blocking); }),
    SOCKET("SendTo", (iptr socket, u8* from, i32 count, i32 flags, Object* address, i32* error, bool blocking) -> i32 {
        Address to;
        if ((*error = read(address, to))) return 0;
        const Piece piece{u32(count), from};
        return sendFrom(socket, &piece, 1, flags, &to, error, blocking);
    }),
    SOCKET("SendFile", (iptr socket, String* name, Array* before, Array* after, i32 flags, i32* error, bool blocking) -> bool { return sendFile(socket, name, before, after, flags, error, blocking); }),
    SOCKET("Poll", (iptr socket, i32 mode, i32 microseconds, i32* error) -> bool { return pollOne(socket, mode, microseconds, error); }),
    SOCKET("Select", (Array** sockets, i32 microseconds, i32* error) -> void { select(sockets, microseconds, error); }),
    SOCKET("GetSocketOption_obj", (iptr socket, i32 level, i32 name, Object** out, i32* error) -> void { optionObject(socket, level, name, out, error); }),
    SOCKET("GetSocketOption_arr", (iptr socket, i32 level, i32 name, Array** out, i32* error) -> void { optionBytes(socket, level, name, *out, error); }),
    SOCKET("SetSocketOption", (iptr socket, i32 level, i32 name, Object* object, Array* bytes, i32 value, i32* error) -> void { setOptionTo(socket, level, name, object, bytes, value, error); }),
    SOCKET("IOControl", (iptr socket, i32 code, Array* in, Array* out, i32* error) -> i32 { return controlWith(socket, code, in, out, error); }),
    INTERNAL("System.Net.Sockets.Socket::cancel_blocking_socket_operation", (Object* thread) -> void {
        if (Thread* const other = threadOf(innerOf(thread))) other->socketClosed = true;
    }),
    INTERNAL("System.Net.Sockets.Socket::IsProtocolSupported_internal", (i32) -> bool { return true; }),
    INTERNAL("System.Net.Sockets.Socket::SupportsPortReuse", (i32) -> bool { return true; }),
    BOTH("System.Net.Sockets.SocketException", "WSAGetLastError", () -> i32 { return lastError(); }),
    BOTH("System.Net.Dns", "GetHostByName", (String* name, Object** real, Object** aliases, Object** addresses, i32 hint) -> bool { return hostByName(name, real, aliases, addresses, hint); }),
    BOTH("System.Net.Dns", "GetHostByAddr", (String* address, Object** real, Object** aliases, Object** addresses, i32 hint) -> bool { return hostByAddress(address, real, aliases, addresses, hint); }),
    BOTH("System.Net.Dns", "GetHostName", (Object** name) -> bool { store(name, static_cast<Object*>(newString(ownName()))); return true; }),
    // Who asks, for servers that want to know.
    INTERNAL("System.Security.Principal.WindowsIdentity::GetCurrentToken", () -> iptr { return iptr(sys::rights::ownToken()); }),
    INTERNAL("System.Security.Principal.WindowsIdentity::GetTokenName", (iptr token) -> Object* { const std::u16string name = sys::rights::userOf(token); return newString(name.data(), name.size()); }),
    INTERNAL("System.Security.Principal.WindowsImpersonationContext::DuplicateToken", (iptr token) -> iptr { return iptr(sys::rights::copyToken(token)); }),
    INTERNAL("System.Security.Principal.WindowsImpersonationContext::CloseToken", (iptr token) -> bool { return sys::rights::closeToken(token); }),
    INTERNAL("System.Security.Principal.WindowsImpersonationContext::SetCurrentToken", (iptr token) -> bool { return sys::rights::actAs(token); }),
    INTERNAL("System.Security.Principal.WindowsImpersonationContext::RevertToSelf", () -> bool { return sys::rights::actAsOneself(); }),
    INTERNAL("Mono.Security.Cryptography.KeyPairPersistence::_CanSecure", (const char16* path) -> bool { return sys::rights::canProtect(path); }),
    INTERNAL("Mono.Security.Cryptography.KeyPairPersistence::_ProtectUser", (const char16* path) -> bool { return sys::rights::protect(path, false); }),
    INTERNAL("Mono.Security.Cryptography.KeyPairPersistence::_ProtectMachine", (const char16* path) -> bool { return sys::rights::protect(path, true); }),
    INTERNAL("Mono.Security.Cryptography.KeyPairPersistence::_IsUserProtected", (const char16* path) -> bool { return sys::rights::isProtected(path, false); }),
    INTERNAL("Mono.Security.Cryptography.KeyPairPersistence::_IsMachineProtected", (const char16* path) -> bool { return sys::rights::isProtected(path, true); }),

    INTERNAL("System.IOSelector::Add", (iptr socket, Object* job) -> void { addJob(socket, job); }),
    INTERNAL("System.IOSelector::Remove", (iptr socket) -> void { removeJobs(socket); }),
};

} // namespace

void addNetInternals() { addInternals(older, std::size(older));
    addInternals(internals, std::size(internals)); }

} // namespace clr
