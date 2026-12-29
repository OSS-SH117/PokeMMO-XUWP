// Shared state of a client run: how it ends, and what it asked for along the way.
#pragma once
#include <string>

#include "../src/image_loader.h"
#include "../src/platform.h"

namespace session {

enum class Ending { Running, ClientExit, Exception, NoWindow, Frozen };

void prepare();                                            // creates the event that waitForEnd() waits for
void endSession(Ending ending, const std::string& cause);  // only the first call counts
bool waitForEnd(DWORD millisecs);                          // true if the run has ended
Ending ending();
void requestRestart();                            // the game wanted to restart itself
bool restartWasRequested();
std::string cause();

// Blocks the calling thread forever: the client must not go on while the report is being written.
[[noreturn]] void freeze();

Module& client();                    // PokeMMO.exe in memory
std::wstring clientFolder();         // on the USB drive if it holds the client, otherwise LocalState\client
bool clientIsOnUsb();
void useLocalClient();               // gives up on the USB drive for this run
std::string shortPath(const std::wstring& filePath);  // without the beginning shared by all LocalState paths

// Writes the line only once per run, and preserves GetLastError for the client.
void noteOnce(const std::string& text);

}  // namespace session
