// Relay. mmo64.dll looks up its own Windows functions and does not find them all on Xbox: the game crashes. Two families:
// - the registry: in advapi32.dll, these functions are only forwarders, which mmo64.dll does not follow;
// - the list of running programs: mmo64.dll looks for it in kernelbase.dll, but only kernel32.dll offers it.
// The relay completes the tables of these two DLLs, in memory and in this process only, so that they lead to the real Windows functions.
// It does not modify mmo64.dll, changes neither requests nor answers, and records only the names of the functions called.
#pragma once
#include <string>

namespace relay {

// All or nothing. Call before the game starts.
bool install(std::string& cause);
// Records in the journal the functions used for the first time; at the end, the number of calls to each one.
void note(bool ending);

}  // namespace relay
