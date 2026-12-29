// Reads PE32+ x64 images, from a file or from an image already in memory. No system calls here.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct Section {
    std::string name;
    uint32_t virtualSize = 0, rva = 0, fileSize = 0, fileOffset = 0;
};

struct Import {
    std::string dll;
    std::string name;        // empty if imported by number
    uint16_t number = 0;
    uint32_t rvaIat = 0;    // slot to fill
    std::string label() const { return name.empty() ? "#" + std::to_string(number) : name; }
};

struct Directory {
    uint32_t rva = 0, byteSize = 0;
};

enum PeDirectory { DIR_EXPORTS = 0, DIR_IMPORTS = 1 };

class ImagePe {
public:
    // `inMemory`: positions are RVAs (loaded image), not positions in the file.
    bool parse(const uint8_t* bytes, size_t byteSize, bool inMemory, std::string& error);

    const uint8_t* bytes(uint32_t rva, size_t byteSize) const;  // nullptr if out of bounds
    bool cString(uint32_t rva, std::string& text) const;
    bool imports(std::vector<Import>& list, std::string& error) const;
    bool nearestExport(uint32_t rva, std::string& name, uint32_t& delta) const;    // last export located before `rva`

    uint32_t imageSize() const { return imageSize_; }
    uint32_t entryPoint() const { return entry_; }

private:
    const uint8_t* d_ = nullptr;
    size_t n_ = 0;
    bool inMemory_ = false;
    std::vector<Section> sections_;
    Directory directories_[16] = {};
    uint32_t imageSize_ = 0, headersSize_ = 0, entry_ = 0;
};
