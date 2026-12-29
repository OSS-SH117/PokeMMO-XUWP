// The client's links to the system, adapted in memory: the client sees its own folder, creates no process,
// and its exit, library and file requests are recorded.
#pragma once
#include <string>

#include "../src/platform.h"

namespace hooks {

// Call once the client is loaded, before it starts. On failure, run nothing.
bool install(std::string& cause);
// Last resort for exceptions that nobody handled.
void installFilter();
// Runs the client on the calling thread, guarded by the same filter.
void execute(int(__cdecl* entry)());
size_t openedFiles();

}  // namespace hooks
