// Tools menu, opened by holding the Menu button (Start) while the app launches, or when there is no client yet. It runs before the client is loaded, and the app closes
// after it: a normal launch therefore creates no other window than the game's.
// To add a tool: write its function in menu.cpp, then add a line to the list in menu::run().
#pragma once
#include <string>

namespace menu {

// True if Menu is held. Waits for the console to announce a gamepad, 1.5 seconds at most. Call on the window's thread.
bool requested();
// Shows the menu until the player closes it, and returns what was done, for the report. Call on the window's thread.
std::string run(const std::string& version);

}  // namespace menu
