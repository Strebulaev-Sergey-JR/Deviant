#ifndef _WIN32
// Users are numbers here, and those are their tokens.
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

#include "rights.h"

namespace clr::sys::rights {

namespace {
std::string narrow(const char16* path) { return toUtf8(path, std::char_traits<char16>::length(path)); }
}

i64 ownToken() { return geteuid(); }
i64 copyToken(i64 token) { return token; }
bool closeToken(i64) { return true; }
bool actAs(i64 token) { return !seteuid(uid_t(token)); }
bool actAsOneself() { return !seteuid(getuid()); }
std::u16string userOf(i64 token) { const passwd* const user = getpwuid(uid_t(token)); return toUtf16(user ? user->pw_name : std::to_string(token)); }

bool canProtect(const char16*) { return true; }
bool protect(const char16* path, bool everyoneReads) {
    const std::string at = narrow(path);
    struct stat about;
    if (stat(at.c_str(), &about)) return false;
    const mode_t mode = everyoneReads ? 0644 : 0600;
    return !chmod(at.c_str(), S_ISDIR(about.st_mode) ? mode | (mode & 0444) >> 2 : mode);
}
bool isProtected(const char16* path, bool everyoneReads) {
    struct stat about;
    return !stat(narrow(path).c_str(), &about) && !(about.st_mode & (everyoneReads ? 022 : 077));
}

} // namespace clr::sys::rights
#endif
