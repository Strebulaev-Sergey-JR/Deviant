// What a program has asked of shaders and pipelines before, kept on disk, so that all of it can be ready
// the next time before it is asked for.
#pragma once
#include "gpu.h"

#include <string_view>

namespace gd {

class Diary {
public:
    // What an entry is about.
    enum Kind : char { WholePipeline = 'g', Variant = 'v', FixedVertices = 'x', FixedPixels = 'y' };

    // The same for all devices of a program.
    static std::shared_ptr<Diary> open();
    explicit Diary(std::string path);

    // All that was written down of one kind, today or earlier.
    // Those that begin with [front], without it.
    std::vector<std::string> all(Kind kind, std::string_view front = {});
    // Writes down that something was asked for. Costs little when it is known.
    void note(Kind kind, std::string_view what);
    // To the disk, when there is anything new.
    void save();

private:
    // Adds what the file has that is not known here.
    void read();
    struct Entry {
        uint8_t runs = 0;      // since it was last asked for
        bool today = false;
    };
    // What nobody asks for any more is forgotten after so many runs.
    static constexpr uint8_t RUNS = 8;
    static constexpr size_t MOST = 20'000;

    const std::string path_;
    Mutex lock_, saving_;
    std::map<std::string, Entry, std::less<>> entries_;
    bool fresh_ = false;
};

}  // namespace gd
