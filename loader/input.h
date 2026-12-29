// Mouse and keyboard from the gamepad, for the game screens that do not support it.
// L3 shows or hides a cursor, R3 opens or closes the console keyboard. The game thinks it has a real mouse.
// These two clicks are never passed to the game; while the cursor or keyboard is in use, it sees an idle gamepad.
#pragma once
#include <map>
#include <string>

#include "../src/platform.h"

namespace input {

// Call once SDL is loaded.
void prepare(HMODULE sdl);
// The game window, nullptr when it closes. Call on the window's thread.
void window(void* f);
// Reads the gamepad and sends mouse events to SDL.
void refresh();
// True if the game must not see this event. May modify it.
bool filterEvent(void* event);
// Draws the cursor, just before the frame is presented.
void draw();
// Direct-read functions the game must receive instead of SDL's own.
const std::map<std::string, void*>& functions();

}  // namespace input
