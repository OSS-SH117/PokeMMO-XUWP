// Network filter: the client can talk to itself, read PokeMMO's file servers over HTTPS and reach its login,
// game and chat servers. Any other destination is refused and recorded.
#pragma once
#include <string>
#include <vector>

#include "../src/image_loader.h"

namespace network {

std::vector<Hook> hooks();
// True if this library opens connections without going through the watched functions.
bool isRefusedDll(const std::string& lowercaseName);
// Network function requested by name: returns true if `address` must replace the system's answer.
bool replaceLookup(HMODULE module, const char* name, void*& address);

}  // namespace network
