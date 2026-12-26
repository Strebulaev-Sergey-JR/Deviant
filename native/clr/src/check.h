// Whether our engine can run a game, found out by compiling all of the game before it starts. What
// comes out of that is kept, so that it is done once for each version of a game.
#pragma once
#include "types.h"

namespace clr {

struct Report {
    u32 compiled = 0;
    Method* now = nullptr;                  // the one that is looked at
    std::vector<std::string> failed;        // methods with the reason
    std::vector<std::string> absent;        // functions of the engine that are not there
};
void compileAll(Assembly* assembly, Report& report);  // the code is used at once

// Makes two files in a folder: "code" with the compiled game, and "verdict", whose first line is
// "yes" or "no" and which goes on with the reasons and with what was done.
bool prepareGame(const char* managed, const char* player, const char* folder);

} // namespace clr
