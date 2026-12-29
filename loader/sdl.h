// SDL3-UWP and Mesa, taken from the package. SDL owns the window and runs the game on its thread.
// Some functions are watched: they go to the real SDL, except opening links and programs.
#pragma once
#include <cstdint>
#include <string>

#include "../src/platform.h"

namespace sdl {

bool loadAll(std::string& cause);
// Creates the UWP app and calls `mainFunction` on the window's thread. Does not normally return.
int runApp(int (*mainFunction)(int, char**));

HMODULE moduleHandle();  // SDL3.dll from the package
HMODULE opengl();        // Mesa's opengl32.dll
// SDL function requested by the game: the real one, or its watched version.
void* address(const char* name);

struct Snapshot {
    uint64_t opening = 0;       // GetTickCount64 when the window was created, 0 if none
    uint64_t lastRead = 0; // last time the game read its events
    uint64_t images = 0;
};
Snapshot state();

}  // namespace sdl
