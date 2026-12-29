// Compiled code on disk. All of a game is compiled once, while nobody waits for it, and each start
// after that only copies what it uses and writes the addresses into it.
#pragma once
#include "ir.h"

namespace clr {

// Takes the code from a file from here on. False when it was made by another engine, or for files
// that are not the same any more.
bool openStore(const char* path);
void openStore();                        // the one the app made for this game, if it did
// The game needs something the check before its first start took for not needed, or could not see.
// The verdict is taken back, which the app tells in its report. What it was is kept
// next to it, so that another check by this same engine comes to the same end.
void unserved(const std::string& what);
bool wasUnserved(const char* folder, std::string* what);
Code* storedCode(Method* method, std::vector<u32>& words, std::vector<Fix>& fixes);  // null when it is not there

// What is compiled while the game runs, because the check did not get to it or could not say it ahead,
// is added to a second file, piece by piece, and taken from there at the next start. A game that is
// ended at any moment leaves at most one unfinished piece at its end, which is cut off.
bool keepingCode();                      // whether there is such a file to add to
// The code is as the compiler left it, without the addresses of this start, and was compiled ahead.
void keepCode(const std::vector<u32>& words, const std::vector<Fix>& fixes, const Code& code);

// Making such a file.
// It goes to the disk piece by piece: a large game has far more code than there is room to spare.
class StoreWriter {
public:
    explicit StoreWriter(const char* path);
    ~StoreWriter();                      // what was not finished is removed
    // False when it depends on something that is different each time.
    bool add(const Compiler& compiler, const Code& code);
    bool finish();
    u32 count() const { return u32(methods_.size()); }
    u64 bytes() const { return at_ + data_.size(); }
private:
    void flush();
    std::string path_;
    sys::Handle file_ = -1;
    u64 at_ = 0;
    bool good_ = false;
    struct Entry { u64 hash; u32 at; };
    std::vector<Entry> methods_;
    std::vector<u8> data_;
};

} // namespace clr
