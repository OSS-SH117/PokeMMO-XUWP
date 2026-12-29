#include "journal.h"

#include <mutex>

#include "platform.h"

namespace journal {
namespace {

std::recursive_mutex lockMutex;

std::wstring filePath(const wchar_t* name) { return localFolder() + L"\\" + name; }

void put(const wchar_t* name, const std::string& text, bool append) {
    DWORD error = 0;
    if (!writeFile(filePath(name), text.data(), text.size(), append, error))
        OutputDebugStringA(format("cannot write the journal: %lu\n", error).c_str());
}

std::string sanitize(std::string s) {
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

}  // namespace

void line(const std::string& text) {
    const std::lock_guard guard(lockMutex);
    SYSTEMTIME t{};
    GetLocalTime(&t);
    const std::string l = format("%04u-%02u-%02u %02u:%02u:%02u.%03u  ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
                                 t.wMilliseconds) + text + "\r\n";
    OutputDebugStringA(l.c_str());
    put(L"journal.txt", l, true);
}

void step(const std::string& text) {
    const std::lock_guard guard(lockMutex);
    put(L"step.txt", sanitize(text), false);
    line("  " + text);
}

}  // namespace journal
