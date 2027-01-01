// PokeMMO loader, step 7: signing in to an account, with the official client driven by a gamepad, mouse and keyboard included.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <future>
#include <mutex>
#include <thread>

#include "../src/image_loader.h"
#include "../src/journal.h"
#include "../src/platform.h"
#include "hooks.h"
#include "menu.h"
#include "setup.h"
#include "relay.h"
#include "sdl.h"
#include "session.h"
#include "storage.h"

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.System.Profile.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::UI::Core;
using session::Ending;

namespace {

constexpr uint64_t WINDOW_TIMEOUT = 180000, STABLE_DURATION = 300000, MAX_SILENCE = 60000, REPORT_PERIOD = 30000;  // milliseconds

template <typename F>
F fromKernelbase(const char* name) {
    return hidden().kernelbase ? reinterpret_cast<F>(GetProcAddress(hidden().kernelbase, name)) : nullptr;
}

std::string readText(const std::wstring& filePath) {
    std::vector<uint8_t> c;
    DWORD error = 0;
    if (!readFile(filePath, c, error)) return {};
    return {c.begin(), c.end()};
}

void writeText(const wchar_t* name, const std::string& text, bool append) {
    DWORD error = 0;
    if (!writeFile(localFolder() + L"\\" + name, text.data(), text.size(), append, error))
        journal::line(format("    write failed, error %lu", error));
}

std::string printable(const std::string& s) {
    std::string r;
    for (const char c : s)
        if (c != '\r') r.push_back(static_cast<unsigned char>(c) >= 32 || c == '\t' ? c : '?');
    return r;
}

// ---- Client messages ----------------------------------------------------------------------------------------------------------------

// Its standard output does not exist in UWP: it gets a file instead, copied to the journal as it grows.
class ClientOutput {
public:
    void openFile() {
        const auto setValue = fromKernelbase<BOOL(WINAPI*)(DWORD, HANDLE)>("SetStdHandle");
        const HANDLE f = CreateFile2(filePath().c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
        if (!setValue || f == INVALID_HANDLE_VALUE) { journal::line("    client messages not captured"); return; }
        setValue(static_cast<DWORD>(-11), f);
        setValue(static_cast<DWORD>(-12), f);
    }
    // `includePartial`: also writes a last unfinished line.
    void copyNew(bool includePartial) {
        const std::string content = readText(filePath());
        while (position_ < content.size() && lines_ < LINES_MAX) {
            const size_t ending = content.find('\n', position_);
            if (ending == std::string::npos && !includePartial) return;
            journal::line("      | " + printable(content.substr(position_, ending == std::string::npos ? ending : ending - position_)));
            position_ = ending == std::string::npos ? content.size() : ending + 1;
            if (++lines_ == LINES_MAX) journal::line("      | (continued in client_output.txt)");
        }
    }

private:
    static std::wstring filePath() { return localFolder() + L"\\client_output.txt"; }
    static constexpr int LINES_MAX = 400;
    size_t position_ = 0;
    int lines_ = 0;
};

// The game's own log: last lines only, and only if it was written during this run.
std::wstring gameLogPath() { return session::clientFolder() + L"\\log\\console.log"; }
uint64_t fileDate(const std::wstring& filePath) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(filePath.c_str(), GetFileExInfoStandard, &a)) return 0;
    return static_cast<uint64_t>(a.ftLastWriteTime.dwHighDateTime) << 32 | a.ftLastWriteTime.dwLowDateTime;
}
void copyGameLog() {
    const std::string c = readText(gameLogPath());
    if (c.empty()) return;
    size_t start = c.size();
    for (int i = 0; i < 60 && start > 0; ++i) {
        const size_t p = start > 1 ? c.rfind('\n', start - 2) : std::string::npos;
        start = p == std::string::npos ? 0 : p + 1;
    }
    journal::line("    end of client\\log\\console.log:");
    while (start < c.size()) {
        size_t ending = c.find('\n', start);
        if (ending == std::string::npos) ending = c.size();
        journal::line("      > " + printable(c.substr(start, ending - start)));
        start = ending + 1;
    }
}

// ---- Run tracking ------------------------------------------------------------------------------------------------------------------------

struct Conclusion {
    std::string result, cause;
};

int currentRun = 0;

// state.txt: run number, then what we need to know if it stops without warning.
enum : int { ACTIVE = 1, PAUSED = 2, STABLE = 4 };
std::mutex stateMutex;
int runState = 0;
std::atomic<bool> visible{true};  // false when the console shows something else: SDL then makes the game wait
void changeState(int append, int removeBits) {
    const std::lock_guard guard(stateMutex);
    runState = (runState | append) & ~removeBits;
    writeText(L"state.txt", format("c1 %d %d", currentRun, runState), false);
}

void writeReport(const Conclusion& c) {
    std::string s = "LOADER REPORT, STEP 7: SIGN-IN\r\n\r\n" + format("Run %d: ", currentRun) + c.result + "\r\n" + c.cause +
                    "\r\n\r\nFinished runs:\r\n";
    const std::string allLines = readText(localFolder() + L"\\runs.tsv");
    if (allLines.empty()) s += "none\r\n";
    for (const char x : allLines) s += x == '\n' ? "\r\n" : x == '\t' ? "  " : std::string(1, x);
    s += "\r\nReminders:\r\n"
         "- Report updated every 30 seconds. The game goes on after SUCCESS.\r\n"
         "- SUCCESS: window open and active for 5 minutes. Picture and controls are judged by playing.\r\n"
         "- L3: cursor (left stick, RT or A left click, LT right click, right stick wheel). R3: keyboard.\r\n"
         "- Network limited to PokeMMO's servers: files, login, game and chat.\r\n- At the first warning from the game: sign out and stop testing.\r\n";
    writeText(L"report.txt", s, false);
}

void record(int run, Conclusion c) {
    for (char& x : c.cause)
        if (x == '\t' || x == '\r' || x == '\n') x = ' ';
    journal::line("RESULT: " + c.result + " - " + c.cause);
    writeText(L"runs.tsv", format("%d\t", run) + c.result + "\t" + c.cause + "\n", true);
    writeReport(c);
}

// ---- Execution ------------------------------------------------------------------------------------------------------------------------

// Returns false if the client could not be started; `cause` then says why.
bool prepareClient(std::string& cause) {
    using winrt::Windows::System::MemoryManager;
    const double limit = static_cast<double>(MemoryManager::AppMemoryUsageLimit()) / (1024.0 * 1024.0 * 1024.0);
    journal::line(format("    memory limit: %.2f GB", limit));
    if (limit < 4.5) { cause = "less than 4.5 GB: set the app type to Game in Dev Home"; return false; }
    if (!setup::verifyClient(cause)) return false;

    journal::step("loading PokeMMO.exe");
    bool loaded = loadWithSystem(session::clientFolder() + L"\\PokeMMO.exe", session::client(), cause);
    if (!loaded && session::clientIsOnUsb()) {
        const std::string usbCause = "PokeMMO.exe cannot be loaded from the USB drive (" + cause + ")";
        journal::line("    " + usbCause + ": trying LocalState");
        session::useLocalClient();
        if (!setup::verifyClient(cause)) { cause = usbCause + "; in LocalState, " + cause; return false; }
        loaded = loadWithSystem(session::clientFolder() + L"\\PokeMMO.exe", session::client(), cause);
    }
    if (!loaded) return false;
    for (const auto& name : session::client().absentImports) journal::line("    missing import: " + name);
    if (!session::client().pe.entryPoint()) { cause = "entry point not found"; return false; }
    // Without these hooks, the client could reach beyond the console's network rules: run nothing in that case.
    if (!hooks::install(cause)) return false;
    hooks::installFilter();
    if (!relay::install(cause)) return false;  // without it, signing in would crash in mmo64.dll

    const auto setFolder = fromKernelbase<BOOL(WINAPI*)(LPCWSTR)>("SetCurrentDirectoryW");
    if (!setFolder || !setFolder(session::clientFolder().c_str())) {
        cause = format("working folder refused, error %lu", setFolder ? GetLastError() : 0ul);
        return false;
    }
    return true;
}

double memoryGb() {
    return static_cast<double>(winrt::Windows::System::MemoryManager::AppMemoryUsage()) / (1024.0 * 1024.0 * 1024.0);
}

// Runs on its own thread: the window's thread now belongs to the game.
Conclusion monitor(ClientOutput& output, uint64_t logDateBefore) {
    const uint64_t start = GetTickCount64();
    uint64_t previous = start, resumedAt = 0, activeTime = 0;  // `activeTime`: time since the window opened, without console pauses
    uint64_t nextCheckpoint = 0, framesAtCheckpoint = 0, activeAtCheckpoint = 0;
    bool stable = false;
    while (!session::waitForEnd(250)) {
        output.copyNew(false);
        relay::note(false);
        const uint64_t now = GetTickCount64(), elapsed = now - previous;
        previous = now;
        const bool suspended = elapsed > 5000, pause = suspended || !visible;  // this time does not count
        if (pause) resumedAt = now;
        if (suspended) {
            journal::line(format("    resumed after a %llu s pause", static_cast<unsigned long long>(elapsed / 1000)));
        }
        const sdl::Snapshot e = sdl::state();
        if (!e.opening) {
            if (now - start > WINDOW_TIMEOUT) session::endSession(Ending::NoWindow, "no window opened in 3 minutes");
            continue;
        }
        if (!pause) activeTime += elapsed;
        const bool wasStable = stable;
        stable = stable || (activeTime >= STABLE_DURATION && e.images > 0);
        if (stable && !wasStable) {
            changeState(STABLE, 0);
            journal::line("    SUCCESS: window stable for 5 minutes, frames presented. The game goes on.");
        }
        if (activeTime >= nextCheckpoint || stable != wasStable) {
            const double seconds = static_cast<double>(activeTime - activeAtCheckpoint) / 1000.0;
            const std::string checkpoint = format("%llu s of play, %llu frames, %.1f fps, memory %.2f GB", static_cast<unsigned long long>(activeTime / 1000),
                                             static_cast<unsigned long long>(e.images), seconds > 0 ? static_cast<double>(e.images - framesAtCheckpoint) / seconds : 0.0, memoryGb());
            if (activeAtCheckpoint) journal::line("    " + checkpoint);
            writeReport({stable ? "SUCCESS, the game goes on" : "RUNNING", checkpoint});
            framesAtCheckpoint = e.images;
            activeAtCheckpoint = activeTime;
            nextCheckpoint = activeTime + REPORT_PERIOD;
        }
        // The counter can move between reading the time and reading the state.
        const uint64_t lastSign = std::max(e.lastRead, resumedAt);
        if (now > lastSign && now - lastSign > MAX_SILENCE)
            session::endSession(Ending::Frozen, "the game has not read its window events for 60 s");
    }
    Conclusion c;
    c.cause = session::cause();
    switch (session::ending()) {
        case Ending::ClientExit: c.result = "EXITED"; break;
        case Ending::Exception: c.result = "EXCEPTION"; break;
        case Ending::NoWindow: c.result = "NO WINDOW"; break;
        default: c.result = "FROZEN"; break;
    }
    // Leaving the game after a stable period is a normal ending.
    if (stable && session::ending() == Ending::ClientExit) {
        c.result = "SUCCESS";
        c.cause = "window stable for 5 minutes, then " + c.cause;
    }
    if (session::restartWasRequested() && session::ending() == Ending::ClientExit) {
        c.result = "RESTART";
        c.cause = "the game wanted to restart, for example after a settings change: launch the app again";
    }
    const sdl::Snapshot e = sdl::state();
    output.copyNew(true);
    relay::note(true);
    if (fileDate(gameLogPath()) != logDateBefore) copyGameLog();
    journal::line(format("    duration: %.1f s, frames: %llu, files opened: %zu, memory %.2f GB", static_cast<double>(GetTickCount64() - start) / 1000.0,
                          static_cast<unsigned long long>(e.images), hooks::openedFiles(), memoryGb()));
    for (const auto& name : calledMissingImports()) journal::line("    missing import used: " + name);
    return c;
}

template <typename F>
Conclusion noThrow(F f) {
    try {
        return f();
    } catch (const winrt::hresult_error& e) {
        return {"LOADER ERROR", format("WinRT error %08x", static_cast<unsigned>(static_cast<int32_t>(e.code())))};
    } catch (const std::exception& e) {
        return {"LOADER ERROR", e.what()};
    }
}

std::string loaderVersion() {
    const auto version = winrt::Windows::ApplicationModel::Package::Current().Id().Version();
    return format("%u.%u.%u", version.Major, version.Minor, version.Build);
}

void openRun() {
    int run = 0, before = 0;
    if (sscanf_s(readText(localFolder() + L"\\state.txt").c_str(), "c1 %d %d", &run, &before) != 2 || run < 0) run = before = 0;
    if (before & ACTIVE) {
        currentRun = run;
        const std::string duration = before & STABLE ? "after 5 stable minutes" : "before 5 minutes";
        if (before & PAUSED) {
            // The console pauses the app before closing it: this is not a game crash.
            record(run, {before & STABLE ? "SUCCESS" : "CLOSED", "app closed from the console " + duration});
        } else {
            const std::string step = readText(localFolder() + L"\\step.txt");
            journal::line("The previous run stopped suddenly.");
            copyGameLog();
            record(run, {"CRASH", "sudden stop " + duration + ", after: " + step});
        }
    }
    currentRun = ++run;
    changeState(ACTIVE, 0);
    const std::string family = winrt::to_string(winrt::Windows::System::Profile::AnalyticsInfo::VersionInfo().DeviceFamily());
    journal::line(format("=== Loader %s, run %d, on %s ===", loaderVersion().c_str(), run, family.c_str()));
}

[[noreturn]] void conclude(int run, const Conclusion& c) {
    record(run, c);
    changeState(0, ACTIVE | PAUSED | STABLE);
    journal::line("=== Done. See report.txt ===");
    // Immediate exit: a normal close would run the client's exit functions while its threads are frozen.
    const auto endSession = fromKernelbase<BOOL(WINAPI*)(HANDLE, UINT)>("TerminateProcess");
    if (endSession) endSession(GetCurrentProcess(), 0);
    CoreApplication::Exit();
    session::freeze();
}

// Called by SDL on the window's thread.
int mainFunction(int, char**) {
    static ClientOutput output;
    static uint64_t logDateBefore = 0;
    const CoreWindow window = CoreWindow::GetForCurrentThread();
    // With this setting, Mesa renders at full resolution.
    winrt::Windows::UI::ViewManagement::ApplicationViewScaling::TrySetDisableLayoutScaling(true);
    window.Activate();
    window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    CoreApplication::Suspending([](const auto&, const auto&) {
        changeState(PAUSED, 0);
        journal::line("    the console pauses the app");
    });
    CoreApplication::Resuming([](const auto&, const auto&) { if (visible) changeState(0, PAUSED); });
    // The console can close a hidden app without any other warning.
    window.VisibilityChanged([](const auto&, const auto& e) {
        visible = e.Visible();
        changeState(visible ? 0 : PAUSED, visible ? PAUSED : 0);
        journal::line(visible ? "    app visible" : "    app hidden");
    });
    const bool nothingToLaunch = !storage::holdsClient(session::clientFolder()) && !setup::archiveAvailable();
    if (nothingToLaunch || menu::requested()) {
        journal::step("tools menu");
        conclude(currentRun, noThrow([] { return Conclusion{"TOOLS", menu::run(loaderVersion())}; }));
    }
    output.openFile();
    logDateBefore = fileDate(gameLogPath());

    // Installing the client takes several seconds: the window must keep responding during that time.
    auto task = std::async(std::launch::async, [] {
        winrt::init_apartment();
        return noThrow([] {
            Conclusion c;
            if (!prepareClient(c.cause)) c.result = "NOT STARTED";
            return c;
        });
    });
    while (task.wait_for(std::chrono::milliseconds(15)) != std::future_status::ready)
        window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
    const Conclusion setup = task.get();
    if (!setup.result.empty()) conclude(currentRun, setup);

    std::thread([] {
        winrt::init_apartment();
        conclude(currentRun, noThrow([] { return monitor(output, logDateBefore); }));
    }).detach();

    journal::step(format("starting the game on the window thread, %lu", GetCurrentThreadId()));
    hooks::execute(reinterpret_cast<int(__cdecl*)()>(session::client().base + session::client().pe.entryPoint()));
    session::endSession(Ending::ClientExit, "the client program ended without calling exit");
    session::freeze();
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    winrt::init_apartment();
    session::prepare();
    openRun();
    std::string cause;
    if (!sdl::loadAll(cause)) conclude(currentRun, {"NOT STARTED", cause});
    const int code = sdl::runApp(&mainFunction);
    conclude(currentRun, {"NOT STARTED", format("SDL_RunApp returned with code %d", code)});
}
