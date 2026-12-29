// Common header: Windows, C++/WinRT and functions missing from the UWP headers.
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <unknwn.h>

#include <cstdint>
#include <string>
#include <vector>

#include <winrt/base.h>

// Win32 functions hidden by the UWP headers, looked up at run time.
struct HiddenFunctions {
    HMODULE(WINAPI* loadLibraryEx)(LPCWSTR, HANDLE, DWORD) = nullptr;
    HMODULE(WINAPI* getModuleHandle)(LPCWSTR) = nullptr;
    BOOL(WINAPI* virtualProtect)(LPVOID, SIZE_T, DWORD, PDWORD) = nullptr;
    void*(WINAPI* lookupFunction)(DWORD64, DWORD64*, void*) = nullptr;                                   // RtlLookupFunctionEntry
    void*(WINAPI* unwind)(DWORD, DWORD64, DWORD64, void*, CONTEXT*, void**, DWORD64*, void*) = nullptr;  // RtlVirtualUnwind
    HMODULE kernelbase = nullptr;
    HMODULE ntdll = nullptr;
};
const HiddenFunctions& hidden();

std::wstring localFolder();
std::wstring toWide(const std::string& utf8);
std::string toUtf8(const std::wstring& text);
std::string format(const char* pattern, ...);

bool fileExists(const std::wstring& filePath);
bool readFile(const std::wstring& filePath, std::vector<uint8_t>& content, DWORD& error);
bool writeFile(const std::wstring& filePath, const void* bytes, size_t byteSize, bool append, DWORD& error);

// State recorded when an exception happens.
struct Crash {
    DWORD code = 0;
    void* address = nullptr;
    DWORD infoCount = 0;
    ULONG_PTR accessInfo[2] = {};   // refused memory access: type (0 read, 1 write, 8 execute), then the target address
    CONTEXT contextRecord{};
    void* stack[32] = {};       // from the faulty instruction up to its callers
    int depth = 0;
};

// For an exception filter: records the exception and the call chain.
void recordCrash(EXCEPTION_POINTERS* exception, Crash& crash);
// Records the call chain leading to the caller of this function, without an exception.
void recordCallers(Crash& crash);

// Runs `f` and catches any unhandled hardware or C++ exception.
bool callGuarded(void (*f)(void*), void* contextRecord, Crash& crash);
