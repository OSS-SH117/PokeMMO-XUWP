// Tries the loader's relay (loader/relay.cpp) on Windows, without the PokeMMO client.
// Then looks for the process list in kernelbase.dll by walking its export table, and compares the answer with kernel32.dll's.
#include <cstdio>
#include <cstring>

#include "../loader/relay.h"
#include "../src/journal.h"
#include "../src/platform.h"

#include <tlhelp32.h>

namespace journal {
void line(const std::string& text) { std::printf("%s\n", text.c_str()); }
}  // namespace journal

namespace {

uint32_t read32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, 4);
    return v;
}

// Full walk. Also checks that the names stay sorted, otherwise Windows would no longer find them.
void* walkExports(HMODULE module, const char* searched, bool& sortedNames) {
    const auto* base = reinterpret_cast<const uint8_t*>(module);
    const uint8_t* t = base + read32(base + read32(base + 0x3C) + 24 + 112);
    const uint8_t *functions = base + read32(t + 28), *names = base + read32(t + 32), *ordinals = base + read32(t + 36);
    const char* previous = "";
    void* foundFunction = nullptr;
    sortedNames = true;
    for (uint32_t i = 0; i < read32(t + 24); ++i) {
        const auto* name = reinterpret_cast<const char*>(base + read32(names + 4 * i));
        if (std::strcmp(previous, name) >= 0) sortedNames = false;
        previous = name;
        uint16_t ordinal = 0;
        std::memcpy(&ordinal, ordinals + 2 * i, 2);
        if (std::strcmp(name, searched) == 0) foundFunction = const_cast<uint8_t*>(base + read32(functions + 4 * static_cast<size_t>(ordinal)));
    }
    return foundFunction;
}

struct ProcessCount {
    int itemCount = 0;
    bool seesSelf = false;
};

ProcessCount countProcesses(void* create, void* firstEntry, void* nextEntry) {
    ProcessCount c;
    const HANDLE h = reinterpret_cast<decltype(&CreateToolhelp32Snapshot)>(create)(TH32CS_SNAPPROCESS, 0);
    if (h == INVALID_HANDLE_VALUE) return c;
    PROCESSENTRY32W e{};
    e.dwSize = sizeof(e);
    for (BOOL ok = reinterpret_cast<decltype(&Process32FirstW)>(firstEntry)(h, &e); ok; ok = reinterpret_cast<decltype(&Process32NextW)>(nextEntry)(h, &e)) {
        ++c.itemCount;
        c.seesSelf = c.seesSelf || e.th32ProcessID == GetCurrentProcessId();
    }
    CloseHandle(h);
    return c;
}

int failure(const char* text) {
    std::printf("RELAY: FAILED, %s\n", text);
    return 1;
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const HMODULE kernelbase = GetModuleHandleW(L"kernelbase.dll"), kernel32 = GetModuleHandleW(L"kernel32.dll");
    bool sortedNames = false;
    const bool isPresent = walkExports(kernelbase, "CreateToolhelp32Snapshot", sortedNames) != nullptr;
    std::printf("before: function %s in kernelbase.dll\n", isPresent ? "already present" : "missing");
    if (isPresent) return failure("this version of Windows does not allow the test");

    std::string cause;
    if (!relay::install(cause)) return failure(cause.c_str());

    void* f[3] = {};
    const char* const names[3] = {"CreateToolhelp32Snapshot", "Process32FirstW", "Process32NextW"};
    for (int i = 0; i < 3; ++i) {
        f[i] = walkExports(kernelbase, names[i], sortedNames);
        if (!sortedNames) return failure("names not sorted");
        if (!f[i]) return failure("name not found by walking");
        if (reinterpret_cast<void*>(GetProcAddress(kernelbase, names[i])) != f[i]) return failure("name not found by Windows");
    }
    // The same list through both paths. Programs can start in between: a small difference is normal.
    const ProcessCount a = countProcesses(f[0], f[1], f[2]);
    const ProcessCount b = countProcesses(reinterpret_cast<void*>(GetProcAddress(kernel32, names[0])), reinterpret_cast<void*>(GetProcAddress(kernel32, names[1])),
                             reinterpret_cast<void*>(GetProcAddress(kernel32, names[2])));
    std::printf("programs: %d through the relay, %d without\n", a.itemCount, b.itemCount);
    if (!a.seesSelf || !b.seesSelf || a.itemCount < 2 || a.itemCount > b.itemCount + 20 || b.itemCount > a.itemCount + 20) return failure("different lists");

    // Windows must still be able to load a DLL that depends on kernelbase.dll.
    if (GetModuleHandleW(L"winhttp.dll") || !LoadLibraryW(L"winhttp.dll")) return failure("loading another DLL");
    relay::note(true);
    std::printf("RELAY: SUCCESS\n");
    return 0;
}
