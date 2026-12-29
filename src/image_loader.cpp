#include "image_loader.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#include "journal.h"

namespace {

std::string lowercase(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

// ---- Substitutes used only when the original function is missing ---------------------------------------------------

LPVOID WINAPI substVirtualAlloc(LPVOID address, SIZE_T byteSize, DWORD type, DWORD protection) {
    return VirtualAllocFromApp(address, byteSize, type, protection);
}
BOOL WINAPI substVirtualProtect(LPVOID address, SIZE_T byteSize, DWORD protection, PDWORD previousProtection) {
    return VirtualProtectFromApp(address, byteSize, protection, previousProtection);
}
HANDLE WINAPI substCreateFileW(LPCWSTR name, DWORD accessMode, DWORD shareMode, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD options,
                               HANDLE pattern) {
    CREATEFILE2_EXTENDED_PARAMETERS p{};
    p.dwSize = sizeof(p);
    p.dwFileAttributes = options & 0x0000FFFFu;
    p.dwFileFlags = options & 0xFFF00000u;
    p.dwSecurityQosFlags = options & 0x000F0000u;
    p.lpSecurityAttributes = security;
    p.hTemplateFile = pattern;
    return CreateFile2(name, accessMode, shareMode, disposition, &p);
}
HANDLE WINAPI substCreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES security, DWORD protection, DWORD high, DWORD low, LPCWSTR name) {
    return CreateFileMappingFromApp(file, security, protection, (static_cast<ULONG64>(high) << 32) | low, name);
}
LPVOID WINAPI substMapViewOfFile(HANDLE mapping, DWORD accessMode, DWORD high, DWORD low, SIZE_T byteSize) {
    return MapViewOfFileFromApp(mapping, accessMode, (static_cast<ULONG64>(high) << 32) | low, byteSize);
}

void* substitute(const std::string& name) {
    static const std::map<std::string, void*> table = {
        {"VirtualAlloc", reinterpret_cast<void*>(&substVirtualAlloc)},
        {"VirtualProtect", reinterpret_cast<void*>(&substVirtualProtect)},
        {"CreateFileW", reinterpret_cast<void*>(&substCreateFileW)},
        {"CreateFileMappingW", reinterpret_cast<void*>(&substCreateFileMappingW)},
        {"MapViewOfFile", reinterpret_cast<void*>(&substMapViewOfFile)},
    };
    const auto i = table.find(name);
    return i == table.end() ? nullptr : i->second;
}

// ---- Provider libraries -------------------------------------------------------------------------------------------------

HMODULE provider(const std::string& dll) {
    static std::map<std::string, HMODULE> cache;
    static std::mutex lockMutex;
    const std::lock_guard guard(lockMutex);
    const std::string key = lowercase(dll);
    const auto foundAt = cache.find(key);
    if (foundAt != cache.end()) return foundAt->second;

    HMODULE module = hidden().loadLibraryEx ? hidden().loadLibraryEx(toWide(dll).c_str(), nullptr, 0) : nullptr;
    // The C++ runtime of UWP apps has another name.
    static const std::map<std::string, const wchar_t*> runtimes = {
        {"vcruntime140.dll", L"vcruntime140_app.dll"},
        {"vcruntime140_1.dll", L"vcruntime140_1_app.dll"},
    };
    const auto r = runtimes.find(key);
    if (!module && r != runtimes.end()) module = LoadPackagedLibrary(r->second, 0);
    cache.emplace(key, module);
    return module;
}

// Address of an imported function, nullptr if the console does not have it.
void* resolve(const Import& i) {
    const char* key = i.name.empty() ? reinterpret_cast<const char*>(static_cast<uintptr_t>(i.number)) : i.name.c_str();
    if (const HMODULE module = provider(i.dll))
        if (const FARPROC address = GetProcAddress(module, key)) return reinterpret_cast<void*>(address);
    if (i.name.empty()) return nullptr;
    for (const HMODULE module : {hidden().kernelbase, hidden().ntdll})
        if (module)
            if (const FARPROC address = GetProcAddress(module, key)) return reinterpret_cast<void*>(address);
    return substitute(i.name);
}

// ---- Stubs for missing imports -----------------------------------------------------------------------------------------

std::mutex stubMutex;
std::vector<std::string> stubNames;
std::set<size_t> calledStubs;

uint64_t __stdcall missingImportCalled(size_t index) {
    {
        const std::lock_guard guard(stubMutex);
        if (calledStubs.insert(index).second && index < stubNames.size())
            journal::line("    missing import called: " + stubNames[index]);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

constexpr size_t STUB_SIZE = 48;

// One stub per missing import: mov rcx, index; call missingImportCalled; ret.
uint8_t* createStubs(const std::vector<std::string>& names, DWORD& error) {
    size_t firstEntry;
    {
        const std::lock_guard guard(stubMutex);
        firstEntry = stubNames.size();
        stubNames.insert(stubNames.end(), names.begin(), names.end());
    }
    const size_t byteSize = names.size() * STUB_SIZE;
    auto* relayArea = static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, byteSize, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    if (!relayArea) { error = GetLastError(); return nullptr; }
    std::memset(relayArea, 0xCC, byteSize);
    const auto target = reinterpret_cast<uint64_t>(&missingImportCalled);
    for (size_t i = 0; i < names.size(); ++i) {
        uint8_t code[] = {0x48, 0x83, 0xEC, 0x28,              // sub rsp, 28h
                          0x48, 0xB9, 0, 0, 0, 0, 0, 0, 0, 0,  // mov rcx, index
                          0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0,  // mov rax, target
                          0xFF, 0xD0,                          // call rax
                          0x48, 0x83, 0xC4, 0x28,              // add rsp, 28h
                          0xC3};                               // ret
        const uint64_t index = firstEntry + i;
        std::memcpy(code + 6, &index, 8);
        std::memcpy(code + 16, &target, 8);
        static_assert(sizeof(code) <= STUB_SIZE);
        std::memcpy(relayArea + i * STUB_SIZE, code, sizeof(code));
    }
    ULONG previousProtection = 0;
    if (!VirtualProtectFromApp(relayArea, byteSize, PAGE_EXECUTE_READ, &previousProtection)) {
        error = GetLastError();
        VirtualFree(relayArea, 0, MEM_RELEASE);
        return nullptr;
    }
    FlushInstructionCache(GetCurrentProcess(), relayArea, byteSize);
    return relayArea;  // never freed: the module may keep these addresses
}

bool protect(void* address, size_t byteSize, DWORD protection, DWORD& previousProtection, DWORD& error) {
    ULONG a = 0;
    if (VirtualProtectFromApp(address, byteSize, protection, &a)) { previousProtection = a; return true; }
    error = GetLastError();
    return hidden().virtualProtect && hidden().virtualProtect(address, byteSize, protection, &previousProtection);
}

bool linkImports(Module& m, std::string& cause) {
    std::vector<Import> imports;
    if (!m.pe.imports(imports, cause)) return false;
    if (imports.empty()) return true;

    struct ImportSlot { uint32_t rva; void* address; };
    std::vector<ImportSlot> importSlots;
    std::vector<size_t> toStub;
    uint32_t start = UINT32_MAX, ending = 0;
    for (const auto& i : imports) {
        void* const address = resolve(i);
        if (!address) {
            toStub.push_back(importSlots.size());
            m.absentImports.push_back(i.dll + "!" + i.label());
        }
        importSlots.push_back({i.rvaIat, address});
        start = (std::min)(start, i.rvaIat);
        ending = (std::max)(ending, i.rvaIat + 8);
    }
    DWORD error = 0;
    if (!toStub.empty()) {
        uint8_t* stubs = createStubs(m.absentImports, error);
        if (!stubs) { cause = format("cannot create import stubs, error %lu", error); return false; }
        for (size_t i = 0; i < toStub.size(); ++i) importSlots[toStub[i]].address = stubs + i * STUB_SIZE;
    }
    if (static_cast<size_t>(ending) > m.byteSize) { cause = "import table outside the image"; return false; }

    // Windows maps the import table as read-only.
    DWORD previousProtection = 0;
    if (!protect(m.base + start, ending - start, PAGE_READWRITE, previousProtection, error)) {
        cause = format("import table cannot be modified, error %lu", error);
        return false;
    }
    for (const auto& c : importSlots) std::memcpy(m.base + c.rva, &c.address, sizeof(c.address));
    if (!protect(m.base + start, ending - start, previousProtection, previousProtection, error))
        journal::line(format("    import table protection not restored, error %lu", error));
    return true;
}

}  // namespace

bool loadWithSystem(const std::wstring& filePath, Module& m, std::string& cause) {
    m = Module{};
    if (!hidden().loadLibraryEx) { cause = "LoadLibraryExW not found"; return false; }
    // For an EXE, Windows maps the image without linking its imports or calling its entry point.
    const HMODULE h = hidden().loadLibraryEx(filePath.c_str(), nullptr, 0);
    if (!h) { cause = format("LoadLibraryExW, error %lu", GetLastError()); return false; }
    m.base = reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(h) & ~static_cast<uintptr_t>(3));
    ImagePe headers;
    if (!headers.parse(m.base, 4096, true, cause)) return false;
    m.byteSize = headers.imageSize();
    return m.pe.parse(m.base, m.byteSize, true, cause) && linkImports(m, cause);
}

bool hookImports(Module& m, const std::vector<Hook>& hooks, std::string& cause) {
    std::vector<Import> imports;
    if (!m.pe.imports(imports, cause)) return false;
    struct ImportSlot { uint32_t rva; const Hook* hook; };
    std::vector<ImportSlot> importSlots;
    for (const auto& d : hooks) {
        bool foundAt = false;
        for (const auto& i : imports) {
            if (d.dll && lowercase(i.dll) != lowercase(d.dll)) continue;
            if (i.name.empty() ? (d.number == 0 || i.number != d.number) : i.name != d.name) continue;
            importSlots.push_back({i.rvaIat, &d});
            foundAt = true;
        }
        if (!foundAt && d.required) { cause = std::string("import not found: ") + d.name; return false; }
    }
    // Original addresses first: a replacement can be called as soon as it is in place.
    for (const auto& c : importSlots)
        if (c.hook->originalFunction) std::memcpy(c.hook->originalFunction, m.base + c.rva, sizeof(void*));
    for (const auto& c : importSlots) {
        DWORD previousProtection = 0, error = 0;
        if (!protect(m.base + c.rva, sizeof(void*), PAGE_READWRITE, previousProtection, error)) {
            cause = std::string("import ") + c.hook->name + format(" cannot be replaced, error %lu", error);
            return false;
        }
        std::memcpy(m.base + c.rva, &c.hook->address, sizeof(void*));
        if (!protect(m.base + c.rva, sizeof(void*), previousProtection, previousProtection, error))
            journal::line(format("    import table protection not restored, error %lu", error));
    }
    return true;
}

bool openModule(HMODULE loadedModule, Module& m, std::string& cause) {
    m = Module{};
    m.base = reinterpret_cast<uint8_t*>(reinterpret_cast<uintptr_t>(loadedModule) & ~static_cast<uintptr_t>(3));
    ImagePe headers;
    if (!headers.parse(m.base, 4096, true, cause)) return false;
    m.byteSize = headers.imageSize();
    return m.pe.parse(m.base, m.byteSize, true, cause);
}

std::vector<std::string> calledMissingImports() {
    const std::lock_guard guard(stubMutex);
    std::vector<std::string> names;
    for (const size_t i : calledStubs)
        if (i < stubNames.size()) names.push_back(stubNames[i]);
    return names;
}
