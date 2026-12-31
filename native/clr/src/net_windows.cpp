#ifdef _WIN32
#include "net.h"

#include <winsock2.h>
#include <mswsock.h>
#include <ws2tcpip.h>

namespace clr::sys::net {

namespace {

SOCKET of(Socket socket) { return SOCKET(socket); }
bool begin() {
    static const bool begun = [] { WSADATA about; return !WSAStartup(MAKEWORD(2, 2), &about); }();
    return begun;
}
// An address may come shorter than Windows wants to have it.
struct Address {
    sockaddr_storage all{};
    int size;
    Address(const u8* from, i32 given) {
        memcpy(&all, from, size_t(std::min<i32>(given, sizeof(all))));
        size = all.ss_family == AF_INET ? int(sizeof(sockaddr_in)) : all.ss_family == AF_INET6 ? int(sizeof(sockaddr_in6)) : given;
    }
    const sockaddr* get() const { return reinterpret_cast<const sockaddr*>(&all); }
};
std::u16string wide(const std::string& text) { return toUtf16(text); }
std::string text(const ADDRINFOW* one) {
    char room[INET6_ADDRSTRLEN] = {};
    const void* const at = one->ai_family == AF_INET ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in*>(one->ai_addr)->sin_addr) : &reinterpret_cast<const sockaddr_in6*>(one->ai_addr)->sin6_addr;
    return inet_ntop(one->ai_family, at, room, sizeof(room)) ? room : "";
}
// The sockets select() is asked about, any number of them.
struct Set {
    std::vector<uptr> all{0};
    void add(Socket socket) { all.push_back(uptr(socket)); *reinterpret_cast<u_int*>(all.data()) = u_int(all.size() - 1); }
    fd_set* get() { return all.size() > 1 ? reinterpret_cast<fd_set*>(all.data()) : nullptr; }
    bool has(Socket socket) const {
        const u_int count = *reinterpret_cast<const u_int*>(all.data());
        for (u_int n = 0; n < count; n++) if (all[n + 1] == uptr(socket)) return true;
        return false;
    }
};

} // namespace

i32 lastError() { return WSAGetLastError(); }
Socket open(i32 family, i32 type, i32 protocol) { return begin() ? Socket(::WSASocketW(family, type, protocol, nullptr, 0, WSA_FLAG_OVERLAPPED)) : NONE; }
bool close(Socket socket) { return !closesocket(of(socket)); }
bool setBlocking(Socket socket, bool on) { u_long value = !on; return !ioctlsocket(of(socket), FIONBIO, &value); }
bool available(Socket socket, u32* bytes) { u_long value = 0; const bool good = !ioctlsocket(of(socket), FIONREAD, &value); *bytes = value; return good; }
bool bind(Socket socket, const u8* address, i32 size) { const Address to(address, size); return !::bind(of(socket), to.get(), to.size); }
bool listen(Socket socket, i32 most) { return !::listen(of(socket), most); }
Socket accept(Socket socket) { return Socket(::accept(of(socket), nullptr, nullptr)); }
bool connect(Socket socket, const u8* address, i32 size) { const Address to(address, size); return !::connect(of(socket), to.get(), to.size); }
bool addressOf(Socket socket, bool other, u8* address, i32* size) {
    int room = *size;
    const bool good = !(other ? getpeername : getsockname)(of(socket), reinterpret_cast<sockaddr*>(address), &room);
    *size = room;
    return good;
}
bool shutdown(Socket socket, i32 how) { return !::shutdown(of(socket), how); }
bool disconnect(Socket socket, bool reuse) {
    GUID which = WSAID_DISCONNECTEX;
    LPFN_DISCONNECTEX function = nullptr;
    DWORD got = 0;
    if (WSAIoctl(of(socket), SIO_GET_EXTENSION_FUNCTION_POINTER, &which, sizeof(which), &function, sizeof(function), &got, nullptr, nullptr)) return false;
    return function(of(socket), nullptr, reuse ? TF_REUSE_SOCKET : 0, 0);
}

i32 receive(Socket socket, const Piece* pieces, i32 count, i32 flags, u8* from, i32* size) {
    static_assert(sizeof(Piece) == sizeof(WSABUF));
    DWORD got = 0, how = DWORD(flags);
    int room = size ? *size : 0;
    const int code = WSARecvFrom(of(socket), reinterpret_cast<WSABUF*>(const_cast<Piece*>(pieces)), DWORD(count), &got, &how, reinterpret_cast<sockaddr*>(from), from ? &room : nullptr, nullptr, nullptr);
    if (size) *size = room;
    return code ? -1 : i32(got);
}
i32 send(Socket socket, const Piece* pieces, i32 count, i32 flags, const u8* to, i32 size) {
    DWORD sent = 0;
    WSABUF* const all = reinterpret_cast<WSABUF*>(const_cast<Piece*>(pieces));
    if (!to) return WSASend(of(socket), all, DWORD(count), &sent, DWORD(flags), nullptr, nullptr) ? -1 : i32(sent);
    const Address where(to, size);
    return WSASendTo(of(socket), all, DWORD(count), &sent, DWORD(flags), where.get(), where.size, nullptr, nullptr) ? -1 : i32(sent);
}

bool getOption(Socket socket, i32 level, i32 name, void* to, i32* size) { int room = *size; const bool good = !getsockopt(of(socket), level, name, static_cast<char*>(to), &room); *size = room; return good; }
bool setOption(Socket socket, i32 level, i32 name, const void* from, i32 size) { return !setsockopt(of(socket), level, name, static_cast<const char*>(from), size); }
i32 control(Socket socket, u32 code, const void* from, i32 size, void* to, i32 room) {
    DWORD got = 0;
    return WSAIoctl(of(socket), code, const_cast<void*>(from), DWORD(size), to, DWORD(room), &got, nullptr, nullptr) ? -1 : i32(got);
}

i32 watch(Watch* all, size_t count, i32 milliseconds) {
    Set reading, writing, failing;
    for (size_t n = 0; n < count; n++) {
        all[n].got = 0;
        if (all[n].wanted & READ) reading.add(all[n].socket);
        if (all[n].wanted & WRITE) writing.add(all[n].socket);
        if (all[n].wanted & (WRITE | FAILED)) failing.add(all[n].socket);     // a connection that did not come about
    }
    const timeval time = {milliseconds / 1000, milliseconds % 1000 * 1000};
    const int code = ::select(0, reading.get(), writing.get(), failing.get(), milliseconds < 0 ? nullptr : &time);
    i32 found = 0;
    if (code < 0) {
        // One of them is closed. The others are asked about again.
        for (size_t n = 0; n < count; n++) {
            int type = 0, size = sizeof(type);
            if (getsockopt(of(all[n].socket), SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&type), &size)) { all[n].got = FAILED; found++; }
        }
        return found ? found : -1;
    }
    if (code) for (size_t n = 0; n < count; n++) {
        Watch& one = all[n];
        if (one.wanted & READ && reading.has(one.socket)) one.got |= READ;
        if (one.wanted & WRITE && writing.has(one.socket)) one.got |= WRITE;
        if (one.wanted & (WRITE | FAILED) && failing.has(one.socket)) one.got |= FAILED;
        found += one.got != 0;
    }
    return found;
}

bool lookUp(const std::string& name, i32 hint, Host& out) {
    if (!begin()) return false;
    ADDRINFOW about{}, *list = nullptr;
    about.ai_family = hint & ONLY_IPV4 ? AF_INET : hint & ONLY_IPV6 ? AF_INET6 : AF_UNSPEC;
    about.ai_socktype = SOCK_STREAM;
    about.ai_flags = AI_CANONNAME | (hint & ONLY_CONFIGURED ? AI_ADDRCONFIG : 0);
    if (GetAddrInfoW(reinterpret_cast<const wchar_t*>(wide(name).c_str()), nullptr, &about, &list)) return false;
    for (const ADDRINFOW* one = list; one; one = one->ai_next) {
        if (one->ai_family != AF_INET && one->ai_family != AF_INET6) continue;
        out.addresses.push_back(text(one));
        if (!out.name.empty()) continue;
        const auto* const real = reinterpret_cast<const char16*>(one->ai_canonname);
        out.name = real ? toUtf8(real, std::char_traits<char16>::length(real)) : out.addresses.back();
    }
    FreeAddrInfoW(list);
    return true;
}
bool nameOf(const std::string& address, std::string& out) {
    sockaddr_in four{};
    sockaddr_in6 six{};
    four.sin_family = AF_INET;
    six.sin6_family = AF_INET6;
    if (!begin()) return false;
    const bool short4 = inet_pton(AF_INET, address.c_str(), &four.sin_addr) == 1;
    if (!short4 && inet_pton(AF_INET6, address.c_str(), &six.sin6_addr) != 1) return false;
    char room[NI_MAXHOST] = {};
    if (short4 ? getnameinfo(reinterpret_cast<sockaddr*>(&four), sizeof(four), room, sizeof(room), nullptr, 0, 0) : getnameinfo(reinterpret_cast<sockaddr*>(&six), sizeof(six), room, sizeof(room), nullptr, 0, 0)) return false;
    out = room;
    return true;
}
std::string ownName() {
    char room[256] = {};
    return begin() && !gethostname(room, sizeof(room)) ? room : "";
}

} // namespace clr::sys::net
#endif
