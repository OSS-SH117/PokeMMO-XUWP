#include "sdl.h"

#include <atomic>
#include <cstring>
#include <map>

#include "../src/image_loader.h"
#include "../src/journal.h"
#include "input.h"
#include "session.h"

namespace {

HMODULE moduleSdl = nullptr, moduleGl = nullptr;
std::atomic<uint64_t> opening{0}, lastRead{0}, images{0};

const char* text(const char* s) { return s ? s : "(nul)"; }

template <typename F>
F realFunction(const char* name) { return reinterpret_cast<F>(GetProcAddress(moduleSdl, name)); }

std::string sdlError() {
    const auto fetch = realFunction<const char*(__cdecl*)()>("SDL_GetError");
    return fetch ? text(fetch()) : "?";
}

// ---- Watched functions --------------------------------------------------------------------------------------------------------

bool __cdecl init(uint32_t subsystems) {
    static const auto f = realFunction<bool(__cdecl*)(uint32_t)>("SDL_Init");
    journal::step(format("SDL_Init, subsystems %08x, thread %lu", subsystems, GetCurrentThreadId()));
    const bool ok = f(subsystems);
    journal::line(ok ? "    SDL_Init: accepted" : "    SDL_Init: refused, " + sdlError());
    return ok;
}

void* noteWindow(void* window) {
    if (!window) {
        journal::line("    window refused: " + sdlError());
        return window;
    }
    int l = 0, h = 0, pixelWidth = 0, pixelHeight = 0;
    if (const auto byteSize = realFunction<bool(__cdecl*)(void*, int*, int*)>("SDL_GetWindowSize")) byteSize(window, &l, &h);
    if (const auto pixels = realFunction<bool(__cdecl*)(void*, int*, int*)>("SDL_GetWindowSizeInPixels")) pixels(window, &pixelWidth, &pixelHeight);
    journal::line(format("    window open: %d x %d, %d x %d pixels", l, h, pixelWidth, pixelHeight));
    input::window(window);
    lastRead = GetTickCount64();
    opening = GetTickCount64();
    return window;
}
void* __cdecl createWindow(const char* title, int l, int h, uint64_t flags) {
    static const auto f = realFunction<void*(__cdecl*)(const char*, int, int, uint64_t)>("SDL_CreateWindow");
    journal::step(format("SDL_CreateWindow, %d x %d, flags %llx", l, h, static_cast<unsigned long long>(flags)));
    return noteWindow(f(title, l, h, flags));
}
void* __cdecl createWindowWithProperties(uint32_t properties) {
    static const auto f = realFunction<void*(__cdecl*)(uint32_t)>("SDL_CreateWindowWithProperties");
    journal::step("SDL_CreateWindowWithProperties");
    return noteWindow(f(properties));
}
void __cdecl destroyWindow(void* window) {
    static const auto f = realFunction<void(__cdecl*)(void*)>("SDL_DestroyWindow");
    journal::step("the game closes its window");
    opening = 0;
    input::window(nullptr);
    f(window);
}

void* __cdecl createContext(void* window) {
    static const auto f = realFunction<void*(__cdecl*)(void*)>("SDL_GL_CreateContext");
    journal::step("creating the OpenGL context");
    void* contextRecord = f(window);
    if (!contextRecord) { journal::line("    context refused: " + sdlError()); return contextRecord; }
    const auto fetch = reinterpret_cast<const char*(WINAPI*)(unsigned)>(GetProcAddress(moduleGl, "glGetString"));
    const auto getIntegers = reinterpret_cast<void(WINAPI*)(unsigned, int*)>(GetProcAddress(moduleGl, "glGetIntegerv"));
    if (fetch) journal::line(std::string("    OpenGL: ") + text(fetch(0x1F01)) + " / " + text(fetch(0x1F02)));
    int relayArea[4] = {};
    if (getIntegers) getIntegers(0x0BA2 /* GL_VIEWPORT */, relayArea);
    int l = 0, h = 0;
    if (const auto pixels = realFunction<bool(__cdecl*)(void*, int*, int*)>("SDL_GetWindowSizeInPixels")) pixels(window, &l, &h);
    journal::line(format("    OpenGL surface: %d x %d, ", relayArea[2], relayArea[3]) +
                   (relayArea[2] == l && relayArea[3] == h ? "same as the window" : format("DIFFERENT from the window (%d x %d)", l, h)));
    return contextRecord;
}
bool __cdecl swapBuffers(void* window) {
    static const auto f = realFunction<bool(__cdecl*)(void*)>("SDL_GL_SwapWindow");
    input::draw();
    const bool ok = f(window);
    if (!ok) session::noteOnce("frame refused: " + sdlError());
    else if (images++ == 0) journal::step("first frame presented");
    return ok;
}
bool __cdecl setInterval(int value) {
    static const auto f = realFunction<bool(__cdecl*)(int)>("SDL_GL_SetSwapInterval");
    const bool ok = f(value);
    session::noteOnce(format("vertical sync %d: %s", value, ok ? "accepted" : "refused"));
    return ok;
}

void __cdecl pumpEvents() {
    static const auto f = realFunction<void(__cdecl*)()>("SDL_PumpEvents");
    lastRead = GetTickCount64();
    f();
    input::refresh();
}
bool __cdecl pollEvent(void* event) {
    static const auto f = realFunction<bool(__cdecl*)(void*)>("SDL_PollEvent");
    lastRead = GetTickCount64();
    input::refresh();
    while (f(event))
        if (!input::filterEvent(event)) return true;
    return false;
}

// Message boxes would block the session: their text goes to the journal.
struct MessageBoxFn {
    uint32_t flags;
    void* window;
    const char* title;
    const char* message;
};
bool __cdecl simpleMessage(uint32_t, const char* title, const char* message, void*) {
    journal::line(std::string("    GAME MESSAGE: ") + text(title) + ": " + text(message));
    return true;
}
bool __cdecl fullMessage(const MessageBoxFn* b, int* button) {
    if (b) simpleMessage(b->flags, b->title, b->message, b->window);
    if (button) *button = 0;
    return true;
}

// A link would open in the browser, which has network access.
bool __cdecl openLink(const char*) {
    session::noteOnce("opening a link in the browser: refused");
    return false;
}
void* __cdecl createProcess(const char* const*, bool) {
    session::noteOnce("new process requested from SDL: refused");
    return nullptr;
}
void* __cdecl createProcessWithProperties(uint32_t) { return createProcess(nullptr, false); }

// Mesa forces 3840 x 2160 on Xbox Series X, while SDL and the game follow the real video output. Without an answer about the console
// model, Mesa uses the window size. Its source code uses this function only for that.
HRESULT WINAPI unknownModel(void*) { return E_NOTIMPL; }

bool adjustMesaSize(HMODULE gallium, std::string& cause) {
    Module m;
    return openModule(gallium, m, cause) &&
           hookImports(m, {{nullptr, "GetGamingDeviceModelInformation", 0, reinterpret_cast<void*>(&unknownModel), nullptr, true}}, cause);
}

HMODULE fromPackage(const wchar_t* name, std::string& cause) {
    const HMODULE h = LoadPackagedLibrary(name, 0);
    if (!h) {
        cause = toUtf8(name) + format(": LoadPackagedLibrary, error %lu", GetLastError());
        journal::line("    " + cause);
    }
    return h;
}

}  // namespace

namespace sdl {

bool loadAll(std::string& cause) {
    std::string minorIssue;
    // Dependencies first. dxil.dll signs the shaders: without it, D3D12 refuses them.
    for (const wchar_t* name : {L"dxil.dll", L"z-1.dll", L"spirv_to_dxil.dll"}) fromPackage(name, minorIssue);
    const HMODULE gallium = fromPackage(L"libgallium_wgl.dll", cause);
    if (!gallium) return false;
    if (!adjustMesaSize(gallium, minorIssue)) journal::line("    Mesa size not adjusted: " + minorIssue);
    moduleGl = fromPackage(L"opengl32.dll", cause);
    if (!moduleGl) return false;
    moduleSdl = fromPackage(L"SDL3.dll", cause);
    if (!moduleSdl) return false;
    if (!realFunction<void*>("SDL_RunApp")) { cause = "SDL3.dll: SDL_RunApp not found"; return false; }
    input::prepare(moduleSdl);
    return true;
}

int runApp(int (*mainFunction)(int, char**)) {
    static char name[] = "PokeMMO";
    static char* arguments[] = {name, nullptr};
    return realFunction<int(__cdecl*)(int, char**, int (*)(int, char**), void*)>("SDL_RunApp")(1, arguments, mainFunction, nullptr);
}

HMODULE moduleHandle() { return moduleSdl; }
HMODULE opengl() { return moduleGl; }

void* address(const char* name) {
    void* foundFunction = reinterpret_cast<void*>(GetProcAddress(moduleSdl, name));
    if (!foundFunction || reinterpret_cast<uintptr_t>(name) <= 0xFFFF) return foundFunction;
#define F(name, f) {name, reinterpret_cast<void*>(&f)}
    static const std::map<std::string, void*> watchedFunctions = {
        F("SDL_Init", init), F("SDL_CreateWindow", createWindow), F("SDL_CreateWindowWithProperties", createWindowWithProperties),
        F("SDL_DestroyWindow", destroyWindow), F("SDL_GL_CreateContext", createContext), F("SDL_GL_SwapWindow", swapBuffers),
        F("SDL_GL_SetSwapInterval", setInterval), F("SDL_PumpEvents", pumpEvents), F("SDL_PollEvent", pollEvent),
        F("SDL_ShowSimpleMessageBox", simpleMessage), F("SDL_ShowMessageBox", fullMessage), F("SDL_OpenURL", openLink),
        F("SDL_CreateProcess", createProcess), F("SDL_CreateProcessWithProperties", createProcessWithProperties),
    };
#undef F
    const auto i = watchedFunctions.find(name);
    if (i != watchedFunctions.end()) return i->second;
    const auto j = input::functions().find(name);
    return j == input::functions().end() ? foundFunction : j->second;
}

Snapshot state() { return {opening.load(), lastRead.load(), images.load()}; }

}  // namespace sdl
