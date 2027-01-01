// Replaces the client's program files with those of the official ZIP. Settings and ROMs are kept unless asked otherwise.
// The ZIP is extracted and checked next to the client first: until then, the installed client is not touched.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "zip.h"

namespace update {

struct Archive {
    std::vector<uint8_t> bytes;
    std::vector<zip::Entry> entries;
    int revision = 0;  // 0 if unknown
};
struct Options {
    bool keepSettings = true, keepRoms = true;
};
// In bytes, to be read from another thread.
struct Progress {
    std::atomic<uint64_t> done{0}, total{0};
    std::atomic<bool> cancelled{false};  // only followed by the download
};

// Reads the contents of the ZIP and checks that it is the client.
bool openArchive(std::vector<uint8_t> bytes, Archive& archive, std::string& cause);

// `client` is the folder that holds PokeMMO.exe. Working folders are created next to it, with the same name and a suffix:
// "-update" (temporary), "-previous" (replaced files) and "-backup" (settings and ROMs that were not kept; never deleted).
bool install(const Archive& archive, const std::wstring& client, const Options& options, Progress& progress, std::string& cause);

// Puts the replaced files back. The current ones become the previous ones: calling it twice changes nothing.
bool restorePrevious(const std::wstring& client, std::string& cause);

bool previousExists(const std::wstring& client);
int installedRevision(const std::wstring& client);  // 0 if unknown
int previousRevision(const std::wstring& client);

}  // namespace update
