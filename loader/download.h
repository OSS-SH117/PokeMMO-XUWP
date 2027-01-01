// Downloads the official client from PokeMMO's website, and only when the player asks for it in the tools menu.
// The errors are exceptions: std::runtime_error or winrt::hresult_error. Call from a background thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "update.h"

namespace download {

struct Remote {
    std::wstring address;  // given by the website
    std::wstring tag;      // identifies this exact file on the server
    uint64_t byteSize = 0;
    int revision = 0;      // 0 if unknown
};

// Asks the website for the latest version, without downloading it.
Remote latest();

// Downloads the ZIP into memory. Continues where it stopped after a network failure.
std::vector<uint8_t> fetch(const Remote& remote, update::Progress& progress);

}  // namespace download
