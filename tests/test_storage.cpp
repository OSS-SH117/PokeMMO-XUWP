// Checks loader/storage.cpp on a PC: which folder is chosen when a USB drive is missing, incomplete, read-only or correct.
#include <cstdio>
#include <filesystem>
#include <fstream>

#include "../loader/storage.h"

namespace fs = std::filesystem;

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok" : "FAILED", what);
    if (!ok) ++failures;
}
void addClient(const fs::path& folder) {
    fs::create_directories(folder / "data");
    std::ofstream(folder / "PokeMMO.exe") << "x";
    std::ofstream(folder / "data" / "resources.zip") << "x";
}
}  // namespace

int main() {
    const fs::path base = fs::temp_directory_path() / "pokemmo_xuwp_storage_test";
    fs::remove_all(base);
    const fs::path missing = base / "missing", partial = base / "partial", readOnly = base / "read only", good = base / "good", second = base / "second";
    fs::create_directories(partial);
    std::ofstream(partial / "PokeMMO.exe") << "x";
    addClient(readOnly);
    fs::create_directories(readOnly / ".pokemmo-xuwp-write-test");  // the trial file cannot be created: same result as a read-only drive
    addClient(good);
    addClient(second);

    std::vector<std::string> notes;
    check(storage::firstUsable({missing.wstring(), partial.wstring(), readOnly.wstring()}, notes).empty(), "no usable folder: LocalState is used");
    check(notes.size() == 3, "one reason for each refused folder");
    notes.clear();
    check(storage::firstUsable({missing.wstring(), partial.wstring(), readOnly.wstring(), good.wstring(), second.wstring()}, notes) == good.wstring(),
          "the first usable folder is chosen");
    check(notes.size() == 4, "the search stops there");
    check(!fs::exists(good / ".pokemmo-xuwp-write-test"), "the trial file is removed");
    check(storage::usbFolders().front() == L"E:\\PokeMMO-Client", "E: is tried first");
    check(storage::firstInstallable({missing.wstring(), readOnly.wstring(), partial.wstring(), good.wstring()}) == partial.wstring(),
          "an incomplete client can be updated, a read-only one cannot");
    check(storage::firstInstallable({(missing / "deeper").wstring(), readOnly.wstring(), missing.wstring()}) == missing.wstring(), "a drive without the folder is accepted");
    check(!fs::exists(missing) && !fs::exists(base / ".pokemmo-xuwp-write-test"), "looking for a drive creates nothing");
    check(storage::firstInstallable({(missing / "deeper").wstring(), readOnly.wstring()}).empty(), "no drive to install on");
    fs::remove_all(base);
    std::printf(failures ? "STORAGE: FAILED\n" : "STORAGE: SUCCESS\n");
    return failures ? 1 : 0;
}
