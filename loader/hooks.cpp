#include "hooks.h"

#include <atomic>
#include <cstring>
#include <map>
#include <mutex>

#include "../src/diagnostic.h"
#include "../src/journal.h"
#include "network.h"
#include "sdl.h"
#include "session.h"

namespace {

std::string fileName(const std::wstring& filePath) {
    std::string s = toUtf8(filePath.substr(filePath.find_last_of(L"\\/") + 1));
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

std::wstring fromAnsi(const char* s) {
    if (!s) return {};
    const int n = MultiByteToWideChar(CP_ACP, 0, s, -1, nullptr, 0);
    std::wstring w(n > 0 ? static_cast<size_t>(n) : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_ACP, 0, s, -1, w.data(), n);
    while (!w.empty() && w.back() == L'\0') w.pop_back();
    return w;
}

// ---- Exits requested by the client --------------------------------------------------------------------------------------------

[[noreturn]] void stop(const char* function, unsigned code) {
    const std::string cause = format("the client requests an exit through %s(%u)", function, code);
    Crash a;
    recordCallers(a);
    journal::step(cause);
    for (int i = 0; i < a.depth; ++i) {
        const auto p = reinterpret_cast<uintptr_t>(a.stack[i]), start = reinterpret_cast<uintptr_t>(session::client().base);
        if (p >= start && p - start < session::client().byteSize)
            journal::line(format("    caller: image+%llx", static_cast<unsigned long long>(p - start)));
    }
    session::endSession(session::Ending::ClientExit, cause);
    session::freeze();
}
void __cdecl exitClient(int code) { stop("exit", static_cast<unsigned>(code)); }
void __cdecl exitNow(int code) { stop("_exit", static_cast<unsigned>(code)); }
void __cdecl abortClient() { stop("abort", 3); }
void __cdecl terminateClient() { stop("terminate", 3); }

BOOL WINAPI endProcess(HANDLE processHandle, UINT code) {
    if (processHandle == GetCurrentProcess() || GetProcessId(processHandle) == GetCurrentProcessId()) stop("TerminateProcess", code);
    session::noteOnce("stopping another process: refused");
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

BOOL WINAPI createProcess(LPCWSTR program, LPWSTR command, void*, void*, BOOL, DWORD, void*, LPCWSTR, void*, void*) {
    // Only the program is recorded: the rest of the command could contain personal data.
    std::wstring p = program ? program : command ? command : L"";
    if (!program) p = !p.empty() && p[0] == L'"' ? p.substr(1, p.find(L'"', 1) - 1) : p.substr(0, p.find(L' '));
    session::noteOnce("new process: refused: " + session::shortPath(p));
    if (fileName(p) == "pokemmo.exe") session::requestRestart();
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

// ---- Program identity -------------------------------------------------------------------------------------------------------------
// Inside the UWP app, "the current program" is the loader. The client must find PokeMMO.exe there, with no arguments.

int argumentCount = 1;
std::string programAnsi;
char* arguments[2] = {};
char** argumentList = arguments;
int* __cdecl argcClient() { return &argumentCount; }
char*** __cdecl argvClient() { return &argumentList; }

HMODULE moduleClient() { return reinterpret_cast<HMODULE>(session::client().base); }

DWORD(WINAPI* moduleNameW)(HMODULE, LPWSTR, DWORD) = nullptr;
DWORD(WINAPI* moduleNameA)(HMODULE, LPSTR, DWORD) = nullptr;
HMODULE(WINAPI* moduleHandleW)(LPCWSTR) = nullptr;
HMODULE(WINAPI* moduleHandleA)(LPCSTR) = nullptr;
DWORD WINAPI clientModuleNameW(HMODULE m, LPWSTR s, DWORD n) { return moduleNameW(m ? m : moduleClient(), s, n); }
DWORD WINAPI clientModuleNameA(HMODULE m, LPSTR s, DWORD n) { return moduleNameA(m ? m : moduleClient(), s, n); }
HMODULE WINAPI clientModuleHandleW(LPCWSTR name) { return name ? moduleHandleW(name) : moduleClient(); }
HMODULE WINAPI clientModuleHandleA(LPCSTR name) { return name ? moduleHandleA(name) : moduleClient(); }

// ---- Libraries -----------------------------------------------------------------------------------------------------------------------

std::mutex lockMutex;
std::wstring sdlPath;
void hookLwjgl(HMODULE lwjgl);

HMODULE loadLib(const std::wstring& filePath, DWORD options) {
    const std::string name = fileName(filePath), shortName = session::shortPath(filePath);
    if (name == "sdl3.dll" || name == "sdl3") {
        const std::lock_guard guard(lockMutex);
        sdlPath = filePath;
        session::noteOnce("library: " + shortName + " -> SDL3-UWP from the package");
        return sdl::moduleHandle();
    }
    if (name == "opengl32.dll" || name == "opengl32") {
        session::noteOnce("library: " + shortName + " -> Mesa from the package");
        return sdl::opengl();
    }
    if (network::isRefusedDll(name)) {
        session::noteOnce("network REFUSED: library " + shortName);
        SetLastError(ERROR_MOD_NOT_FOUND);
        return nullptr;
    }
    // Marker written before the attempt: if the DLL's initialization kills the app, the next launch knows which one it was.
    journal::step("library requested: " + shortName);
    const HMODULE h = hidden().loadLibraryEx(filePath.c_str(), nullptr, options);
    const DWORD error = GetLastError();
    session::noteOnce("library: " + shortName + (h ? " -> loaded" : format(" -> failed, error %lu", error)));
    if (h && name == "lwjgl.dll") hookLwjgl(h);
    SetLastError(error);
    return h;
}
HMODULE WINAPI loadW(LPCWSTR name) { return loadLib(name ? name : L"", 0); }
HMODULE WINAPI loadA(LPCSTR name) { return loadLib(fromAnsi(name), 0); }

FARPROC WINAPI lookupFunction(HMODULE m, LPCSTR name) {
    if (m == sdl::moduleHandle()) {
        void* a = sdl::address(name);
        if (!a) SetLastError(ERROR_PROC_NOT_FOUND);
        return reinterpret_cast<FARPROC>(a);
    }
    void* a = nullptr;
    if (network::replaceLookup(m, name, a)) return reinterpret_cast<FARPROC>(a);
    return GetProcAddress(m, name);
}
// SDL and Mesa belong to the loader: the game cannot unload them.
BOOL WINAPI freeLib(HMODULE m) { return m == sdl::moduleHandle() || m == sdl::opengl() ? TRUE : FreeLibrary(m); }

DWORD(WINAPI* lwjglModuleName)(HMODULE, LPWSTR, DWORD) = nullptr;
DWORD WINAPI moduleNameFromLwjgl(HMODULE m, LPWSTR s, DWORD n) {
    if (m != sdl::moduleHandle()) return lwjglModuleName(m, s, n);
    const std::lock_guard guard(lockMutex);
    if (!s || n == 0) return 0;
    const bool tooShort = sdlPath.size() >= n;
    const size_t copied = tooShort ? n - 1 : sdlPath.size();
    std::memcpy(s, sdlPath.data(), copied * sizeof(wchar_t));
    s[copied] = L'\0';
    SetLastError(tooShort ? ERROR_INSUFFICIENT_BUFFER : ERROR_SUCCESS);
    return tooShort ? n : static_cast<DWORD>(copied);
}

// SDL is not requested by the client itself but by lwjgl.dll, an open-source library that it extracts.
void hookLwjgl(HMODULE lwjgl) {
    static std::once_flag unique;
    std::call_once(unique, [&] {
        Module m;
        std::string cause;
        const std::vector<Hook> list = {
            {"kernel32.dll", "LoadLibraryW", 0, reinterpret_cast<void*>(&loadW), nullptr, true},
            {"kernel32.dll", "GetProcAddress", 0, reinterpret_cast<void*>(&lookupFunction), nullptr, true},
            {"kernel32.dll", "FreeLibrary", 0, reinterpret_cast<void*>(&freeLib), nullptr, true},
            {"kernel32.dll", "GetModuleFileNameW", 0, reinterpret_cast<void*>(&moduleNameFromLwjgl), reinterpret_cast<void**>(&lwjglModuleName), true},
        };
        if (!openModule(lwjgl, m, cause) || !hookImports(m, list, cause)) journal::line("    lwjgl.dll not linked to SDL3-UWP: " + cause);
    });
}

// ---- Files ---------------------------------------------------------------------------------------------------------------------------

std::atomic<size_t> openedCount{0};
HANDLE(WINAPI* createFileOriginal)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE) = nullptr;
HANDLE WINAPI createFile(LPCWSTR name, DWORD accessMode, DWORD shareMode, LPSECURITY_ATTRIBUTES security, DWORD disposition, DWORD options, HANDLE pattern) {
    const HANDLE h = createFileOriginal(name, accessMode, shareMode, security, disposition, options, pattern);
    if (h != INVALID_HANDLE_VALUE) { ++openedCount; return h; }
    const DWORD error = GetLastError();
    session::noteOnce(format("file refused, error %lu, access %08lx: ", error, accessMode) + (name ? session::shortPath(name) : "(nul)"));
    SetLastError(error);
    return h;
}

BOOL(WINAPI* profileFolderOriginal)(HANDLE, LPWSTR, LPDWORD) = nullptr;
BOOL WINAPI profileFolder(HANDLE token, LPWSTR s, LPDWORD n) {
    if (profileFolderOriginal(token, s, n)) return TRUE;
    const DWORD error = GetLastError();
    if (error == ERROR_INSUFFICIENT_BUFFER || !n) return FALSE;
    session::noteOnce(format("user folder: missing, error %lu; LocalState used instead", error));
    const std::wstring d = localFolder();
    const auto needed = static_cast<DWORD>(d.size() + 1);
    const bool enough = s && *n >= needed;
    if (enough) std::memcpy(s, d.c_str(), needed * sizeof(wchar_t));
    *n = needed;
    SetLastError(enough ? ERROR_SUCCESS : ERROR_INSUFFICIENT_BUFFER);
    return enough;
}

// ---- Exceptions ----------------------------------------------------------------------------------------------------------------------

using Filter = LONG(WINAPI*)(EXCEPTION_POINTERS*);
std::atomic<Filter> clientFilter{nullptr};
Filter WINAPI setFilter(Filter f) { return clientFilter.exchange(f); }

LONG WINAPI finalFilter(EXCEPTION_POINTERS* e) {
    if (const Filter f = clientFilter.load())
        if (f(e) == EXCEPTION_CONTINUE_EXECUTION) return EXCEPTION_CONTINUE_EXECUTION;
    static Crash a;  // too large for an almost full stack
    static std::atomic<bool> taken{false};
    if (taken.exchange(true)) session::freeze();
    recordCrash(e, a);
    journal::step("unhandled exception");
    logCrash(a, &session::client());
    session::endSession(session::Ending::Exception, describeCrash(a, &session::client()));
    session::freeze();
}

}  // namespace

namespace hooks {

bool install(std::string& cause) {
    wchar_t filePath[1024] = {};
    if (!GetModuleFileNameW(moduleClient(), filePath, 1023)) { cause = "unknown client path"; return false; }
    // Some characters cannot be converted to ANSI; LocalState normally contains none of them.
    char ansi[2048] = {};
    WideCharToMultiByte(CP_ACP, 0, filePath, -1, ansi, 2047, nullptr, nullptr);
    programAnsi = ansi;
    arguments[0] = programAnsi.data();

#define A(f) reinterpret_cast<void*>(&f)
#define O(f) reinterpret_cast<void**>(&f)
    std::vector<Hook> list = {
        {nullptr, "__p___argc", 0, A(argcClient), nullptr, true},
        {nullptr, "__p___argv", 0, A(argvClient), nullptr, true},
        {nullptr, "exit", 0, A(exitClient), nullptr, true},
        {nullptr, "_exit", 0, A(exitNow), nullptr, true},
        {nullptr, "abort", 0, A(abortClient), nullptr, true},
        {nullptr, "terminate", 0, A(terminateClient), nullptr, true},
        {nullptr, "TerminateProcess", 0, A(endProcess), nullptr, true},
        {nullptr, "CreateProcessW", 0, A(createProcess), nullptr, true},
        {nullptr, "LoadLibraryW", 0, A(loadW), nullptr, true},
        {nullptr, "LoadLibraryA", 0, A(loadA), nullptr, true},
        {nullptr, "GetProcAddress", 0, A(lookupFunction), nullptr, true},
        {nullptr, "FreeLibrary", 0, A(freeLib), nullptr, true},
        {nullptr, "GetModuleFileNameW", 0, A(clientModuleNameW), O(moduleNameW), true},
        {nullptr, "GetModuleFileNameA", 0, A(clientModuleNameA), O(moduleNameA), true},
        {nullptr, "GetModuleHandleW", 0, A(clientModuleHandleW), O(moduleHandleW), true},
        {nullptr, "GetModuleHandleA", 0, A(clientModuleHandleA), O(moduleHandleA), true},
        {nullptr, "CreateFileW", 0, A(createFile), O(createFileOriginal), true},
        {nullptr, "GetUserProfileDirectoryW", 0, A(profileFolder), O(profileFolderOriginal), false},
        {nullptr, "SetUnhandledExceptionFilter", 0, A(setFilter), nullptr, true},
    };
#undef A
#undef O
    for (const auto& d : network::hooks()) list.push_back(d);
    return hookImports(session::client(), list, cause);
}

void execute(int(__cdecl* entry)()) {
    __try {
        entry();
    } __except (finalFilter(GetExceptionInformation())) {
    }
}

void installFilter() {
    if (!hidden().kernelbase) return;
    const auto setValue = reinterpret_cast<Filter(WINAPI*)(Filter)>(GetProcAddress(hidden().kernelbase, "SetUnhandledExceptionFilter"));
    if (setValue) setValue(&finalFilter);
    else journal::line("    exception filter unavailable: a crash will not be detailed");
}

size_t openedFiles() { return openedCount.load(); }

}  // namespace hooks
