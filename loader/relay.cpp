#include "relay.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "../src/journal.h"
#include "../src/platform.h"

namespace {

constexpr size_t PAGE_BYTES = 4096, STEP = 16, MAX = PAGE_BYTES / STEP;  // one page of code, then one page of data
constexpr size_t COUNTERS = MAX * 8;                                     // after the addresses, in the data page

struct Function {
    std::string name;
    size_t entry = 0;        // position in the DLL's address table
    void* realFunction = nullptr;
    bool noted = false;
};

// A relayed DLL, with its own jump area.
struct Relay {
    const wchar_t* dll;
    const char* title;
    bool (*appliesTo)(const char* name, const char* forwarder);
    uint8_t* base = nullptr;
    uint8_t* addresses = nullptr;
    uint8_t* relayArea = nullptr;
    std::vector<Function> functions;

    volatile LONG* counter(size_t i) const { return reinterpret_cast<volatile LONG*>(relayArea + PAGE_BYTES + COUNTERS + 4 * i); }
};

bool startsWith(const char* text, const char* start) { return _strnicmp(text, start, std::strlen(start)) == 0; }

bool isRegistry(const char* name, const char* forwarder) { return std::strncmp(name, "Reg", 3) == 0 && startsWith(forwarder, "api-ms-win-core-registry-"); }

Relay registry{L"advapi32.dll", "registry", isRegistry};
Relay processFunctions{L"kernelbase.dll", "process list", nullptr};

template <class T>
T fetch(const uint8_t* p) {
    T v{};
    std::memcpy(&v, p, sizeof(v));
    return v;
}

// Table addresses are 32-bit offsets from the start of the DLL: the area must be located after it, within reach.
uint8_t* reserveAfter(const uint8_t* base, size_t image, size_t byteCount) {
    constexpr uintptr_t GRANULARITY = 0x10000, REACH = 0xFFFF0000;
    const auto start = reinterpret_cast<uintptr_t>(base);
    for (uintptr_t a = (start + image + GRANULARITY - 1) & ~(GRANULARITY - 1); a + byteCount < start + REACH; a += GRANULARITY)
        if (void* z = VirtualAllocFromApp(reinterpret_cast<void*>(a), byteCount, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) return static_cast<uint8_t*>(z);
    return nullptr;
}

// Counts the call, then jumps to the real function. Arguments, stack and result stay untouched.
void writeJump(const Relay& r, size_t i) {
    uint8_t* const code = r.relayArea + STEP * i;
    uint8_t* const target = r.relayArea + PAGE_BYTES + 8 * i;
    std::memcpy(target, &r.functions[i].realFunction, 8);
    const uint8_t pattern[STEP] = {0xF0, 0xFF, 0x05, 0, 0, 0, 0,  // lock inc dword ptr [counter]
                                 0xFF, 0x25, 0, 0, 0, 0,          // jmp qword ptr [target]
                                 0xCC, 0xCC, 0xCC};
    std::memcpy(code, pattern, STEP);
    const auto toCounter = static_cast<int32_t>(r.relayArea + PAGE_BYTES + COUNTERS + 4 * i - (code + 7));
    const auto toTarget = static_cast<int32_t>(target - (code + 13));
    std::memcpy(code + 3, &toCounter, 4);
    std::memcpy(code + 9, &toTarget, 4);
}

bool installRelay(Relay& r, std::string& cause) {
    const auto failure = [&](const std::string& c) { cause = std::string("relay, ") + r.title + ": " + c; return false; };
    const HMODULE module = hidden().loadLibraryEx ? hidden().loadLibraryEx(r.dll, nullptr, 0) : nullptr;
    if (!module || !hidden().virtualProtect) return failure("DLL or VirtualProtect unavailable");

    r.base = reinterpret_cast<uint8_t*>(module);
    const uint8_t* const ntHeader = r.base + fetch<uint32_t>(r.base + 0x3C);
    const uint32_t image = fetch<uint32_t>(ntHeader + 24 + 56), table = fetch<uint32_t>(ntHeader + 24 + 112), byteSize = fetch<uint32_t>(ntHeader + 24 + 116);
    if (!table || !byteSize) return failure("export table missing");
    const uint8_t* const t = r.base + table;
    const uint32_t itemCount = fetch<uint32_t>(t + 24);
    const size_t byteCount = 4 * static_cast<size_t>(fetch<uint32_t>(t + 20));
    r.addresses = r.base + fetch<uint32_t>(t + 28);
    const uint8_t *const names = r.base + fetch<uint32_t>(t + 32), *const ordinals = r.base + fetch<uint32_t>(t + 36);

    for (uint32_t i = 0; i < itemCount; ++i) {
        const auto* name = reinterpret_cast<const char*>(r.base + fetch<uint32_t>(names + 4 * i));
        const size_t ordinal = fetch<uint16_t>(ordinals + 2 * i);
        const uint32_t target = fetch<uint32_t>(r.addresses + 4 * ordinal);
        if (target < table || target >= table + byteSize || !r.appliesTo(name, reinterpret_cast<const char*>(r.base + target))) continue;
        // Windows follows the forwarder: this is the function an ordinary program would get.
        if (void* const realFunction = reinterpret_cast<void*>(GetProcAddress(module, name))) r.functions.push_back({name, ordinal, realFunction, false});
    }
    if (r.functions.empty()) {
        journal::line(std::string("    relay, ") + r.title + ": not needed, no forwarder");
        return true;
    }
    if (r.functions.size() > MAX) return failure("too many functions");

    r.relayArea = reserveAfter(r.base, image, 2 * PAGE_BYTES);
    if (!r.relayArea) return failure("no free memory within reach of the DLL");
    for (size_t i = 0; i < r.functions.size(); ++i) writeJump(r, i);
    ULONG before = 0;
    if (!VirtualProtectFromApp(r.relayArea, PAGE_BYTES, PAGE_EXECUTE_READ, &before)) return failure(format("switch to executable refused, error %lu", GetLastError()));
    FlushInstructionCache(GetCurrentProcess(), r.relayArea, PAGE_BYTES);

    DWORD protection = 0, ignoredArg = 0;
    if (!hidden().virtualProtect(r.addresses, byteCount, PAGE_READWRITE, &protection)) return failure(format("table cannot be modified, error %lu", GetLastError()));
    for (size_t i = 0; i < r.functions.size(); ++i) {
        const auto position = static_cast<uint32_t>(r.relayArea + STEP * i - r.base);
        std::memcpy(r.addresses + 4 * r.functions[i].entry, &position, 4);
    }
    if (!hidden().virtualProtect(r.addresses, byteCount, protection, &ignoredArg)) return failure(format("protection not restored, error %lu", GetLastError()));
    journal::line(format("    relay, %s: %zu functions lead to the real Windows function", r.title, r.functions.size()));
    return true;
}

struct NameList {
    HMODULE module;
    const std::vector<const char*>* names;
    std::vector<FARPROC>* addresses;
};

// What Windows answers for each name.
bool query(HMODULE module, const std::vector<const char*>& names, std::vector<FARPROC>& addresses) {
    addresses.assign(names.size(), nullptr);
    NameList n{module, &names, &addresses};
    Crash crash;
    return callGuarded([](void* p) {
        auto& x = *static_cast<NameList*>(p);
        for (size_t i = 0; i < x.names->size(); ++i) (*x.addresses)[i] = GetProcAddress(x.module, (*x.names)[i]);
    }, &n, crash);
}

// mmo64.dll looks for the process list in kernelbase.dll; on Xbox, only kernel32.dll offers it.
// The relay therefore adds these names to kernelbase.dll's exports, in memory. Original exports, ordinals and addresses stay the same.
bool addProcessFunctions(Relay& r, std::string& cause) {
    const auto failure = [&](const std::string& c) { cause = std::string("relay, ") + r.title + ": " + c; return false; };
    if (!hidden().loadLibraryEx || !hidden().virtualProtect) return failure("LoadLibraryEx or VirtualProtect unavailable");
    const HMODULE module = hidden().loadLibraryEx(r.dll, nullptr, 0), source = hidden().loadLibraryEx(L"kernel32.dll", nullptr, 0);
    if (!module || !source) return failure("DLL unavailable");

    r.base = reinterpret_cast<uint8_t*>(module);
    const uint8_t* const ntHeader = r.base + fetch<uint32_t>(r.base + 0x3C);
    const uint32_t image = fetch<uint32_t>(ntHeader + 24 + 56), table = fetch<uint32_t>(ntHeader + 24 + 112);
    if (!table) return failure("export table missing");
    uint8_t* const t = r.base + table;
    const uint32_t functionCount = fetch<uint32_t>(t + 20), nameCount = fetch<uint32_t>(t + 24);
    const uint32_t functionsRva = fetch<uint32_t>(t + 28);
    const uint8_t *const names = r.base + fetch<uint32_t>(t + 32), *const ordinals = r.base + fetch<uint32_t>(t + 36);

    struct Export {
        const char* name;
        uint32_t rva;
        uint16_t ordinal;
    };
    std::vector<Export> exports;
    std::vector<const char*> previousNames;
    for (uint32_t i = 0; i < nameCount; ++i) {
        const uint32_t rva = fetch<uint32_t>(names + 4 * i);
        const auto* name = reinterpret_cast<const char*>(r.base + rva);
        exports.push_back({name, rva, fetch<uint16_t>(ordinals + 2 * i)});
        previousNames.push_back(name);
    }
    const auto before = [](const Export& a, const Export& b) { return std::strcmp(a.name, b.name) < 0; };
    if (!std::is_sorted(exports.begin(), exports.end(), before)) return failure("names not sorted");

    for (const char* name : {"CreateToolhelp32Snapshot", "Process32First", "Process32Next", "Process32FirstW", "Process32NextW", "Module32First",
                            "Module32Next", "Module32FirstW", "Module32NextW"}) {
        if (std::binary_search(exports.begin(), exports.end(), Export{name, 0, 0}, before)) continue;  // already offered: nothing to do
        if (void* const realFunction = reinterpret_cast<void*>(GetProcAddress(source, name))) r.functions.push_back({name, functionCount + r.functions.size(), realFunction, false});
    }
    if (r.functions.empty()) {
        journal::line(std::string("    relay, ") + r.title + ": not needed, nothing to add");
        return true;
    }
    const size_t additions = r.functions.size();
    if (functionCount + additions > 0xFFFF) return failure("too many functions");

    // After the two usual pages: addresses, names, ordinals, then the text of the added names.
    const size_t addressesOffset = 2 * PAGE_BYTES, namesOffset = addressesOffset + 4 * (functionCount + additions), ordinalsOffset = namesOffset + 4 * (nameCount + additions);
    const size_t textsOffset = ordinalsOffset + 2 * (nameCount + additions);
    size_t byteCount = textsOffset;
    for (const Function& f : r.functions) byteCount += f.name.size() + 1;
    byteCount = (byteCount + PAGE_BYTES - 1) / PAGE_BYTES * PAGE_BYTES;
    r.relayArea = reserveAfter(r.base, image, byteCount);
    if (!r.relayArea) return failure("no free memory within reach of the DLL");
    const auto relayAreaRva = static_cast<uint32_t>(r.relayArea - r.base);

    r.addresses = r.relayArea + addressesOffset;
    std::memcpy(r.addresses, r.base + functionsRva, 4 * static_cast<size_t>(functionCount));
    size_t text = textsOffset;
    for (size_t i = 0; i < additions; ++i) {
        const Function& f = r.functions[i];
        writeJump(r, i);
        const auto position = static_cast<uint32_t>(relayAreaRva + STEP * i);
        std::memcpy(r.addresses + 4 * f.entry, &position, 4);
        std::memcpy(r.relayArea + text, f.name.c_str(), f.name.size() + 1);
        exports.push_back({reinterpret_cast<const char*>(r.relayArea + text), static_cast<uint32_t>(relayAreaRva + text), static_cast<uint16_t>(f.entry)});
        text += f.name.size() + 1;
    }
    std::sort(exports.begin(), exports.end(), before);
    for (size_t i = 0; i < exports.size(); ++i) {
        std::memcpy(r.relayArea + namesOffset + 4 * i, &exports[i].rva, 4);
        std::memcpy(r.relayArea + ordinalsOffset + 2 * i, &exports[i].ordinal, 2);
    }
    ULONG previousProtection = 0;
    if (!VirtualProtectFromApp(r.relayArea, PAGE_BYTES, PAGE_EXECUTE_READ, &previousProtection) ||
        !VirtualProtectFromApp(r.relayArea + 2 * PAGE_BYTES, byteCount - 2 * PAGE_BYTES, PAGE_READONLY, &previousProtection))
        return failure(format("protection of the area refused, error %lu", GetLastError()));
    FlushInstructionCache(GetCurrentProcess(), r.relayArea, PAGE_BYTES);

    std::vector<FARPROC> answersBefore, answersAfter;
    if (!query(module, previousNames, answersBefore)) return failure("cannot read the exports");

    // Names and ordinals change together, in one write; the counts go up last, and come down first when undoing.
    const LONG64 namesAndOrdinalsBefore = fetch<LONG64>(t + 32);
    const auto namesAndOrdinals = static_cast<LONG64>(static_cast<uint64_t>(relayAreaRva + namesOffset) | static_cast<uint64_t>(relayAreaRva + ordinalsOffset) << 32);
    const auto put32 = [&](size_t o, size_t v) { InterlockedExchange(reinterpret_cast<volatile LONG*>(t + o), static_cast<LONG>(static_cast<uint32_t>(v))); };
    const auto putPair = [&](LONG64 v) { InterlockedExchange64(reinterpret_cast<volatile LONG64*>(t + 32), v); };
    DWORD protection = 0, ignoredArg = 0;
    if (!hidden().virtualProtect(t, 40, PAGE_READWRITE, &protection)) return failure(format("table cannot be modified, error %lu", GetLastError()));
    put32(28, relayAreaRva + addressesOffset);
    putPair(namesAndOrdinals);
    put32(20, functionCount + additions);
    put32(24, nameCount + additions);

    // Windows must answer exactly as before for every original function. Otherwise everything is put back.
    const bool consumed = query(module, previousNames, answersAfter);
    const bool identical = consumed && answersBefore == answersAfter;
    if (!identical) {
        put32(24, nameCount);
        put32(20, functionCount);
        putPair(namesAndOrdinalsBefore);
        put32(28, functionsRva);
    }
    const bool restored = hidden().virtualProtect(t, 40, protection, &ignoredArg) != 0;
    if (!identical) return failure("the original functions no longer answered the same way, table put back");
    for (const Function& x : r.functions)
        if (reinterpret_cast<const uint8_t*>(GetProcAddress(module, x.name.c_str())) != r.base + fetch<uint32_t>(r.addresses + 4 * x.entry))
            return failure(x.name + " added but not found by Windows");
    if (!restored) return failure(format("protection not restored, error %lu", GetLastError()));
    journal::line(format("    relay, %s: %zu functions added to kernelbase.dll, %u original ones unchanged", r.title, additions, nameCount));
    return true;
}

struct Trial {
    void *relay, *isDirect;
    LONG a, b;
};

// Calls `name` through the modified table, then directly: both answers must match. The counter then restarts from zero.
bool check(Relay& r, const char* name, void (*callIt)(void*), std::string& cause) {
    for (size_t i = 0; i < r.functions.size(); ++i) {
        if (r.functions[i].name != name) continue;
        Trial e{r.base + fetch<uint32_t>(r.addresses + 4 * r.functions[i].entry), r.functions[i].realFunction, 0, 0};
        Crash crash;
        if (!callGuarded(callIt, &e, crash)) { cause = std::string("relay, check of ") + name + format(": exception %08lx", crash.code); return false; }
        if (e.a != e.b || *r.counter(i) < 1) { cause = std::string("relay, check of ") + name + format(": %ld instead of %ld", e.a, e.b); return false; }
        *r.counter(i) = 0;
    }
    return true;
}

// Closing a null key: no effect, returns an error.
void tryRegistry(void* p) {
    auto& e = *static_cast<Trial*>(p);
    using Close = LONG(WINAPI*)(HKEY);
    e.a = reinterpret_cast<Close>(e.relay)(nullptr);
    e.b = reinterpret_cast<Close>(e.isDirect)(nullptr);
}

// Ask for the process list, then give it back without reading it.
void tryProcesses(void* p) {
    auto& e = *static_cast<Trial*>(p);
    using CreateFn = HANDLE(WINAPI*)(DWORD, DWORD);
    const auto received = [](void* f) {
        const HANDLE h = reinterpret_cast<CreateFn>(f)(2, 0);
        if (h == INVALID_HANDLE_VALUE) return LONG{0};
        CloseHandle(h);
        return LONG{1};
    };
    e.a = received(e.relay);
    e.b = received(e.isDirect);
}

}  // namespace

namespace relay {

bool install(std::string& cause) {
    return installRelay(registry, cause) && check(registry, "RegCloseKey", tryRegistry, cause) && addProcessFunctions(processFunctions, cause) &&
           check(processFunctions, "CreateToolhelp32Snapshot", tryProcesses, cause);
}

void note(bool ending) {
    for (Relay* r : {&registry, &processFunctions}) {
        if (!r->relayArea) continue;
        std::string s;
        for (size_t i = 0; i < r->functions.size(); ++i) {
            const LONG n = *r->counter(i);
            if (!n || (!ending && r->functions[i].noted)) continue;
            r->functions[i].noted = true;
            s += (s.empty() ? "" : ", ") + r->functions[i].name + (ending ? format(" x%ld", n) : std::string());
        }
        if (s.empty() && !ending) continue;
        journal::line(std::string("    relay, ") + r->title + (s.empty() ? ": never used" : (ending ? ", total: " : ", first call: ") + s));
    }
}

}  // namespace relay
