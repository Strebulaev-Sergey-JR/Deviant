// A program of the .NET Framework, which brings no engine of its own: our mscoree (see
// native/clr/mscoree) hands it to the engine here, with the class library that lies in ROOT as
// wine-mono lays it out.
#ifdef _WIN32
#include <algorithm>

#include "marshal.h"
#include "program.h"
#include "types.h"

// After ours: its macros take names that the engine has too.
#include <windows.h>

namespace {

std::string narrow(const wchar_t* text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    std::string all(size > 0 ? size - 1 : 0, 0);
    if (size > 1) WideCharToMultiByte(CP_UTF8, 0, text, -1, all.data(), size, nullptr, nullptr);
    return all;
}

std::wstring wide(const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    std::wstring all(size > 0 ? size - 1 : 0, 0);
    if (size > 1) MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, all.data(), size);
    return all;
}

// The folders inside of one, newest version first.
std::vector<std::string> foldersIn(const std::string& folder) {
    std::vector<std::string> all;
    WIN32_FIND_DATAW found;
    const HANDLE search = FindFirstFileW(wide(folder + "\\*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return all;
    do {
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && found.cFileName[0] != L'.') all.push_back(folder + "\\" + narrow(found.cFileName));
    } while (FindNextFileW(search, &found));
    FindClose(search);
    std::sort(all.rbegin(), all.rend());
    return all;
}

} // namespace

extern "C" int gamedeck_run_program(const wchar_t* root, const wchar_t* path, int count, wchar_t** arguments) {
    const std::string all = narrow(root);
    const std::string library = all + "\\lib\\mono\\4.5";
    // The class library goes first; after it what stands in for the parts of XNA and DirectX.
    clr::searchFolders = {library, library + "\\Facades"};
    for (const std::string& assembly : foldersIn(all + "\\lib\\mono\\gac")) {
        const std::vector<std::string> versions = foldersIn(assembly);
        if (!versions.empty()) clr::searchFolders.push_back(versions.front());
    }
    clr::settingsFolder = all + "\\etc";
    // Where FNA finds SDL and the other libraries that are no .NET ones. The game's own come first.
    SetDllDirectoryW(wide(all + (sizeof(void*) == 4 ? "\\lib\\x86" : "\\lib\\x86_64")).c_str());
    std::vector<std::string> given;
    for (int n = 0; n < count; n++) given.push_back(narrow(arguments[n]));
    std::vector<char*> pointers;
    for (std::string& one : given) pointers.push_back(one.data());
    return clr::runProgram(library.c_str(), narrow(path).c_str(), count, pointers.data());
}
#endif
