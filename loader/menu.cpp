#include "menu.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <functional>
#include <future>
#include <iterator>
#include <stdexcept>
#include <vector>

#include "../src/journal.h"
#include "../src/platform.h"
#include "download.h"
#include "sdl.h"
#include "storage.h"
#include "update.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>

using namespace winrt::Windows::UI::Core;
using winrt::Windows::Gaming::Input::Gamepad;
using winrt::Windows::Gaming::Input::GamepadButtons;

namespace {

using Lines = std::vector<std::string>;

// ---- Gamepad -----------------------------------------------------------------------------------------------------------------------

enum : uint32_t { UP = 1, DOWN = 2, ACCEPT = 4, BACK = 8, MENU = 16 };

uint32_t held(bool* found = nullptr) {
    uint32_t r = 0;
    for (const auto& gamepad : Gamepad::Gamepads()) {
        if (found) *found = true;
        const auto reading = gamepad.GetCurrentReading();
        const auto pressed = [&](GamepadButtons b) { return (reading.Buttons & b) != GamepadButtons::None; };
        if (pressed(GamepadButtons::DPadUp) || reading.LeftThumbstickY > 0.6) r |= UP;
        if (pressed(GamepadButtons::DPadDown) || reading.LeftThumbstickY < -0.6) r |= DOWN;
        if (pressed(GamepadButtons::A)) r |= ACCEPT;
        if (pressed(GamepadButtons::B)) r |= BACK;
        if (pressed(GamepadButtons::Menu)) r |= MENU;
    }
    return r;
}

// Buttons pressed since the last call. Those already held when the menu opens do not count.
uint32_t newlyPressed() {
    static uint32_t before = ~0u;
    const uint32_t now = held(), r = now & ~before;
    before = now;
    return r;
}

// ---- Screen ------------------------------------------------------------------------------------------------------------------------

struct Area { float x, y, width, height; };  // SDL_FRect

// SDL 3.4 functions. SDL draws with its own renderer and its built-in 8 x 8 font, without Mesa.
struct Screen {
    void(__cdecl* pumpEvents)() = nullptr;
    void(__cdecl* flushEvents)(uint32_t, uint32_t) = nullptr;
    bool(__cdecl* outputSize)(void*, int*, int*) = nullptr;
    bool(__cdecl* setScale)(void*, float, float) = nullptr;
    bool(__cdecl* setColor)(void*, uint8_t, uint8_t, uint8_t, uint8_t) = nullptr;
    bool(__cdecl* clear)(void*) = nullptr;
    bool(__cdecl* fill)(void*, const Area*) = nullptr;
    bool(__cdecl* text)(void*, float, float, const char*) = nullptr;
    bool(__cdecl* present)(void*) = nullptr;
    void* renderer = nullptr;
    float width = 0, height = 0;  // in font pixels

    template <typename F>
    static void lookup(const char* name, F& target) {
        target = reinterpret_cast<F>(GetProcAddress(sdl::moduleHandle(), name));
        if (!target) throw std::runtime_error(std::string("SDL3.dll: ") + name + " not found");
    }

    void open() {
        bool(__cdecl* init)(uint32_t) = nullptr;
        bool(__cdecl* create)(const char*, int, int, uint64_t, void**, void**) = nullptr;
        const char*(__cdecl* lastError)() = nullptr;
        lookup("SDL_Init", init);
        lookup("SDL_CreateWindowAndRenderer", create);
        lookup("SDL_GetError", lastError);
        lookup("SDL_PumpEvents", pumpEvents);
        lookup("SDL_FlushEvents", flushEvents);
        lookup("SDL_GetCurrentRenderOutputSize", outputSize);
        lookup("SDL_SetRenderScale", setScale);
        lookup("SDL_SetRenderDrawColor", setColor);
        lookup("SDL_RenderClear", clear);
        lookup("SDL_RenderFillRect", fill);
        lookup("SDL_RenderDebugText", text);
        lookup("SDL_RenderPresent", present);
        constexpr uint32_t VIDEO = 0x20;
        void* window = nullptr;
        if (!init(VIDEO) || !create("PokeMMO-XUWP", 1920, 1080, 0, &window, &renderer))
            throw std::runtime_error(std::string("the tools menu cannot be displayed: ") + lastError());
    }

    void begin() {
        pumpEvents();
        flushEvents(0, 0xFFFF);  // the gamepad is read directly
        int w = 0, h = 0;
        outputSize(renderer, &w, &h);
        const float scale = static_cast<float>((std::max)(1, h / 270));
        setScale(renderer, scale, scale);
        width = static_cast<float>(w) / scale;
        height = static_cast<float>(h) / scale;
        color(14, 20, 16);
        clear(renderer);
    }
    void end() {
        present(renderer);
        Sleep(15);
    }
    void color(uint8_t r, uint8_t g, uint8_t b) { setColor(renderer, r, g, b, 255); }
    void box(float x, float y, float w, float h) {
        const Area r{x, y, w, h};
        fill(renderer, &r);
    }
};
Screen screen;
std::string title;

constexpr float MARGIN = 28, CHARACTER = 8, LINE = 12;  // the margin keeps the text visible on TVs that crop the picture

// Cuts a text between words, or anywhere for a long path.
Lines wrap(const std::string& text, size_t columns) {
    Lines r;
    std::string rest = text;
    while (rest.size() > columns) {
        size_t cut = rest.rfind(' ', columns);
        if (cut == std::string::npos || cut == 0) cut = columns;
        r.push_back(rest.substr(0, cut));
        rest.erase(0, rest[cut] == ' ' ? cut + 1 : cut);
    }
    r.push_back(rest);
    return r;
}

// Draws the title and the text, and returns the height reached.
float drawPage(const std::string& heading, const Lines& lines) {
    screen.color(155, 240, 11);
    screen.text(screen.renderer, MARGIN, MARGIN, title.c_str());
    screen.box(MARGIN, MARGIN + LINE, screen.width - 2 * MARGIN, 1);
    float y = MARGIN + 2 * LINE;
    screen.color(255, 255, 255);
    screen.text(screen.renderer, MARGIN, y, heading.c_str());
    y += 2 * LINE;
    screen.color(190, 200, 192);
    const size_t columns = static_cast<size_t>((std::max)(20.0f, (screen.width - 2 * MARGIN) / CHARACTER));
    for (const auto& line : lines)
        for (const auto& part : wrap(line, columns)) {
            screen.text(screen.renderer, MARGIN, y, part.c_str());
            y += LINE;
        }
    return y + LINE;
}

constexpr int NONE = -1;

// Shows a page and waits for a choice. Returns its position, or NONE if the player presses B.
int choose(const std::string& heading, const Lines& lines, const Lines& choices, int selected = 0) {
    const int count = static_cast<int>(choices.size());
    for (;;) {
        const uint32_t pressed = newlyPressed();
        if (pressed & UP) selected = (selected + count - 1) % count;
        if (pressed & DOWN) selected = (selected + 1) % count;
        if (pressed & ACCEPT) return selected;
        if (pressed & BACK) return NONE;
        screen.begin();
        float y = drawPage(heading, lines);
        for (int i = 0; i < count; ++i, y += LINE + 4) {
            if (i == selected) {
                screen.color(16, 124, 16);
                screen.box(MARGIN - 4, y - 4, screen.width - 2 * MARGIN + 8, CHARACTER + 8);
            }
            screen.color(255, 255, 255);
            screen.text(screen.renderer, MARGIN, y, choices[static_cast<size_t>(i)].c_str());
        }
        screen.color(130, 140, 132);
        screen.text(screen.renderer, MARGIN, screen.height - MARGIN - CHARACTER, "D-pad: move   A: select   B: back");
        screen.end();
    }
}

// Runs `task` on another thread while the page stays on screen. Returns its error, empty if it succeeded.
// If `cancellable`, B sets progress->cancelled.
std::string work(const std::string& heading, const Lines& lines, update::Progress* progress, bool cancellable, const std::function<bool(std::string&)>& task) {
    auto result = std::async(std::launch::async, [&task]() -> std::string {
        winrt::init_apartment();
        std::string cause;
        try {
            if (task(cause)) return {};
        } catch (const winrt::hresult_error& e) {
            cause = format("error %08x", static_cast<unsigned>(static_cast<int32_t>(e.code())));
        } catch (const std::exception& e) {
            cause = e.what();
        }
        return cause.empty() ? "unknown error" : cause;
    });
    while (result.wait_for(std::chrono::milliseconds(0)) != std::future_status::ready) {
        if ((newlyPressed() & BACK) && cancellable) progress->cancelled = true;
        screen.begin();
        const float y = drawPage(heading, lines);
        const uint64_t total = progress ? progress->total.load() : 0;
        if (total) {
            const float whole = screen.width - 2 * MARGIN;
            screen.color(50, 60, 52);
            screen.box(MARGIN, y, whole, CHARACTER);
            screen.color(16, 124, 16);
            screen.box(MARGIN, y, whole * static_cast<float>(progress->done.load()) / static_cast<float>(total), CHARACTER);
            screen.color(190, 200, 192);
            const std::string amount = format("%llu / %llu MB", static_cast<unsigned long long>(progress->done.load() >> 20), static_cast<unsigned long long>(total >> 20));
            screen.text(screen.renderer, MARGIN, y + LINE + 4, amount.c_str());
        }
        if (cancellable) {
            screen.color(130, 140, 132);
            screen.text(screen.renderer, MARGIN, screen.height - MARGIN - CHARACTER, progress->cancelled ? "Cancelling..." : "B: cancel");
        }
        screen.end();
    }
    return result.get();
}

// ---- Tools --------------------------------------------------------------------------------------------------------------------------

struct Place {
    std::wstring client;
    bool usb = false;
};

std::string placeName(const Place& place) { return place.usb ? toUtf8(place.client) : "console storage (LocalState)"; }

// The places where a client can be updated. The first one is the client the game would use now.
// A USB drive without a client, or with an incomplete one, is also proposed: the client can be installed there.
std::vector<Place> findPlaces() {
    std::vector<std::string> notes;
    const Place local{localFolder() + L"\\client", false};
    const std::wstring usable = storage::firstUsable(storage::usbFolders(), notes), writable = storage::firstInstallable(storage::usbFolders());
    if (!usable.empty()) return {Place{usable, true}, local};
    if (writable.empty()) return {local};
    if (storage::holdsClient(local.client)) return {local, Place{writable, true}};
    return {Place{writable, true}, local};
}

std::string revisionText(int revision) { return revision ? std::to_string(revision) : "unknown"; }

// Shows and records the result of a tool.
std::string finish(const std::string& heading, const std::string& error, const Lines& success) {
    if (error.empty()) {
        journal::line("    " + heading + ": done");
        choose(heading, success, {"Continue"});
        return heading + ": done";
    }
    journal::line("    " + heading + ": failed, " + error);
    choose(heading + " - FAILED", {error}, {"Continue"});
    return heading + ": failed, " + error;
}

std::string updateClient(const Place& place) {
    const bool complete = storage::holdsClient(place.client);
    const std::string heading = complete ? "Update the client" : "Install the client";
    download::Remote remote;
    std::string error = work(heading, {"Asking pokemmo.com for the latest version..."}, nullptr, false, [&](std::string&) { remote = download::latest(); return true; });
    if (!error.empty()) return finish(heading, error, {});

    const int installed = complete ? update::installedRevision(place.client) : 0;
    Lines lines = {"Client: " + placeName(place), "Installed revision: " + (complete ? revisionText(installed) : std::string("none")),
                   "Latest revision: " + revisionText(remote.revision), format("Download: %llu MB, from PokeMMO's official server", static_cast<unsigned long long>(remote.byteSize >> 20))};
    if (installed && remote.revision && installed >= remote.revision) lines.push_back("The client is already up to date.");
    lines.push_back("");
    lines.push_back("Mods and themes you added are kept.");

    update::Options options;
    for (int selected = 0;;) {
        selected = choose(heading, lines, {"Download and install", std::string("Keep settings: ") + (options.keepSettings ? "YES" : "NO"),
                                           std::string("Keep ROMs: ") + (options.keepRoms ? "YES" : "NO"), "Back"}, selected);
        if (selected == 1) options.keepSettings = !options.keepSettings;
        else if (selected == 2) options.keepRoms = !options.keepRoms;
        else if (selected != 0) return {};
        else if (options.keepSettings && options.keepRoms) break;
        else {
            Lines warning;
            if (!options.keepSettings) warning.push_back("Settings will be reset.");
            if (!options.keepRoms) warning.push_back("ROMs will be removed from the game: you will have to add them again.");
            warning.push_back("Nothing is deleted: they are moved to " + toUtf8(place.client.substr(place.client.rfind(L'\\') + 1)) + "-backup.");
            if (choose("Are you sure?", warning, {"Cancel", "Yes, continue"}) == 1) break;
        }
    }

    journal::step(format("downloading the client, revision %d", remote.revision));
    update::Archive archive;
    update::Progress downloaded;
    error = work(heading, {"Step 1 of 2: downloading. The installed client is not changed yet."}, &downloaded, true,
                 [&](std::string& cause) { return update::openArchive(download::fetch(remote, downloaded), archive, cause); });
    if (downloaded.cancelled) return {};
    if (!error.empty()) return finish(heading, error, {});

    journal::step(format("installing the client, revision %d to %d, settings %s, ROMs %s", installed, archive.revision,
                         options.keepSettings ? "kept" : "reset", options.keepRoms ? "kept" : "set aside"));
    update::Progress written;
    error = work(heading, {"Step 2 of 2: installing.", place.usb ? "Do not unplug the USB drive or close the app." : "Do not close the app."}, &written, false,
                 [&](std::string& cause) { return update::install(archive, place.client, options, written, cause); });
    Lines success = {"The client is now at revision " + revisionText(archive.revision) + ".", ""};
    if (complete) {
        success.push_back("This loader may not support it yet. Before signing in, check that the game reaches its login page.");
        success.push_back("If it does not, open this menu again and restore the previous client.");
    } else {
        success.push_back("Put your ROMs in the \"roms\" folder of the client, then launch the app again. Black or White is required.");
    }
    return finish(heading, error, success);
}

std::string restoreClient(const Place& place) {
    const std::string heading = "Restore the previous client";
    if (!update::previousExists(place.client)) {
        choose(heading, {"There is no previous client. One is kept each time this menu updates the client."}, {"Back"});
        return {};
    }
    const int current = update::installedRevision(place.client), previous = update::previousRevision(place.client);
    if (choose(heading, {"Client: " + placeName(place), "Installed revision: " + revisionText(current), "Previous revision: " + revisionText(previous), "",
                         "Settings and ROMs are not changed. PokeMMO's servers may refuse an old version."}, {"Cancel", "Restore"}) != 1)
        return {};
    journal::step(format("restoring the previous client, revision %d to %d", current, previous));
    const std::string error = work(heading, {"Restoring..."}, nullptr, false, [&](std::string& cause) { return update::restorePrevious(place.client, cause); });
    return finish(heading, error, {"The client is back to revision " + revisionText(previous) + "."});
}

struct Tool {
    const char* name;
    std::string (*run)(const Place&);  // returns what was done, empty if nothing
};

}  // namespace

namespace menu {

constexpr uint64_t LISTENING = 1500, LISTENING_MAX = 4000;  // milliseconds

bool requested() {
    const CoreWindow window = CoreWindow::GetForCurrentThread();
    // A short press can fall between two readings of the gamepad: the window receives it as a key.
    bool key = false;
    const auto registration = window.KeyDown(winrt::auto_revoke, [&key](const auto&, const KeyEventArgs& e) {
        if (e.VirtualKey() == winrt::Windows::System::VirtualKey::GamepadMenu) key = true;
    });
    const uint64_t start = GetTickCount64();
    uint64_t activeAt = 0, foundAt = 0;
    for (;;) {
        window.Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
        const uint64_t elapsed = GetTickCount64() - start;
        bool found = false;
        const bool pressed = (held(&found) & MENU) != 0 || key;
        // Until the console gives the foreground to the app, the gamepad looks idle, even if a button is held.
        if (!activeAt && window.ActivationMode() == CoreWindowActivationMode::ActivatedInForeground) activeAt = elapsed + 1;
        if (found && !foundAt) foundAt = elapsed + 1;
        const bool over = activeAt && foundAt ? elapsed >= (std::max)(activeAt, foundAt) + LISTENING : elapsed >= LISTENING_MAX;
        if (pressed || over) {
            journal::line(format("    Menu button: %s after %llu ms (app in the foreground at %llu, gamepad found at %llu, 0 if never)", pressed ? "pressed" : "not pressed",
                                 static_cast<unsigned long long>(elapsed), static_cast<unsigned long long>(activeAt), static_cast<unsigned long long>(foundAt)));
            return pressed;
        }
        Sleep(15);
    }
}

std::string run(const std::string& version) {
    static const Tool TOOLS[] = {
        {"Install or update the client", updateClient},
        {"Restore the previous client", restoreClient},
    };
    title = "PokeMMO-XUWP " + version + " - TOOLS";
    // Otherwise, B would leave the app.
    SystemNavigationManager::GetForCurrentView().BackRequested([](const auto&, const BackRequestedEventArgs& e) { e.Handled(true); });
    screen.open();

    const int toolCount = static_cast<int>(std::size(TOOLS));
    const std::vector<Place> places = findPlaces();
    for (const auto& place : places) journal::line("    tools menu, possible place: " + placeName(place));
    size_t chosen = 0;
    std::string summary;
    for (int selected = 0;;) {
        const Place& place = places[chosen];
        const bool complete = storage::holdsClient(place.client);
        Lines choices;
        for (const auto& tool : TOOLS) choices.push_back(tool.name);
        if (places.size() > 1) choices.push_back("Work on: " + placeName(place));
        choices.push_back("Close the app");
        const int last = static_cast<int>(choices.size()) - 1;
        Lines lines = {"Client: " + placeName(place),
                       "Revision: " + (complete ? revisionText(update::installedRevision(place.client)) : std::string("client missing or incomplete"))};
        if (!complete) lines.push_back("Choose \"Install or update the client\" to download it from PokeMMO's website.");
        if (places.size() == 1) lines.push_back("No USB drive that accepts new files was found. To use one, plug it in and launch the app again.");
        if (chosen != 0 && storage::holdsClient(places[0].client)) lines.push_back("Note: the game now uses the client in " + placeName(places[0]) + ".");
        lines.push_back("");
        lines.push_back("To play, close the app and launch it again without holding Menu.");
        selected = choose("Tools", lines, choices, selected);
        if (selected == last) break;
        if (selected == NONE) { selected = last; continue; }  // B alone does not close the app
        if (selected == toolCount) { chosen = (chosen + 1) % places.size(); continue; }
        const std::string done = TOOLS[selected].run(place);
        if (!done.empty()) summary += (summary.empty() ? "" : "; ") + done;
    }
    return summary.empty() ? "tools menu opened, nothing changed" : summary;
}

}  // namespace menu
