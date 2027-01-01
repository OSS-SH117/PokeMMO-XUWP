#include "update.h"

#include <algorithm>
#include <filesystem>
#include <utility>

#include "../src/platform.h"

namespace fs = std::filesystem;

namespace update {
namespace {

constexpr const char* PROGRAM = "PokeMMO.exe";
constexpr const char* RESOURCES = "data/resources.zip";
constexpr const char* REVISION = "revision.txt";

fs::path beside(const std::wstring& client, const wchar_t* suffix) { return fs::path(client + suffix); }

bool isThere(const fs::path& p) {
    std::error_code e;
    return fs::exists(p, e);
}

bool createFolder(const fs::path& p, std::string& cause) {
    std::error_code e;
    fs::create_directories(p, e);
    if (e) cause = "creating " + toUtf8(p.wstring()) + format(", error %d", e.value());
    return !e;
}

bool removeFolder(const fs::path& p, std::string& cause) {
    std::error_code e;
    fs::remove_all(p, e);
    if (e) cause = "deleting " + toUtf8(p.wstring()) + format(", error %d", e.value());
    return !e;
}

bool moveTo(const fs::path& from, const fs::path& to, std::string& cause) {
    std::error_code e;
    fs::rename(from, to, e);
    if (e) cause = "moving " + toUtf8(from.wstring()) + format(", error %d", e.value());
    return !e;
}

bool write(const fs::path& file, const std::vector<uint8_t>& content, std::string& cause) {
    DWORD error = 0;
    if (!createFolder(file.parent_path(), cause)) return false;
    if (writeFile(file.wstring(), content.data(), content.size(), false, error)) return true;
    cause = "writing " + toUtf8(file.wstring()) + format(", error %lu", error);
    return false;
}

int parseRevision(const std::vector<uint8_t>& content) {
    int r = 0;
    for (const uint8_t c : content) {
        if (c < '0' || c > '9' || r > 99999999) break;
        r = r * 10 + (c - '0');
    }
    return r;
}

int revisionOf(const fs::path& folder) {
    std::vector<uint8_t> content;
    DWORD error = 0;
    return readFile((folder / REVISION).wstring(), content, error) ? parseRevision(content) : 0;
}

bool startsWith(const std::string& s, const char* beginning) { return s.rfind(beginning, 0) == 0; }
// These folders belong to the player: they are never part of the replaced files.
bool belongsToPlayer(const std::string& name) { return startsWith(name, "config/") || startsWith(name, "roms/") || startsWith(name, "log/"); }

// The official ZIP also holds the programs for Linux and macOS, 540 MB once extracted: they are useless on Xbox.
bool forAnotherSystem(const std::string& name) { return startsWith(name, "bin/linux/") || startsWith(name, "bin/macos/"); }
bool skipped(const std::string& name) { return belongsToPlayer(name) || forAnotherSystem(name); }

fs::path inside(const fs::path& folder, const std::string& name) {
    const size_t end = name.find_last_not_of('/');  // a folder name ends with a slash
    return (folder / fs::path(toWide(name.substr(0, end == std::string::npos ? 0 : end + 1)))).make_preferred();
}

// Mods and themes added by the player are in a replaced folder: copies the ones the new version does not have.
bool copyAdditions(const fs::path& from, const fs::path& to, std::string& cause) {
    std::error_code e;
    if (!fs::is_directory(from, e)) return true;
    for (fs::recursive_directory_iterator i(from, e), last; !e && i != last; i.increment(e)) {
        std::error_code ignored;
        if (!i->is_regular_file(ignored)) continue;
        const fs::path target = to / i->path().lexically_relative(from);
        if (isThere(target)) continue;
        std::vector<uint8_t> content;
        DWORD error = 0;
        if (!readFile(i->path().wstring(), content, error)) {
            cause = "reading " + toUtf8(i->path().wstring()) + format(", error %lu", error);
            return false;
        }
        if (!write(target, content, cause)) return false;
    }
    if (e) cause = "listing " + toUtf8(from.wstring()) + format(", error %d", e.value());
    return !e;
}

// Moves everything from `source` into `client`, and what it replaces into `removed`. On failure, puts everything back.
// PokeMMO.exe leaves first and arrives last: after a power cut, a mix of two versions is never taken for a complete client.
bool exchange(const fs::path& source, const fs::path& client, const fs::path& removed, std::string& cause) {
    std::vector<fs::path> names;
    std::error_code e;
    for (fs::directory_iterator i(source, e), last; !e && i != last; i.increment(e)) names.push_back(i->path().filename());
    if (e) { cause = "listing " + toUtf8(source.wstring()) + format(", error %d", e.value()); return false; }
    std::stable_partition(names.begin(), names.end(), [](const fs::path& n) { return n == fs::path(PROGRAM); });
    if (!createFolder(client, cause) || !createFolder(removed, cause)) return false;

    std::vector<std::pair<fs::path, fs::path>> done;
    const auto step = [&](const fs::path& from, const fs::path& to) {
        if (!moveTo(from, to, cause)) return false;
        done.emplace_back(from, to);
        return true;
    };
    bool ok = true;
    for (auto n = names.begin(); ok && n != names.end(); ++n)
        if (isThere(client / *n)) ok = step(client / *n, removed / *n);
    for (auto n = names.rbegin(); ok && n != names.rend(); ++n) ok = step(source / *n, client / *n);
    if (ok) return true;

    std::string ignored;
    bool undone = true;
    for (auto d = done.rbegin(); d != done.rend(); ++d) undone = moveTo(d->second, d->first, ignored) && undone;
    cause += undone ? "; the client was not changed" : "; some of the client's files are still in " + toUtf8(removed.wstring());
    return false;
}

// Moves a player's folder to the backup, under a name that is still free.
bool setAside(const std::wstring& client, const wchar_t* name, std::string& cause) {
    const fs::path folder = fs::path(client) / name, backup = beside(client, L"-backup");
    if (!isThere(folder)) return true;
    if (!createFolder(backup, cause)) return false;
    int n = 1;
    while (isThere(backup / (std::wstring(name) + L"-" + std::to_wstring(n)))) ++n;
    return moveTo(folder, backup / (std::wstring(name) + L"-" + std::to_wstring(n)), cause);
}

}  // namespace

bool openArchive(std::vector<uint8_t> bytes, Archive& archive, std::string& cause) {
    archive = Archive{};
    archive.bytes = std::move(bytes);
    if (!zip::enumerate(archive.bytes.data(), archive.bytes.size(), archive.entries, cause)) return false;
    bool program = false, resources = false;
    for (const auto& e : archive.entries) {
        program = program || e.name == PROGRAM;
        resources = resources || e.name == RESOURCES;
        if (e.name != REVISION) continue;
        std::vector<uint8_t> content;
        if (!zip::decompress(archive.bytes.data(), archive.bytes.size(), e, content, cause)) return false;
        archive.revision = parseRevision(content);
    }
    if (program && resources) return true;
    cause = "not the official ZIP: PokeMMO.exe or data/resources.zip is missing";
    return false;
}

bool install(const Archive& archive, const std::wstring& client, const Options& options, Progress& progress, std::string& cause) {
    const fs::path target(client), staging = beside(client, L"-update"), previous = beside(client, L"-previous");
    uint64_t total = 0;
    for (const auto& e : archive.entries)
        if (!skipped(e.name)) total += e.byteSize;
    progress.done = 0;
    progress.total = total;

    // 1. Everything is extracted next to the client. zip::decompress checks each file.
    if (!removeFolder(staging, cause) || !createFolder(staging, cause)) return false;
    std::vector<uint8_t> content;
    for (const auto& e : archive.entries) {
        if (skipped(e.name)) continue;
        if (e.folder()) {
            if (!createFolder(inside(staging, e.name), cause)) return false;
            continue;
        }
        if (!zip::decompress(archive.bytes.data(), archive.bytes.size(), e, content, cause)) return false;
        if (!write(inside(staging, e.name), content, cause)) return false;
        progress.done += e.byteSize;
    }
    for (const wchar_t* folder : {L"mods", L"themes"})
        if (!copyAdditions(target / L"data" / folder, staging / L"data" / folder, cause)) return false;

    // 2. The files change places, which takes an instant.
    if (!removeFolder(previous, cause)) return false;
    if (!exchange(staging, target, previous, cause)) return false;
    std::string ignored;
    removeFolder(staging, ignored);

    // 3. Settings and ROMs.
    const char* const done = "the client is updated, but ";
    if ((!options.keepSettings && !setAside(client, L"config", cause)) || (!options.keepRoms && !setAside(client, L"roms", cause))) {
        cause = done + cause;
        return false;
    }
    for (const wchar_t* folder : {L"config", L"roms", L"log"})
        if (!createFolder(target / folder, cause)) { cause = done + cause; return false; }
    for (const auto& e : archive.entries) {
        // The ZIP holds an empty settings file: it must never replace the player's.
        if (!startsWith(e.name, "config/") || e.folder() || isThere(inside(target, e.name))) continue;
        if (!zip::decompress(archive.bytes.data(), archive.bytes.size(), e, content, cause) || !write(inside(target, e.name), content, cause)) {
            cause = done + cause;
            return false;
        }
    }
    return true;
}

bool restorePrevious(const std::wstring& client, std::string& cause) {
    const fs::path staging = beside(client, L"-update"), previous = beside(client, L"-previous");
    if (!previousExists(client)) { cause = "there is no previous version"; return false; }
    if (!removeFolder(staging, cause)) return false;
    if (!exchange(previous, client, staging, cause)) return false;
    if (!removeFolder(previous, cause) || !moveTo(staging, previous, cause)) { cause = "the previous version is back, but " + cause; return false; }
    return true;
}

bool previousExists(const std::wstring& client) { return fileExists((beside(client, L"-previous") / PROGRAM).wstring()); }
int installedRevision(const std::wstring& client) { return revisionOf(client); }
int previousRevision(const std::wstring& client) { return revisionOf(beside(client, L"-previous")); }

}  // namespace update
