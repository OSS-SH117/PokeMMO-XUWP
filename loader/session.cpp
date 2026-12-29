#include "session.h"

#include <atomic>
#include <mutex>
#include <set>

#include "../src/journal.h"
#include "storage.h"

namespace session {
namespace {

std::mutex lockMutex;
HANDLE event = nullptr;
Ending receivedEnd = Ending::Running;
std::string receivedCause;
std::set<std::string> notedLines;
constexpr size_t NOTED_MAX = 600;
std::atomic<bool> restartRequested{false};
std::atomic<bool> localClientOnly{false};

// Looked up once: the folder must not change during a run.
const std::wstring& usbClient() {
    static const std::wstring folder = [] {
        std::vector<std::string> notes;
        const std::wstring f = storage::firstUsable(storage::usbFolders(), notes);
        for (const auto& n : notes) journal::line("    USB drive, " + n);
        return f;
    }();
    return folder;
}

}  // namespace

void prepare() { event = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS); }

void endSession(Ending f, const std::string& c) {
    {
        const std::lock_guard guard(lockMutex);
        if (receivedEnd != Ending::Running) return;
        receivedEnd = f;
        receivedCause = c;
    }
    SetEvent(event);
}

bool waitForEnd(DWORD ms) { return WaitForSingleObjectEx(event, ms, FALSE) == WAIT_OBJECT_0; }

Ending ending() {
    const std::lock_guard guard(lockMutex);
    return receivedEnd;
}

std::string cause() {
    const std::lock_guard guard(lockMutex);
    return receivedCause;
}

void requestRestart() { restartRequested = true; }
bool restartWasRequested() { return restartRequested; }

void freeze() {
    for (;;) Sleep(INFINITE);
}

Module& client() {
    static Module m;
    return m;
}

bool clientIsOnUsb() { return !localClientOnly && !usbClient().empty(); }
void useLocalClient() { localClientOnly = true; }
std::wstring clientFolder() { return clientIsOnUsb() ? usbClient() : localFolder() + L"\\client"; }

std::string shortPath(const std::wstring& filePath) {
    const std::wstring base = localFolder();
    if (filePath.size() > base.size() && _wcsnicmp(filePath.c_str(), base.c_str(), base.size()) == 0) return toUtf8(filePath.substr(base.size() + 1));
    return toUtf8(filePath);
}

void noteOnce(const std::string& text) {
    const DWORD error = GetLastError();
    bool newProtection = false, full = false;
    {
        const std::lock_guard guard(lockMutex);
        if (notedLines.size() < NOTED_MAX) {
            newProtection = notedLines.insert(text).second;
            full = newProtection && notedLines.size() == NOTED_MAX;
        }
    }
    if (newProtection) journal::line("    " + text);
    if (full) journal::line("    (limit reached: further requests are no longer recorded)");
    SetLastError(error);
}

}  // namespace session
