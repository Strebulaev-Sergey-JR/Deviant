// Connections to other machines. All numbers and layouts are those of Windows, which the class
// library has as well.
#pragma once
#include "system.h"

namespace clr::sys::net {

using Socket = i64;
constexpr Socket NONE = -1;
enum Error : i32 { INTERRUPTED = 10004, INVALID = 10022, WOULD_BLOCK = 10035, NO_OPTION = 10042, NO_FAMILY = 10047, TIMED_OUT = 10060 };
enum : i32 { OF_SOCKET = 0xFFFF, OF_IP = 0, OF_IPV6 = 41 };                         // what an option is for
enum : i32 { LINGER = 0x80, SEND_TIMEOUT = 0x1005, RECEIVE_TIMEOUT = 0x1006, FAILURE = 0x1007 };  // options of a socket
enum : i32 { IPV4 = 2, IPV6 = 23 };

i32 lastError();                                          // of this thread
Socket open(i32 family, i32 type, i32 protocol);
bool close(Socket socket);
bool setBlocking(Socket socket, bool on);
bool available(Socket socket, u32* bytes);
bool bind(Socket socket, const u8* address, i32 size);
bool listen(Socket socket, i32 most);
Socket accept(Socket socket);
bool connect(Socket socket, const u8* address, i32 size);
bool addressOf(Socket socket, bool other, u8* address, i32* size);
bool shutdown(Socket socket, i32 how);
bool disconnect(Socket socket, bool reuse);

struct Piece { u32 size; u8* at; };
// Without an address for a socket that is connected. How many bytes it were, or -1.
i32 receive(Socket socket, const Piece* pieces, i32 count, i32 flags, u8* from, i32* size);
i32 send(Socket socket, const Piece* pieces, i32 count, i32 flags, const u8* to, i32 size);

bool getOption(Socket socket, i32 level, i32 name, void* to, i32* size);
bool setOption(Socket socket, i32 level, i32 name, const void* from, i32 size);
i32 control(Socket socket, u32 code, const void* from, i32 size, void* to, i32 room);  // how many bytes came, or -1

// Waits until something can be done, or the time is over. How many sockets that is, or -1.
enum Event : u8 { READ = 1, WRITE = 2, FAILED = 4 };
struct Watch { Socket socket; u8 wanted, got; };
i32 watch(Watch* all, size_t count, i32 milliseconds);

struct Host { std::string name; std::vector<std::string> addresses; };
enum : i32 { ONLY_IPV4 = 1, ONLY_IPV6 = 2, ONLY_CONFIGURED = 8 };
bool lookUp(const std::string& name, i32 hint, Host& out);
bool nameOf(const std::string& address, std::string& out);
std::string ownName();

} // namespace clr::sys::net
