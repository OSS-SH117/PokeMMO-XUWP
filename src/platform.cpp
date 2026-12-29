#include "platform.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <type_traits>

#include <winrt/Windows.Storage.h>

const HiddenFunctions& hidden() {
    static const HiddenFunctions f = [] {
        HiddenFunctions x;
        // GetProcAddress is allowed in UWP: the region that contains it gives the address of its module.
        MEMORY_BASIC_INFORMATION m{};
        if (!VirtualQuery(reinterpret_cast<const void*>(&GetProcAddress), &m, sizeof(m))) return x;
        x.kernelbase = static_cast<HMODULE>(m.AllocationBase);
        const auto lookup = [](HMODULE module, const char* name, auto& target) {
            if (module) target = reinterpret_cast<std::remove_reference_t<decltype(target)>>(GetProcAddress(module, name));
        };
        lookup(x.kernelbase, "LoadLibraryExW", x.loadLibraryEx);
        lookup(x.kernelbase, "GetModuleHandleW", x.getModuleHandle);
        lookup(x.kernelbase, "VirtualProtect", x.virtualProtect);
        if (x.getModuleHandle) x.ntdll = x.getModuleHandle(L"ntdll.dll");
        lookup(x.ntdll, "RtlLookupFunctionEntry", x.lookupFunction);
        lookup(x.ntdll, "RtlVirtualUnwind", x.unwind);
        return x;
    }();
    return f;
}

std::wstring localFolder() {
    static const std::wstring d{winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path()};
    return d;
}

std::wstring toWide(const std::string& s) { return std::wstring{winrt::to_hstring(s)}; }
std::string toUtf8(const std::wstring& s) { return winrt::to_string(s); }

std::string format(const char* pattern, ...) {
    va_list a, b;
    va_start(a, pattern);
    va_copy(b, a);
    const int n = std::vsnprintf(nullptr, 0, pattern, a);
    va_end(a);
    std::string s(n > 0 ? static_cast<size_t>(n) : 0, '\0');
    if (n > 0) std::vsnprintf(s.data(), s.size() + 1, pattern, b);
    va_end(b);
    return s;
}

bool fileExists(const std::wstring& filePath) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    return GetFileAttributesExW(filePath.c_str(), GetFileExInfoStandard, &a) && !(a.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
}

bool readFile(const std::wstring& filePath, std::vector<uint8_t>& content, DWORD& error) {
    content.clear();
    winrt::file_handle f{CreateFile2(filePath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, nullptr)};
    LARGE_INTEGER t{};
    if (!f || !GetFileSizeEx(f.get(), &t)) { error = GetLastError(); return false; }
    content.resize(static_cast<size_t>(t.QuadPart));
    size_t done = 0;
    while (done < content.size()) {
        DWORD consumed = 0;
        const DWORD asked = static_cast<DWORD>((std::min)(content.size() - done, static_cast<size_t>(16u << 20)));
        if (!ReadFile(f.get(), content.data() + done, asked, &consumed, nullptr)) { error = GetLastError(); return false; }
        if (consumed == 0) { error = ERROR_HANDLE_EOF; return false; }
        done += consumed;
    }
    return true;
}

bool writeFile(const std::wstring& filePath, const void* bytes, size_t byteSize, bool append, DWORD& error) {
    winrt::file_handle f{CreateFile2(filePath.c_str(), append ? (FILE_APPEND_DATA | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE) : GENERIC_WRITE, FILE_SHARE_READ,
                                     append ? OPEN_ALWAYS : CREATE_ALWAYS, nullptr)};
    if (!f) { error = GetLastError(); return false; }
    const auto* p = static_cast<const uint8_t*>(bytes);
    while (byteSize) {
        DWORD written = 0;
        const DWORD asked = static_cast<DWORD>((std::min)(byteSize, static_cast<size_t>(16u << 20)));
        if (!WriteFile(f.get(), p, asked, &written, nullptr) || written == 0) { error = GetLastError(); return false; }
        p += written;
        byteSize -= written;
    }
    // Essential: the last line must survive a sudden stop.
    FlushFileBuffers(f.get());
    return true;
}

// Walks up the calls. A damaged stack can cause a new exception: what was read so far is then kept.
static void recordStack(Crash& a, const HiddenFunctions& f) {
    CONTEXT c = a.contextRecord;
    __try {
        while (a.depth < static_cast<int>(sizeof(a.stack) / sizeof(a.stack[0])) && c.Rip) {
            a.stack[a.depth++] = reinterpret_cast<void*>(c.Rip);
            if (!f.lookupFunction || !f.unwind) return;
            DWORD64 base = 0;
            void* function = f.lookupFunction(c.Rip, &base, nullptr);
            if (function) {
                void* bytes = nullptr;
                DWORD64 establisherFrame = 0;
                f.unwind(0, base, c.Rip, function, &c, &bytes, &establisherFrame, nullptr);
            } else {
                // Function without a frame, or jump to an invalid address: the return address is at the top of the stack.
                c.Rip = *reinterpret_cast<const DWORD64*>(c.Rsp);
                c.Rsp += 8;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void fillCrash(EXCEPTION_POINTERS* e, Crash& a, const HiddenFunctions& f) {
    a.code = e->ExceptionRecord->ExceptionCode;
    a.address = e->ExceptionRecord->ExceptionAddress;
    a.depth = 0;
    a.infoCount = 0;
    if (a.code == static_cast<DWORD>(EXCEPTION_ACCESS_VIOLATION) && e->ExceptionRecord->NumberParameters >= 2) {
        a.infoCount = 2;
        a.accessInfo[0] = e->ExceptionRecord->ExceptionInformation[0];
        a.accessInfo[1] = e->ExceptionRecord->ExceptionInformation[1];
    }
    a.contextRecord = *e->ContextRecord;
    recordStack(a, f);
}

static int filterEvent(EXCEPTION_POINTERS* e, Crash& a, const HiddenFunctions& f) {
    fillCrash(e, a, f);
    return EXCEPTION_EXECUTE_HANDLER;
}

void recordCrash(EXCEPTION_POINTERS* e, Crash& a) { fillCrash(e, a, hidden()); }

void recordCallers(Crash& a) {
    a = Crash{};
    if (!hidden().ntdll) return;
    const auto captureContext = reinterpret_cast<void(WINAPI*)(CONTEXT*)>(GetProcAddress(hidden().ntdll, "RtlCaptureContext"));
    if (!captureContext) return;
    captureContext(&a.contextRecord);
    recordStack(a, hidden());
}

bool callGuarded(void (*f)(void*), void* contextRecord, Crash& crash) {
    const HiddenFunctions& functions = hidden();
    __try {
        f(contextRecord);
        return true;
    } __except (filterEvent(GetExceptionInformation(), crash, functions)) {
        return false;
    }
}
