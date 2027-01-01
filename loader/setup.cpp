#include "setup.h"

#include <vector>

#include "../src/journal.h"
#include "../src/platform.h"
#include "session.h"
#include "storage.h"
#include "zip.h"

namespace {

constexpr const wchar_t* ARCHIVE = L"\\PokeMMO-Client.zip";
constexpr const char* PROGRAM_NAME = "PokeMMO.exe";
constexpr size_t STUDIED_SIZE = 143008816;  // version the loader was tested with

void createFolders(const std::wstring& base, const std::string& name) {
    CreateDirectoryW(base.c_str(), nullptr);
    for (size_t p = name.find('/'); p != std::string::npos; p = name.find('/', p + 1)) {
        std::wstring d = base + L"\\" + toWide(name.substr(0, p));
        for (wchar_t& c : d)
            if (c == L'/') c = L'\\';
        CreateDirectoryW(d.c_str(), nullptr);
    }
}

bool install(const std::wstring& archive, std::string& cause) {
    std::vector<uint8_t> bytes;
    DWORD error = 0;
    if (!readFile(archive, bytes, error)) { cause = format("reading PokeMMO-Client.zip, error %lu", error); return false; }
    std::vector<zip::Entry> entries;
    if (!zip::enumerate(bytes.data(), bytes.size(), entries, cause)) return false;

    // PokeMMO.exe last: its presence means that everything else is installed.
    const zip::Entry* program = nullptr;
    std::vector<const zip::Entry*> order;
    for (const auto& e : entries) {
        if (e.name == PROGRAM_NAME) program = &e;
        else order.push_back(&e);
    }
    if (!program) { cause = "PokeMMO.exe missing at the root of the archive: use the official Windows ZIP"; return false; }
    order.push_back(program);

    const std::wstring base = session::clientFolder();
    std::vector<uint8_t> content;
    size_t files = 0;
    for (const auto* e : order) {
        createFolders(base, e->name);
        if (e->folder()) continue;
        std::wstring target = base + L"\\" + toWide(e->name);
        for (wchar_t& c : target)
            if (c == L'/') c = L'\\';
        // A file that already exists is kept (settings), except the program itself.
        if (e != program && fileExists(target)) {
            WIN32_FILE_ATTRIBUTE_DATA a{};
            if (GetFileAttributesExW(target.c_str(), GetFileExInfoStandard, &a) && a.nFileSizeLow == e->byteSize) continue;
            if (e->name.rfind("config/", 0) == 0) continue;
        }
        if (!zip::decompress(bytes.data(), bytes.size(), *e, content, cause)) return false;
        if (!writeFile(target, content.data(), content.size(), false, error)) { cause = "writing " + e->name + format(", error %lu", error); return false; }
        ++files;
    }
    journal::line(format("    %zu files installed and verified", files));
    return true;
}

}  // namespace

namespace setup {

bool archiveAvailable() { return fileExists(localFolder() + ARCHIVE); }

bool verifyClient(std::string& cause) {
    const std::wstring archive = localFolder() + ARCHIVE;
    if (!storage::holdsClient(session::clientFolder()) && fileExists(archive)) {
        journal::step("installing the client from PokeMMO-Client.zip");
        if (!install(archive, cause)) return false;
    }
    if (!storage::holdsClient(session::clientFolder())) {
        cause = "client missing or incomplete: put the PokeMMO-Client folder at the root of a USB drive, or PokeMMO-Client.zip (official Windows ZIP) in LocalState, then launch again";
        return false;
    }
    journal::line("    client folder: " + toUtf8(session::clientFolder()));
    WIN32_FILE_ATTRIBUTE_DATA a{};
    GetFileAttributesExW((session::clientFolder() + L"\\PokeMMO.exe").c_str(), GetFileExInfoStandard, &a);
    const size_t byteSize = static_cast<size_t>(a.nFileSizeHigh) << 32 | a.nFileSizeLow;
    journal::line(format("    PokeMMO.exe: %zu bytes%s", byteSize, byteSize == STUDIED_SIZE ? ", studied version" : ", DIFFERENT VERSION from the one studied"));
    return true;
}

}  // namespace setup
