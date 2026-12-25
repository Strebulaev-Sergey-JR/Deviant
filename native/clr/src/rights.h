// Who is at work, and who else may read a file.
#pragma once
#include "system.h"

namespace clr::sys::rights {

// A token is the right to act as a user. The one of the program itself is not to be closed.
i64 ownToken();
i64 copyToken(i64 token);
bool closeToken(i64 token);
bool actAs(i64 token);
bool actAsOneself();
std::u16string userOf(i64 token);

bool canProtect(const char16* path);                      // whether the disk keeps who may read
bool protect(const char16* path, bool everyoneReads);     // only the user may change it, or even read it
bool isProtected(const char16* path, bool everyoneReads);

} // namespace clr::sys::rights
