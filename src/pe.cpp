#include "pe.h"

#include <algorithm>
#include <cstring>

namespace {
template <class T>
T fetch(const uint8_t* p) {
    T v;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
constexpr size_t STRING_MAX = 1024;
constexpr size_t IMPORTS_MAX = 20000;
}  // namespace

bool ImagePe::parse(const uint8_t* bytes, size_t byteSize, bool inMemory, std::string& error) {
    *this = ImagePe{};
    if (!bytes || byteSize < 0x40 || bytes[0] != 'M' || bytes[1] != 'Z') { error = "MZ signature missing"; return false; }
    const uint32_t pe = fetch<uint32_t>(bytes + 0x3c);
    if (pe > byteSize || byteSize - pe < 24 + 240) { error = "truncated headers"; return false; }
    const uint8_t* h = bytes + pe;
    if (std::memcmp(h, "PE\0\0", 4) != 0) { error = "PE signature missing"; return false; }
    if (fetch<uint16_t>(h + 4) != 0x8664) { error = "image is not x64"; return false; }
    const uint16_t sectionCount = fetch<uint16_t>(h + 6);
    const uint16_t optionalSize = fetch<uint16_t>(h + 20);
    const uint8_t* o = h + 24;
    if (fetch<uint16_t>(o) != 0x20b || optionalSize < 240) { error = "image is not PE32+"; return false; }
    const size_t sectionsStart = static_cast<size_t>(pe) + 24 + optionalSize;
    if (sectionsStart + static_cast<size_t>(sectionCount) * 40 > byteSize) { error = "section table truncated"; return false; }

    d_ = bytes;
    n_ = byteSize;
    inMemory_ = inMemory;
    entry_ = fetch<uint32_t>(o + 16);
    imageSize_ = fetch<uint32_t>(o + 56);
    headersSize_ = fetch<uint32_t>(o + 60);
    const uint32_t directoryCount = (std::min)(fetch<uint32_t>(o + 108), 16u);
    for (uint32_t i = 0; i < directoryCount; ++i)
        directories_[i] = {fetch<uint32_t>(o + 112 + 8 * i), fetch<uint32_t>(o + 116 + 8 * i)};
    for (uint16_t i = 0; i < sectionCount; ++i) {
        const uint8_t* s = bytes + sectionsStart + 40u * i;
        Section x;
        x.name.assign(reinterpret_cast<const char*>(s), 8);
        x.name = x.name.c_str();  // removes the padding zeros
        x.virtualSize = fetch<uint32_t>(s + 8);
        x.rva = fetch<uint32_t>(s + 12);
        x.fileSize = fetch<uint32_t>(s + 16);
        x.fileOffset = fetch<uint32_t>(s + 20);
        sections_.push_back(x);
    }
    return true;
}

const uint8_t* ImagePe::bytes(uint32_t rva, size_t byteSize) const {
    size_t position = rva;
    if (!inMemory_ && rva >= headersSize_) {
        const Section* foundFunction = nullptr;
        for (const auto& s : sections_)
            if (rva >= s.rva && rva - s.rva < s.fileSize) { foundFunction = &s; break; }
        if (!foundFunction || byteSize > foundFunction->fileSize - (rva - foundFunction->rva)) return nullptr;
        position = static_cast<size_t>(foundFunction->fileOffset) + (rva - foundFunction->rva);
    }
    if (position > n_ || byteSize > n_ - position) return nullptr;
    return d_ + position;
}

bool ImagePe::cString(uint32_t rva, std::string& text) const {
    text.clear();
    for (size_t i = 0; i < STRING_MAX; ++i) {
        const uint8_t* c = bytes(rva + static_cast<uint32_t>(i), 1);
        if (!c) return false;
        if (*c == 0) return true;
        text.push_back(static_cast<char>(*c));
    }
    return false;
}

bool ImagePe::imports(std::vector<Import>& list, std::string& error) const {
    list.clear();
    const Directory dir = directories_[DIR_IMPORTS];
    if (dir.byteSize == 0) return true;
    for (uint32_t i = 0;; ++i) {
        const uint8_t* desc = bytes(dir.rva + 20 * i, 20);
        if (!desc) { error = "import table out of bounds"; return false; }
        const uint32_t nameRva = fetch<uint32_t>(desc + 12), rvaIat = fetch<uint32_t>(desc + 16);
        if (nameRva == 0) return true;
        const uint32_t namesRva = fetch<uint32_t>(desc) ? fetch<uint32_t>(desc) : rvaIat;
        std::string dll;
        if (!cString(nameRva, dll)) { error = "unreadable DLL name"; return false; }
        for (uint32_t j = 0;; ++j) {
            const uint8_t* p = bytes(namesRva + 8 * j, 8);
            if (!p || list.size() >= IMPORTS_MAX) { error = "unreadable imports for " + dll; return false; }
            const uint64_t v = fetch<uint64_t>(p);
            if (v == 0) break;
            Import x;
            x.dll = dll;
            x.rvaIat = rvaIat + 8 * j;
            if (v >> 63) x.number = static_cast<uint16_t>(v);
            else if (!cString(static_cast<uint32_t>(v & 0x7fffffff) + 2, x.name)) { error = "unreadable import name for " + dll; return false; }
            list.push_back(x);
        }
    }
}

bool ImagePe::nearestExport(uint32_t rva, std::string& name, uint32_t& delta) const {
    const Directory dir = directories_[DIR_EXPORTS];
    const uint8_t* e = dir.byteSize ? bytes(dir.rva, 40) : nullptr;
    if (!e) return false;
    const uint32_t functions = fetch<uint32_t>(e + 20), names = fetch<uint32_t>(e + 24);
    const uint32_t functionTable = fetch<uint32_t>(e + 28), nameTable = fetch<uint32_t>(e + 32), numberTable = fetch<uint32_t>(e + 36);
    uint32_t best = 0, nameRva = 0;
    for (uint32_t i = 0; i < names; ++i) {
        const uint8_t* p = bytes(nameTable + 4 * i, 4);
        const uint8_t* q = bytes(numberTable + 2 * i, 2);
        if (!p || !q) return false;
        const uint16_t index = fetch<uint16_t>(q);
        const uint8_t* f = index < functions ? bytes(functionTable + 4u * index, 4) : nullptr;
        if (!f) continue;
        const uint32_t address = fetch<uint32_t>(f);
        const bool forwarder = address >= dir.rva && address - dir.rva < dir.byteSize;  // plain "other.dll!function" text
        if (forwarder || address > rva || address <= best) continue;
        best = address;
        nameRva = fetch<uint32_t>(p);
    }
    delta = rva - best;
    return best != 0 && cString(nameRva, name);
}
