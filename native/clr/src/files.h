// Files, as the class library asks for them: errors are the numbers Windows has for them.
#pragma once
#include "system.h"

namespace clr::sys::files {

struct Stat { i32 attributes; i64 length, made, used, written; };
enum Error : i32 { FINE = 0, NO_FILE = 2, NO_PATH = 3, DENIED = 5, BAD_HANDLE = 6, NO_MORE = 18, SHARED = 32, EXISTS = 80, BAD_VALUE = 87, FULL = 112, BAD_NAME = 123, NOT_EMPTY = 145, ALREADY = 183, OTHER = 1117 };
enum : i32 { READ_ONLY = 1, FOLDER = 16, NORMAL = 128, LINK = 1024 };

bool makeFolder(const char16* path, i32* error);
bool removeFolder(const char16* path, i32* error);
std::u16string currentFolder(i32* error);
bool setCurrentFolder(const char16* path, i32* error);
bool move(const char16* from, const char16* to, i32* error);
bool copy(const char16* from, const char16* to, bool over, i32* error);
bool remove(const char16* path, i32* error);
bool replace(const char16* with, const char16* path, const char16* backup, bool ignore, i32* error);
i32 attributes(const char16* path, i32* error);                 // -1 when there is no such file
bool setAttributes(const char16* path, i32 attributes, i32* error);
bool stat(const char16* path, Stat* out, i32* error);
i32 kind(Handle file, i32* error);                              // 1 a file, 2 a terminal, 3 a pipe
Handle findFirst(const char16* pattern, std::u16string& name, i32* attributes, i32* error);
bool findNext(Handle find, std::u16string& name, i32* attributes, i32* error);
bool findClose(Handle find);

Handle open(const char16* path, i32 mode, i32 access, i32 share, i32 options, i32* error);
bool close(Handle file, i32* error);
i32 read(Handle file, void* to, i32 count, i32* error);
i32 write(Handle file, const void* from, i32 count, i32* error);
i64 seek(Handle file, i64 offset, i32 from, i32* error);
bool flush(Handle file, i32* error);
i64 length(Handle file, i32* error);
bool setLength(Handle file, i64 length, i32* error);
bool setTimes(Handle file, i64 made, i64 used, i64 written, i32* error);
bool lock(Handle file, i64 from, i64 count, bool on, i32* error);
Handle standard(int which);
bool pipe(Handle* read, Handle* write, i32* error);
bool duplicate(Handle fromProcess, Handle from, Handle toProcess, Handle* to, i32 access, i32 inherit, i32 options, i32* error);
std::string temporaryFolder();

// Files that are read as memory. Errors here have numbers of their own.
struct Mapping;
struct View;
enum MappingError : i32 { NEEDS_SIZE = 1, SMALLER = 2, MISSING = 3, THERE = 4, NOT_OPENED = 6, NEEDS_ROOM = 7, BAD_MODE = 8, NOT_MAPPED = 9, REFUSED = 10 };
enum MappingAccess : i32 { READ_WRITE, READ, WRITE, COPY, READ_RUN, READ_WRITE_RUN };
Mapping* openMapping(const char16* path, i32 mode, const char16* name, i64* capacity, i32 access, i32* error);
Mapping* openMapping(Handle file, i64* capacity, i32 access, i32* error);
void closeMapping(Mapping* mapping);
i32 openView(Mapping* mapping, i64 offset, i64* size, i32 access, View** view, void** at);
void flushView(View* view);
bool closeView(View* view);
bool diskSpace(const char16* path, u64* available, u64* total, u64* free, i32* error);
u32 driveKind(const char16* root);
std::string driveFormat(const char16* root);

} // namespace clr::sys::files
