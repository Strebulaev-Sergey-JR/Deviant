#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include "rights.h"

namespace clr::sys::rights {

namespace {

HANDLE of(i64 token) { return reinterpret_cast<HANDLE>(token); }
wchar_t* wide(const char16* text) { return const_cast<wchar_t*>(reinterpret_cast<const wchar_t*>(text)); }
std::vector<u8> userBehind(HANDLE token) {
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<u8> all(size);
    if (!size || !GetTokenInformation(token, TokenUser, all.data(), size, &size)) all.clear();
    return all;
}
bool wellKnown(WELL_KNOWN_SID_TYPE which, u8 (&room)[SECURITY_MAX_SID_SIZE]) { DWORD size = sizeof(room); return CreateWellKnownSid(which, nullptr, room, &size); }

} // namespace

i64 ownToken() {
    HANDLE token = nullptr;
    // The thread may act as somebody else.
    if (!OpenThreadToken(GetCurrentThread(), MAXIMUM_ALLOWED, TRUE, &token)) OpenProcessToken(GetCurrentProcess(), MAXIMUM_ALLOWED, &token);
    return reinterpret_cast<i64>(token);
}
i64 copyToken(i64 token) { HANDLE copy = nullptr; return DuplicateToken(of(token), SecurityImpersonation, &copy) ? reinterpret_cast<i64>(copy) : 0; }
bool closeToken(i64 token) { return CloseHandle(of(token)); }
bool actAs(i64 token) { return ImpersonateLoggedOnUser(of(token)); }
bool actAsOneself() { return RevertToSelf(); }
std::u16string userOf(i64 token) {
    const std::vector<u8> user = userBehind(of(token));
    if (user.empty()) return {};
    wchar_t name[256], domain[256];
    DWORD nameSize = 256, domainSize = 256;
    SID_NAME_USE use;
    if (!LookupAccountSidW(nullptr, reinterpret_cast<const TOKEN_USER*>(user.data())->User.Sid, name, &nameSize, domain, &domainSize, &use)) return {};
    std::u16string all(reinterpret_cast<const char16*>(domain), domainSize);
    if (domainSize) all += u'\\';
    return all.append(reinterpret_cast<const char16*>(name), nameSize);
}

bool canProtect(const char16* path) {
    DWORD flags = 0;
    return GetVolumeInformationW(wide(path), nullptr, 0, nullptr, nullptr, &flags, nullptr, 0) && flags & FILE_PERSISTENT_ACLS;
}
bool protect(const char16* path, bool everyoneReads) {
    const i64 token = ownToken();
    std::vector<u8> user = userBehind(of(token));
    if (token) closeToken(token);
    u8 everyone[SECURITY_MAX_SID_SIZE];
    if (user.empty() || !wellKnown(WinWorldSid, everyone)) return false;
    EXPLICIT_ACCESSW all[2] = {};
    const auto grant = [&](int n, PSID to, DWORD what) {
        all[n].grfAccessPermissions = what;
        all[n].grfAccessMode = SET_ACCESS;
        all[n].grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
        all[n].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        all[n].Trustee.ptstrName = static_cast<LPWSTR>(to);
    };
    grant(0, reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid, GENERIC_ALL);
    grant(1, everyone, GENERIC_READ);
    PACL list = nullptr;
    if (SetEntriesInAclW(everyoneReads ? 2 : 1, all, nullptr, &list)) return false;
    const DWORD code = SetNamedSecurityInfoW(wide(path), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, list, nullptr);
    LocalFree(list);
    return !code;
}
bool isProtected(const char16* path, bool everyoneReads) {
    PACL list = nullptr;
    PSECURITY_DESCRIPTOR about = nullptr;
    if (GetNamedSecurityInfoW(wide(path), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &about)) return false;
    bool good = list;                                    // without a list everyone may do everything
    constexpr DWORD CHANGES = GENERIC_ALL | GENERIC_WRITE | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE | WRITE_DAC | WRITE_OWNER;
    for (DWORD n = 0; good && n < list->AceCount; n++) {
        ACCESS_ALLOWED_ACE* one = nullptr;
        if (!GetAce(list, n, reinterpret_cast<void**>(&one)) || one->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || !one->Mask) continue;
        for (const WELL_KNOWN_SID_TYPE which : {WinWorldSid, WinBuiltinUsersSid, WinAuthenticatedUserSid}) {
            u8 others[SECURITY_MAX_SID_SIZE];
            if (wellKnown(which, others) && EqualSid(&one->SidStart, others) && (!everyoneReads || one->Mask & CHANGES)) good = false;
        }
    }
    LocalFree(about);
    return good;
}

} // namespace clr::sys::rights
#endif
