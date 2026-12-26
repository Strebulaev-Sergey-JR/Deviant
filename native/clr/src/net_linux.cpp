#ifndef _WIN32
// For tests. The numbers are translated to those of Windows and back.
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "net.h"

namespace clr::sys::net {

namespace {

thread_local i32 last;
bool failed() {
    static const std::pair<int, i32> known[] = {{EINTR, 10004}, {EBADF, 10038}, {EACCES, 10013}, {EFAULT, 10014}, {EINVAL, 10022}, {EMFILE, 10024}, {EAGAIN, 10035}, {EINPROGRESS, 10035},
        {EALREADY, 10037}, {ENOTSOCK, 10038}, {EDESTADDRREQ, 10039}, {EMSGSIZE, 10040}, {EPROTOTYPE, 10041}, {ENOPROTOOPT, 10042}, {EPROTONOSUPPORT, 10043}, {ESOCKTNOSUPPORT, 10044},
        {EOPNOTSUPP, 10045}, {EAFNOSUPPORT, 10047}, {EADDRINUSE, 10048}, {EADDRNOTAVAIL, 10049}, {ENETDOWN, 10050}, {ENETUNREACH, 10051}, {ENETRESET, 10052}, {ECONNABORTED, 10053},
        {ECONNRESET, 10054}, {EPIPE, 10058}, {ENOBUFS, 10055}, {EISCONN, 10056}, {ENOTCONN, 10057}, {ETIMEDOUT, 10060}, {ECONNREFUSED, 10061}, {EHOSTDOWN, 10064}, {EHOSTUNREACH, 10065}};
    last = 10050;
    for (const auto& [code, number] : known) if (code == errno) { last = number; break; }
    return false;
}
bool good(int code) { return code >= 0 || failed(); }
i32 errorFrom(int code) { errno = code; if (code) failed(); return code ? last : 0; }

int family(i32 of) { return of == IPV4 ? AF_INET : of == IPV6 ? AF_INET6 : -1; }
struct Address {
    sockaddr_storage all{};
    socklen_t size = 0;
    Address(const u8* from, i32 given) {
        memcpy(&all, from, size_t(std::min<i32>(given, sizeof(all))));
        const int own = family(from[0] | from[1] << 8);
        all.ss_family = sa_family_t(own < 0 ? AF_UNSPEC : own);
        size = own == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in);
    }
    const sockaddr* get() const { return reinterpret_cast<const sockaddr*>(&all); }
};
void toWindows(u8* address) {
    const auto own = *reinterpret_cast<const sa_family_t*>(address);
    address[0] = u8(own == AF_INET6 ? IPV6 : own);
    address[1] = 0;
}
int flagsFrom(i32 flags) { return (flags & 1 ? MSG_OOB : 0) | (flags & 2 ? MSG_PEEK : 0) | (flags & 4 ? MSG_DONTROUTE : 0) | MSG_NOSIGNAL; }

struct Option { i32 level, name; int ownLevel, own; };
const Option options[] = {
    {OF_SOCKET, 1, SOL_SOCKET, SO_DEBUG}, {OF_SOCKET, 2, SOL_SOCKET, SO_ACCEPTCONN}, {OF_SOCKET, 4, SOL_SOCKET, SO_REUSEADDR}, {OF_SOCKET, 8, SOL_SOCKET, SO_KEEPALIVE},
    {OF_SOCKET, 0x10, SOL_SOCKET, SO_DONTROUTE}, {OF_SOCKET, 0x20, SOL_SOCKET, SO_BROADCAST}, {OF_SOCKET, LINGER, SOL_SOCKET, SO_LINGER}, {OF_SOCKET, 0x100, SOL_SOCKET, SO_OOBINLINE},
    {OF_SOCKET, 0x1001, SOL_SOCKET, SO_SNDBUF}, {OF_SOCKET, 0x1002, SOL_SOCKET, SO_RCVBUF}, {OF_SOCKET, SEND_TIMEOUT, SOL_SOCKET, SO_SNDTIMEO}, {OF_SOCKET, RECEIVE_TIMEOUT, SOL_SOCKET, SO_RCVTIMEO},
    {OF_SOCKET, FAILURE, SOL_SOCKET, SO_ERROR}, {OF_SOCKET, 0x1008, SOL_SOCKET, SO_TYPE},
    {OF_IP, 4, IPPROTO_IP, IP_TTL}, {OF_IP, 9, IPPROTO_IP, IP_MULTICAST_IF}, {OF_IP, 10, IPPROTO_IP, IP_MULTICAST_TTL}, {OF_IP, 11, IPPROTO_IP, IP_MULTICAST_LOOP}, {OF_IP, 12, IPPROTO_IP, IP_ADD_MEMBERSHIP}, {OF_IP, 13, IPPROTO_IP, IP_DROP_MEMBERSHIP}, {OF_IP, 14, IPPROTO_IP, IP_MTU_DISCOVER},
    {OF_IPV6, 4, IPPROTO_IPV6, IPV6_UNICAST_HOPS}, {OF_IPV6, 12, IPPROTO_IPV6, IPV6_JOIN_GROUP}, {OF_IPV6, 13, IPPROTO_IPV6, IPV6_LEAVE_GROUP}, {OF_IPV6, 27, IPPROTO_IPV6, IPV6_V6ONLY}, {IPPROTO_TCP, 1, IPPROTO_TCP, TCP_NODELAY}};
const Option* option(i32 level, i32 name) {
    for (const Option& one : options) if (one.level == level && one.name == name) return &one;
    last = NO_OPTION;
    return nullptr;
}
msghdr message(const Piece* pieces, i32 count, std::vector<iovec>& into) {
    for (i32 n = 0; n < count; n++) into.push_back({pieces[n].at, pieces[n].size});
    msghdr all{};
    all.msg_iov = into.data();
    all.msg_iovlen = into.size();
    return all;
}

} // namespace

i32 lastError() { return last; }
Socket open(i32 of, i32 type, i32 protocol) {
    const int made = ::socket(family(of), type | SOCK_CLOEXEC, protocol);
    if (made < 0) { failed(); return NONE; }
    const int on = 1;
    if (type == SOCK_STREAM) setsockopt(made, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));    // as Windows has it by itself
    return made;
}
bool close(Socket socket) { return good(::close(int(socket))); }
bool setBlocking(Socket socket, bool on) { int value = !on; return good(ioctl(int(socket), FIONBIO, &value)); }
bool available(Socket socket, u32* bytes) { return good(ioctl(int(socket), FIONREAD, bytes)); }
bool bind(Socket socket, const u8* address, i32 size) { const Address to(address, size); return good(::bind(int(socket), to.get(), to.size)); }
bool listen(Socket socket, i32 most) { return good(::listen(int(socket), most)); }
Socket accept(Socket socket) { const int made = accept4(int(socket), nullptr, nullptr, SOCK_CLOEXEC); return good(made) ? made : NONE; }
bool connect(Socket socket, const u8* address, i32 size) { const Address to(address, size); return good(::connect(int(socket), to.get(), to.size)); }
bool addressOf(Socket socket, bool other, u8* address, i32* size) {
    auto room = socklen_t(*size);
    if (!good((other ? getpeername : getsockname)(int(socket), reinterpret_cast<sockaddr*>(address), &room))) return false;
    toWindows(address);
    *size = i32(room);
    return true;
}
bool shutdown(Socket socket, i32 how) { return good(::shutdown(int(socket), how)); }
bool disconnect(Socket socket, bool) { return shutdown(socket, SHUT_RDWR); }

i32 receive(Socket socket, const Piece* pieces, i32 count, i32 flags, u8* from, i32* size) {
    std::vector<iovec> into;
    msghdr all = message(pieces, count, into);
    all.msg_name = from;
    all.msg_namelen = from ? socklen_t(*size) : 0;
    const ssize_t got = recvmsg(int(socket), &all, flagsFrom(flags));
    if (from) { *size = i32(all.msg_namelen); if (*size) toWindows(from); }
    return good(int(got)) ? i32(got) : -1;
}
i32 send(Socket socket, const Piece* pieces, i32 count, i32 flags, const u8* to, i32 size) {
    std::vector<iovec> from;
    msghdr all = message(pieces, count, from);
    Address where(to ? to : reinterpret_cast<const u8*>("\0"), to ? size : 2);
    if (to) { all.msg_name = &where.all; all.msg_namelen = where.size; }
    const ssize_t sent = sendmsg(int(socket), &all, flagsFrom(flags));
    return good(int(sent)) ? i32(sent) : -1;
}

bool getOption(Socket socket, i32 level, i32 name, void* to, i32* size) {
    const Option* const which = option(level, name);
    if (!which) return false;
    if (which->own == SO_LINGER && which->ownLevel == SOL_SOCKET) {
        linger value{};
        socklen_t room = sizeof(value);
        if (!good(getsockopt(int(socket), which->ownLevel, which->own, &value, &room))) return false;
        const u16 two[2] = {u16(value.l_onoff), u16(value.l_linger)};
        memcpy(to, two, size_t(std::min<i32>(*size, 4)));
        return true;
    }
    if (level == OF_SOCKET && (name == SEND_TIMEOUT || name == RECEIVE_TIMEOUT)) {
        timeval value{};
        socklen_t room = sizeof(value);
        if (!good(getsockopt(int(socket), which->ownLevel, which->own, &value, &room))) return false;
        *static_cast<i32*>(to) = i32(value.tv_sec * 1000 + value.tv_usec / 1000);
        return true;
    }
    auto room = socklen_t(*size);
    if (!good(getsockopt(int(socket), which->ownLevel, which->own, to, &room))) return false;
    *size = i32(room);
    if (level == OF_SOCKET && name == FAILURE) *static_cast<i32*>(to) = errorFrom(*static_cast<i32*>(to));
    // Twice as much is taken there as was asked for.
    if (level == OF_SOCKET && (name == 0x1001 || name == 0x1002)) *static_cast<i32*>(to) /= 2;
    return true;
}
bool setOption(Socket socket, i32 level, i32 name, const void* from, i32 size) {
    const Option* const which = option(level, name);
    if (!which) return false;
    if (which->own == SO_LINGER && which->ownLevel == SOL_SOCKET) {
        const auto* const two = static_cast<const u16*>(from);
        const linger value{two[0], two[1]};
        return good(setsockopt(int(socket), which->ownLevel, which->own, &value, sizeof(value)));
    }
    if (level == OF_SOCKET && (name == SEND_TIMEOUT || name == RECEIVE_TIMEOUT)) {
        const i32 time = *static_cast<const i32*>(from);
        const timeval value{time / 1000, time % 1000 * 1000};
        return good(setsockopt(int(socket), which->ownLevel, which->own, &value, sizeof(value)));
    }
    return good(setsockopt(int(socket), which->ownLevel, which->own, from, socklen_t(size)));
}
i32 control(Socket, u32, const void*, i32, void*, i32) { last = 10045; return -1; }

i32 watch(Watch* all, size_t count, i32 milliseconds) {
    std::vector<pollfd> list(count);
    for (size_t n = 0; n < count; n++) list[n] = {int(all[n].socket), short((all[n].wanted & READ ? POLLIN : 0) | (all[n].wanted & WRITE ? POLLOUT : 0)), 0};
    const int code = poll(list.data(), count, milliseconds);
    if (code < 0) { failed(); return errno == EINTR ? 0 : -1; }
    for (size_t n = 0; n < count; n++) all[n].got = u8((list[n].revents & POLLIN ? READ : 0) | (list[n].revents & POLLOUT ? WRITE : 0) | (list[n].revents & (POLLERR | POLLHUP | POLLNVAL) ? FAILED : 0));
    return code;
}

bool lookUp(const std::string& name, i32 hint, Host& out) {
    addrinfo about{}, *list = nullptr;
    about.ai_family = hint & ONLY_IPV4 ? AF_INET : hint & ONLY_IPV6 ? AF_INET6 : AF_UNSPEC;
    about.ai_socktype = SOCK_STREAM;
    about.ai_flags = AI_CANONNAME | (hint & ONLY_CONFIGURED ? AI_ADDRCONFIG : 0);
    if (getaddrinfo(name.c_str(), nullptr, &about, &list)) return false;
    for (const addrinfo* one = list; one; one = one->ai_next) {
        if (one->ai_family != AF_INET && one->ai_family != AF_INET6) continue;
        char room[INET6_ADDRSTRLEN] = {};
        const void* const at = one->ai_family == AF_INET ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in*>(one->ai_addr)->sin_addr) : &reinterpret_cast<const sockaddr_in6*>(one->ai_addr)->sin6_addr;
        out.addresses.push_back(inet_ntop(one->ai_family, at, room, sizeof(room)) ? room : "");
        if (out.name.empty()) out.name = one->ai_canonname ? one->ai_canonname : out.addresses.back();
    }
    freeaddrinfo(list);
    return true;
}
bool nameOf(const std::string& address, std::string& out) {
    sockaddr_in four{};
    sockaddr_in6 six{};
    four.sin_family = AF_INET;
    six.sin6_family = AF_INET6;
    char room[NI_MAXHOST] = {};
    if (inet_pton(AF_INET, address.c_str(), &four.sin_addr) == 1) { if (getnameinfo(reinterpret_cast<sockaddr*>(&four), sizeof(four), room, sizeof(room), nullptr, 0, 0)) return false; }
    else if (inet_pton(AF_INET6, address.c_str(), &six.sin6_addr) != 1 || getnameinfo(reinterpret_cast<sockaddr*>(&six), sizeof(six), room, sizeof(room), nullptr, 0, 0)) return false;
    out = room;
    return true;
}
std::string ownName() { char room[256] = {}; return gethostname(room, sizeof(room) - 1) ? "" : room; }

} // namespace clr::sys::net
#endif
