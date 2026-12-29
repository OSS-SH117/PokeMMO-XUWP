// Checks loader/zip.cpp on a PC: decompresses the given archive into a folder, which build.ps1 compares with the original.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

#include "../loader/zip.h"

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    std::vector<uint8_t> archive{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    std::vector<zip::Entry> entries;
    std::string cause;
    if (!zip::enumerate(archive.data(), archive.size(), entries, cause)) { std::printf("FAILED: %s\n", cause.c_str()); return 1; }
    for (const auto& e : entries) {
        const auto target = std::filesystem::path(argv[2]) / e.name;
        if (e.folder()) { std::filesystem::create_directories(target); continue; }
        std::vector<uint8_t> content;
        if (!zip::decompress(archive.data(), archive.size(), e, content, cause)) { std::printf("FAILED: %s\n", cause.c_str()); return 1; }
        std::filesystem::create_directories(target.parent_path());
        std::ofstream(target, std::ios::binary).write(reinterpret_cast<const char*>(content.data()), static_cast<std::streamsize>(content.size()));
    }
    // A damaged archive must never silently give different content. The same content remains possible:
    // in a run of zeros, copying from a little further back changes nothing.
    for (const auto& e : entries) {
        if (e.compressedSize < 100) continue;
        std::vector<uint8_t> damaged = archive, content, original;
        if (!zip::decompress(archive.data(), archive.size(), e, original, cause)) return 1;
        damaged[e.position + e.compressedSize / 2] ^= 0x55;
        if (zip::decompress(damaged.data(), damaged.size(), e, content, cause) && content != original) {
            std::printf("FAILED: damaged archive accepted, %s\n", e.name.c_str());
            return 1;
        }
    }
    std::vector<uint8_t> truncated(archive.begin(), archive.begin() + static_cast<std::ptrdiff_t>(archive.size() / 2));
    std::vector<zip::Entry> ignoredCount;
    if (zip::enumerate(truncated.data(), truncated.size(), ignoredCount, cause)) { std::printf("FAILED: truncated archive accepted\n"); return 1; }
    std::printf("ZIP archive: %zu correct entries\n", entries.size());
    return 0;
}
