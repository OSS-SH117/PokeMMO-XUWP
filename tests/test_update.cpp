// Checks loader/update.cpp on a PC, with small files instead of a real client: what an update replaces, keeps, sets aside and undoes.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>

#include "../loader/update.h"
#include "../src/platform.h"

namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) ++failures;
}
void save(const fs::path& file, const std::string& content) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << content;
}
std::string load(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

// Writes a ZIP without compression.
void put(std::string& s, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) s.push_back(static_cast<char>(value >> (8 * i) & 0xFF));
}
uint32_t crc32(const std::string& s) {
    uint32_t c = 0xFFFFFFFFu;
    for (const char x : s) {
        c ^= static_cast<uint8_t>(x);
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
    }
    return ~c;
}
using Files = std::vector<std::pair<std::string, std::string>>;
void saveZip(const fs::path& file, const Files& files, const std::string& damaged = {}) {
    std::string body, directory;
    for (const auto& [name, content] : files) {
        const uint32_t crc = crc32(content) ^ (name == damaged ? 1u : 0u), size = static_cast<uint32_t>(content.size()), position = static_cast<uint32_t>(body.size());
        std::string common;
        put(common, 0, 2);  // flags
        put(common, 0, 2);  // no compression
        put(common, 0, 4);  // date
        put(common, crc, 4);
        put(common, size, 4);
        put(common, size, 4);
        put(common, static_cast<uint32_t>(name.size()), 2);
        put(common, 0, 2);
        put(body, 0x04034B50, 4);
        put(body, 20, 2);
        body += common + name + content;
        put(directory, 0x02014B50, 4);
        put(directory, 20, 2);
        put(directory, 20, 2);
        directory += common;
        put(directory, 0, 2);  // comment
        put(directory, 0, 2);
        put(directory, 0, 2);
        put(directory, 0, 4);
        put(directory, position, 4);
        directory += name;
    }
    const uint32_t start = static_cast<uint32_t>(body.size());
    std::string ending;
    put(ending, 0x06054B50, 4);
    put(ending, 0, 4);
    put(ending, static_cast<uint32_t>(files.size()), 2);
    put(ending, static_cast<uint32_t>(files.size()), 2);
    put(ending, static_cast<uint32_t>(directory.size()), 4);
    put(ending, start, 4);
    put(ending, 0, 2);
    save(file, body + directory + ending);
}

bool openZip(const fs::path& file, update::Archive& archive, std::string& cause) {
    const std::string content = load(file);
    return update::openArchive({content.begin(), content.end()}, archive, cause);
}

Files newVersion() {
    // The program has the same size as the old one: an update must not rely on sizes.
    return {{"data/", ""}, {"data/resources.zip", "new resources"}, {"data/mods/example.zip", "new example"}, {"PokeMMO.exe", "NEW"},
            {"revision.txt", "200\n"}, {"config/", ""}, {"config/main.properties", ""}, {"bin/", ""}, {"bin/linux/", ""}, {"bin/linux/x64/PokeMMO", "linux"}, {"log/", ""}};
}
void saveOldClient(const fs::path& client) {
    save(client / "PokeMMO.exe", "OLD");
    save(client / "revision.txt", "100");
    save(client / "data" / "resources.zip", "old resources");
    save(client / "data" / "obsolete.bin", "obsolete");
    save(client / "data" / "mods" / "example.zip", "old example");
    save(client / "data" / "mods" / "mine.zip", "my mod");
    save(client / "data" / "themes" / "mine" / "theme.xml", "my theme");
    save(client / "config" / "main.properties", "my settings");
    save(client / "roms" / "black.nds", "my rom");
    save(client / "screenshots" / "one.png", "my picture");
}
}  // namespace

int main() {
    const fs::path base = fs::temp_directory_path() / "pokemmo_xuwp_update_test", client = base / "PokeMMO-Client", zipFile = base / "PokeMMO-Client.zip";
    const fs::path previous = base / "PokeMMO-Client-previous", staging = base / "PokeMMO-Client-update", backup = base / "PokeMMO-Client-backup";
    fs::remove_all(base);
    update::Archive archive;
    update::Progress progress;
    std::string cause;

    saveOldClient(client);
    saveZip(zipFile, newVersion());
    check(openZip(zipFile, archive, cause) && archive.revision == 200, "the ZIP is read, with its revision");
    check(update::installedRevision(client.wstring()) == 100, "the installed revision is read");
    check(!update::previousExists(client.wstring()), "no previous version before the first update");

    check(update::install(archive, client.wstring(), {}, progress, cause), "update");
    check(load(client / "PokeMMO.exe") == "NEW" && load(client / "data" / "resources.zip") == "new resources", "the program files are replaced");
    check(update::installedRevision(client.wstring()) == 200, "the revision is the new one");
    check(!fs::exists(client / "data" / "obsolete.bin"), "files of the old version do not stay");
    check(load(client / "config" / "main.properties") == "my settings", "the settings are kept, despite the empty file in the ZIP");
    check(load(client / "roms" / "black.nds") == "my rom", "the ROMs are kept");
    check(load(client / "data" / "mods" / "mine.zip") == "my mod" && load(client / "data" / "themes" / "mine" / "theme.xml") == "my theme", "added mods and themes are kept");
    check(load(client / "data" / "mods" / "example.zip") == "new example", "the official example is replaced");
    check(!fs::exists(client / "bin" / "linux"), "the programs for other systems are not installed");
    check(load(client / "screenshots" / "one.png") == "my picture", "other folders are not touched");
    check(!fs::exists(staging) && !fs::exists(backup), "no working folder is left");
    check(progress.total > 0 && progress.done == progress.total, "the progress reaches its end");

    check(update::previousRevision(client.wstring()) == 100 && update::restorePrevious(client.wstring(), cause), "restoring the previous version");
    check(load(client / "PokeMMO.exe") == "OLD" && load(client / "data" / "obsolete.bin") == "obsolete", "the old files are back");
    check(load(client / "config" / "main.properties") == "my settings" && load(client / "roms" / "black.nds") == "my rom", "settings and ROMs are still there");
    check(update::previousRevision(client.wstring()) == 200 && !fs::exists(staging), "the replaced version becomes the previous one");

    update::Options reset;
    reset.keepSettings = reset.keepRoms = false;
    check(update::install(archive, client.wstring(), reset, progress, cause), "update without settings or ROMs");
    check(load(client / "config" / "main.properties").empty() && fs::is_empty(client / "roms"), "settings and ROMs are reset");
    check(load(backup / "config-1" / "main.properties") == "my settings" && load(backup / "roms-1" / "black.nds") == "my rom", "the old ones are set aside, not deleted");
    save(client / "config" / "main.properties", "second settings");
    check(update::install(archive, client.wstring(), reset, progress, cause) && load(backup / "config-1" / "main.properties") == "my settings" &&
              load(backup / "config-2" / "main.properties") == "second settings", "a second reset does not overwrite the first one");

    // Failures must leave the client as it was.
    fs::remove_all(client);
    saveOldClient(client);
    saveZip(zipFile, newVersion(), "PokeMMO.exe");
    check(openZip(zipFile, archive, cause) && !update::install(archive, client.wstring(), reset, progress, cause), "a damaged ZIP is refused");
    check(load(client / "PokeMMO.exe") == "OLD" && load(client / "data" / "obsolete.bin") == "obsolete" && load(client / "config" / "main.properties") == "my settings",
          "the client has not changed");
    saveZip(zipFile, {{"PokeMMO.exe", "x"}});
    check(!openZip(zipFile, archive, cause), "a ZIP without the game's data is refused");

    saveZip(zipFile, newVersion());
    check(openZip(zipFile, archive, cause), "the correct ZIP is accepted again");
    {
        // Opened without sharing: Windows refuses to move the file, in the middle of the exchange.
        const winrt::file_handle locked{CreateFile2((client / "revision.txt").c_str(), GENERIC_READ, 0, OPEN_EXISTING, nullptr)};
        check(static_cast<bool>(locked) && !update::install(archive, client.wstring(), {}, progress, cause), "a file in use stops the update");
    }
    check(load(client / "PokeMMO.exe") == "OLD" && load(client / "data" / "obsolete.bin") == "obsolete" && load(client / "revision.txt") == "100", "everything is put back");

    fs::remove(client / "PokeMMO.exe");
    check(update::install(archive, client.wstring(), {}, progress, cause) && load(client / "PokeMMO.exe") == "NEW" && load(client / "config" / "main.properties") == "my settings",
          "an incomplete client is repaired");

    fs::remove_all(client);
    check(update::install(archive, client.wstring(), {}, progress, cause) && load(client / "PokeMMO.exe") == "NEW" && fs::is_directory(client / "roms") &&
              fs::exists(client / "config" / "main.properties"), "first installation");

    if (failures) std::printf("last cause: %s\n", cause.c_str());
    fs::remove_all(base);
    std::printf(failures ? "UPDATE: FAILED\n" : "UPDATE: SUCCESS\n");
    return failures ? 1 : 0;
}
