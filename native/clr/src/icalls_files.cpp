// MonoIO and its neighbours, on top of the system's files.
#include "files.h"
#include "icalls.h"

namespace clr {

namespace {

namespace files = sys::files;
Object* made(const std::u16string& text) { return newString(text.data(), text.size()); }
// Reads and writes of a part of an array, which has to lie within it.
bool within(const Array* array, i32 at, i32 count) { return array && at >= 0 && count >= 0 && u64(at) + u64(count) <= array->length; }

// The library of old players hands paths over as texts, where later ones give their characters.
const char16* path(const String* text) {
    if (!text) raiseNull("path");
    return text->chars;
}
// The names of what a folder holds and a pattern fits, of those whose attributes are the wanted ones.
Array* entries(String* folder, String* pattern, i32 wanted, i32 mask, i32* error) {
    std::vector<std::u16string> all;
    std::u16string name, base(path(folder), size_t(folder->length));
    if (!base.empty() && base.back() != u'/' && base.back() != u'\\') base += sys::WINDOWS ? u'\\' : u'/';
    i32 attributes = 0;
    const sys::Handle find = files::findFirst(path(pattern), name, &attributes, error);
    for (bool more = find != -1; more; more = files::findNext(find, name, &attributes, error)) {
        if (name != u"." && name != u".." && (attributes & mask) == wanted) all.push_back(base + name);
    }
    if (find != -1) files::findClose(find);
    // Neither the end of the list nor nothing that fits is a failure.
    if (*error == 2 || *error == 18) *error = 0;
    Array* const out = newArray(known.string, all.size());
    for (size_t n = 0; n < all.size(); n++) store(&out->items<Object*>()[n], made(all[n]));
    return out;
}

// What the old library is told of a file begins with its name.
struct OlderStat { Object* name; i32 attributes; i64 length, made, used, written; };
bool olderStat(String* at, OlderStat* out, i32* error) {
    files::Stat found;
    if (!files::stat(path(at), &found, error)) return false;
    i32 from = at->length;
    while (from > 0 && at->chars[from - 1] != u'/' && at->chars[from - 1] != u'\\') from--;
    store(&out->name, static_cast<Object*>(newString(at->chars + from, size_t(at->length - from))));
    out->attributes = found.attributes;
    out->length = found.length;
    out->made = found.made;
    out->used = found.used;
    out->written = found.written;
    return true;
}

const Internal older[] = {
    INTERNAL("System.IO.MonoIO::GetFileSystemEntries", (String* folder, String* pattern, i32 wanted, i32 mask, i32* error) -> Array* { return entries(folder, pattern, wanted, mask, error); }),
    INTERNAL("System.IO.MonoIO::GetTempPath", (Object** to) -> i32 { String* const at = newString(files::temporaryFolder()); store(to, static_cast<Object*>(at)); return at->length; }),
    INTERNAL("System.IO.MonoIO::CreateDirectory(string,System.IO.MonoIOError&)", (String* at, i32* error) -> bool { return files::makeFolder(path(at), error); }),
    INTERNAL("System.IO.MonoIO::RemoveDirectory(string,System.IO.MonoIOError&)", (String* at, i32* error) -> bool { return files::removeFolder(path(at), error); }),
    INTERNAL("System.IO.MonoIO::SetCurrentDirectory(string,System.IO.MonoIOError&)", (String* at, i32* error) -> bool { return files::setCurrentFolder(path(at), error); }),
    INTERNAL("System.IO.MonoIO::MoveFile(string,string,System.IO.MonoIOError&)", (String* from, String* to, i32* error) -> bool { return files::move(path(from), path(to), error); }),
    INTERNAL("System.IO.MonoIO::CopyFile(string,string,bool,System.IO.MonoIOError&)", (String* from, String* to, bool over, i32* error) -> bool { return files::copy(path(from), path(to), over, error); }),
    INTERNAL("System.IO.MonoIO::DeleteFile(string,System.IO.MonoIOError&)", (String* at, i32* error) -> bool { return files::remove(path(at), error); }),
    INTERNAL("System.IO.MonoIO::ReplaceFile(string,string,string,bool,System.IO.MonoIOError&)", (String* with, String* at, String* backup, bool ignore, i32* error) -> bool { return files::replace(path(with), path(at), backup ? backup->chars : nullptr, ignore, error); }),
    INTERNAL("System.IO.MonoIO::GetFileAttributes(string,System.IO.MonoIOError&)", (String* at, i32* error) -> i32 { return files::attributes(path(at), error); }),
    INTERNAL("System.IO.MonoIO::SetFileAttributes(string,System.IO.FileAttributes,System.IO.MonoIOError&)", (String* at, i32 attributes, i32* error) -> bool { return files::setAttributes(path(at), attributes, error); }),
    INTERNAL("System.IO.MonoIO::GetFileStat(string,System.IO.MonoIOStat&,System.IO.MonoIOError&)", (String* at, OlderStat* out, i32* error) -> bool { return olderStat(at, out, error); }),
    INTERNAL("System.IO.MonoIO::Open(string,System.IO.FileMode,System.IO.FileAccess,System.IO.FileShare,System.IO.FileOptions,System.IO.MonoIOError&)", (String* at, i32 mode, i32 access, i32 share, i32 options, i32* error) -> sys::Handle { return files::open(path(at), mode, access, share, options, error); }),
};

const Internal all[] = {
    INTERNAL("System.IO.MonoIO::RemapPath", (String*, Object** to) -> bool { *to = nullptr; return false; }),
    INTERNAL("System.IO.MonoIO::CreateDirectory", (const char16* path, i32* error) -> bool { return files::makeFolder(path, error); }),
    INTERNAL("System.IO.MonoIO::RemoveDirectory", (const char16* path, i32* error) -> bool { return files::removeFolder(path, error); }),
    INTERNAL("System.IO.MonoIO::GetCurrentDirectory", (i32* error) -> Object* { return made(files::currentFolder(error)); }),
    INTERNAL("System.IO.MonoIO::SetCurrentDirectory", (const char16* path, i32* error) -> bool { return files::setCurrentFolder(path, error); }),
    INTERNAL("System.IO.MonoIO::MoveFile", (const char16* from, const char16* to, i32* error) -> bool { return files::move(from, to, error); }),
    INTERNAL("System.IO.MonoIO::CopyFile", (const char16* from, const char16* to, bool over, i32* error) -> bool { return files::copy(from, to, over, error); }),
    INTERNAL("System.IO.MonoIO::DeleteFile", (const char16* path, i32* error) -> bool { return files::remove(path, error); }),
    INTERNAL("System.IO.MonoIO::ReplaceFile", (const char16* with, const char16* path, const char16* backup, bool ignore, i32* error) -> bool { return files::replace(with, path, backup, ignore, error); }),
    INTERNAL("System.IO.MonoIO::GetFileAttributes", (const char16* path, i32* error) -> i32 { return files::attributes(path, error); }),
    INTERNAL("System.IO.MonoIO::SetFileAttributes", (const char16* path, i32 attributes, i32* error) -> bool { return files::setAttributes(path, attributes, error); }),
    INTERNAL("System.IO.MonoIO::GetFileType", (sys::Handle file, i32* error) -> i32 { return files::kind(file, error); }),
    INTERNAL("System.IO.MonoIO::FindFirstFile", (const char16* pattern, Object** name, i32* attributes, i32* error) -> sys::Handle {
        std::u16string found;
        const sys::Handle find = files::findFirst(pattern, found, attributes, error);
        if (find != -1) store(name, made(found));
        return find;
    }),
    INTERNAL("System.IO.MonoIO::FindNextFile", (sys::Handle find, Object** name, i32* attributes, i32* error) -> bool {
        std::u16string found;
        if (!files::findNext(find, found, attributes, error)) return false;
        store(name, made(found));
        return true;
    }),
    INTERNAL("System.IO.MonoIO::FindCloseFile", (sys::Handle find) -> bool { return files::findClose(find); }),
    INTERNAL("System.IO.MonoIO::GetFileStat", (const char16* path, files::Stat* out, i32* error) -> bool { return files::stat(path, out, error); }),
    INTERNAL("System.IO.MonoIO::Open", (const char16* path, i32 mode, i32 access, i32 share, i32 options, i32* error) -> sys::Handle { return files::open(path, mode, access, share, options, error); }),
    INTERNAL("System.IO.MonoIO::Cancel_internal", (sys::Handle, i32* error) -> bool { *error = 0; return true; }),
    INTERNAL("System.IO.MonoIO::Close", (sys::Handle file, i32* error) -> bool { return files::close(file, error); }),
    INTERNAL("System.IO.MonoIO::Read", (sys::Handle file, Array* to, i32 at, i32 count, i32* error) -> i32 {
        if (!within(to, at, count)) { *error = files::BAD_VALUE; return 0; }
        return files::read(file, to->data + at, count, error);
    }),
    INTERNAL("System.IO.MonoIO::Write", (sys::Handle file, Array* from, i32 at, i32 count, i32* error) -> i32 {
        if (!within(from, at, count)) { *error = files::BAD_VALUE; return 0; }
        return files::write(file, from->data + at, count, error);
    }),
    INTERNAL("System.IO.MonoIO::Seek", (sys::Handle file, i64 offset, i32 from, i32* error) -> i64 { return files::seek(file, offset, from, error); }),
    INTERNAL("System.IO.MonoIO::Flush", (sys::Handle file, i32* error) -> bool { return files::flush(file, error); }),
    INTERNAL("System.IO.MonoIO::GetLength", (sys::Handle file, i32* error) -> i64 { return files::length(file, error); }),
    INTERNAL("System.IO.MonoIO::SetLength", (sys::Handle file, i64 length, i32* error) -> bool { return files::setLength(file, length, error); }),
    INTERNAL("System.IO.MonoIO::SetFileTime", (sys::Handle file, i64 created, i64 used, i64 written, i32* error) -> bool { return files::setTimes(file, created, used, written, error); }),
    INTERNAL("System.IO.MonoIO::Lock", (sys::Handle file, i64 from, i64 count, i32* error) -> void { files::lock(file, from, count, true, error); }),
    INTERNAL("System.IO.MonoIO::Unlock", (sys::Handle file, i64 from, i64 count, i32* error) -> void { files::lock(file, from, count, false, error); }),
    INTERNAL("System.IO.MonoIO::get_ConsoleInput", () -> sys::Handle { return files::standard(0); }),
    INTERNAL("System.IO.MonoIO::get_ConsoleOutput", () -> sys::Handle { return files::standard(1); }),
    INTERNAL("System.IO.MonoIO::get_ConsoleError", () -> sys::Handle { return files::standard(2); }),
    INTERNAL("System.IO.MonoIO::CreatePipe", (sys::Handle* read, sys::Handle* write, i32* error) -> bool { return files::pipe(read, write, error); }),
    INTERNAL("System.IO.MonoIO::DuplicateHandle", (sys::Handle a, sys::Handle from, sys::Handle b, sys::Handle* to, i32 access, i32 inherit, i32 options, i32* error) -> bool { return files::duplicate(a, from, b, to, access, inherit, options, error); }),
    INTERNAL("System.IO.MonoIO::get_VolumeSeparatorChar", () -> char16 { return sys::WINDOWS ? u':' : u'/'; }),
    INTERNAL("System.IO.MonoIO::get_DirectorySeparatorChar", () -> char16 { return sys::WINDOWS ? u'\\' : u'/'; }),
    INTERNAL("System.IO.MonoIO::get_AltDirectorySeparatorChar", () -> char16 { return u'/'; }),
    INTERNAL("System.IO.MonoIO::get_PathSeparator", () -> char16 { return sys::WINDOWS ? u';' : u':'; }),
    INTERNAL("System.IO.MonoIO::DumpHandles", () -> void {}),
    INTERNAL("System.IO.Path::get_temp_path", () -> Object* { return newString(files::temporaryFolder()); }),
    INTERNAL("System.IO.DriveInfo::GetDiskFreeSpaceInternal", (const char16* path, i32, u64* available, u64* total, u64* free, i32* error) -> bool { return files::diskSpace(path, available, total, free, error); }),
    INTERNAL("System.IO.DriveInfo::GetDriveTypeInternal", (const char16* root, i32) -> u32 { return files::driveKind(root); }),
    INTERNAL("System.IO.DriveInfo::GetDiskFreeSpaceInternal(string,ulong&,ulong&,ulong&,System.IO.MonoIOError&)", (String* path, u64* available, u64* total, u64* free, i32* error) -> bool { return files::diskSpace(path->chars, available, total, free, error); }),
    INTERNAL("System.IO.DriveInfo::GetDriveTypeInternal(string)", (String* root) -> u32 { return files::driveKind(root->chars); }),
    INTERNAL("System.IO.DriveInfo::GetDriveFormat", (String* root) -> Object* { return newString(files::driveFormat(root->chars)); }),
    INTERNAL("System.IO.DriveInfo::GetDriveFormatInternal", (const char16* root, i32) -> Object* { return newString(files::driveFormat(root)); }),
    INTERNAL("System.ConsoleDriver::Isatty", (sys::Handle file) -> bool { i32 error; return files::kind(file, &error) == 2 && sys::isTerminal(file); }),
    INTERNAL("System.ConsoleDriver::InternalKeyAvailable", (i32) -> i32 { return 0; }),
    INTERNAL("System.ConsoleDriver::TtySetup", (String*, String*, Object**, void**) -> bool { return false; }),
    INTERNAL("System.ConsoleDriver::SetEcho", (bool) -> bool { return false; }),
    INTERNAL("System.ConsoleDriver::SetBreak", (bool) -> bool { return false; }),
};

} // namespace

void addFileInternals() { addInternals(older, std::size(older));
    addInternals(all, std::size(all)); }

} // namespace clr
