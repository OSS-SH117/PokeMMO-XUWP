// Minimal ZIP reader (methods 0 and 8, no ZIP64 or encryption). No system calls here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace zip {

struct Entry {
    std::string name;  // "/" separators
    uint16_t method = 0;
    uint32_t crc = 0, compressedSize = 0, byteSize = 0;
    size_t position = 0;  // start of the compressed data
    bool folder() const { return !name.empty() && name.back() == '/'; }
};

// Refuses absolute paths and paths that leave the destination folder.
bool enumerate(const uint8_t* bytes, size_t n, std::vector<Entry>& entries, std::string& cause);
// Decompresses, then checks the size and the CRC-32.
bool decompress(const uint8_t* bytes, size_t n, const Entry& entry, std::vector<uint8_t>& output, std::string& cause);

}  // namespace zip
