#include "input.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <type_traits>
#include <vector>

#include "../src/journal.h"
#include "session.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>

namespace {

// SDL 3.4 values (SDL_events.h, SDL_gamepad.h).
enum : uint32_t {
    KEY_PRESSED = 0x300, KEY_RELEASED, TEXT_ENTERED = 0x303,
    MOUSE_MOTION = 0x400, MOUSE_BUTTON_PRESSED, MOUSE_BUTTON_RELEASED, MOUSE_WHEEL_TURNED,
    JOYSTICK_AXIS = 0x600, JOYSTICK_BALL, JOYSTICK_HAT, JOYSTICK_BUTTON_DOWN, JOYSTICK_BUTTON_UP,
    GAMEPAD_AXIS = 0x650, GAMEPAD_BUTTON_DOWN, GAMEPAD_BUTTON_UP,
};
enum { BUTTON_A = 0, LEFT_STICK_CLICK = 7, RIGHT_STICK_CLICK = 8 };
enum { AXIS_X = 0, AXIS_Y = 1, AXIS_RIGHT_Y = 3, LEFT_TRIGGER = 4, RIGHT_TRIGGER = 5 };

constexpr uint32_t EVENT_MARK = 0x4B504D43;  // reserved field of our events, to tell them apart from a real mouse
constexpr int TRIGGER_PRESSED = 16000;
constexpr float DEAD_ZONE = 0.15f, SCREENS_PER_SECOND = 1.2f, NOTCHES_PER_SECOND = 12.0f;
constexpr uint64_t MIN_STEP_US = 6000;  // the game empties its queue in one go: reading the gamepad once per frame is enough

struct EventBuffer {
    alignas(8) uint8_t raw[128] = {};
    template <typename T>
    void put(size_t position, T value) { std::memcpy(raw + position, &value, sizeof(T)); }
};
static_assert(sizeof(EventBuffer) == 128);

HMODULE moduleSdl = nullptr;
DWORD windowThread = 0;
void* gameWindow = nullptr;
void* gamepad = nullptr;

bool cursor = false, keyboard = false, keyboardIgnored = false;
bool toggleCursorBefore = false, keyboardBefore = false;
bool mouseSimulated = false;  // the last mouse used is ours
float x = 0, y = 0, wheel = 0;
uint32_t buttons = 0;     // SDL mask: 1 left, 4 right
bool textActive = false;  // text input opened by us, not by the game
uint64_t lastStep = 0, lastSearch = 0;

template <typename F>
F realFunction(const char* name) { return reinterpret_cast<F>(GetProcAddress(moduleSdl, name)); }

uint64_t microsecs() {
    static const int64_t frequency = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return f.QuadPart; }();
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return static_cast<uint64_t>(t.QuadPart / frequency * 1000000 + t.QuadPart % frequency * 1000000 / frequency);
}

// The game sees an idle gamepad.
bool gamepadMasked() { return cursor || (keyboard && !keyboardIgnored); }

// ---- Direct reads by the game ---------------------------------------------------------------------------------------------------

int16_t realAxis(void* m, int axis) {
    static const auto f = realFunction<int16_t(__cdecl*)(void*, int)>("SDL_GetGamepadAxis");
    return f(m, axis);
}
bool realButton(void* m, int button) {
    static const auto f = realFunction<bool(__cdecl*)(void*, int)>("SDL_GetGamepadButton");
    return f(m, button);
}
int16_t __cdecl axis(void* m, int a) { return gamepadMasked() ? int16_t{0} : realAxis(m, a); }
bool __cdecl button(void* m, int b) { return !gamepadMasked() && b != LEFT_STICK_CLICK && b != RIGHT_STICK_CLICK && realButton(m, b); }

// Raw triggers do not rest at zero.
int16_t atRest(void* joystick, int a) {
    static const auto f = realFunction<bool(__cdecl*)(void*, int, int16_t*)>("SDL_GetJoystickAxisInitialState");
    int16_t value = 0;
    return joystick && f && f(joystick, a, &value) ? value : int16_t{0};
}
int16_t __cdecl joystickAxis(void* j, int a) {
    static const auto f = realFunction<int16_t(__cdecl*)(void*, int)>("SDL_GetJoystickAxis");
    return gamepadMasked() ? atRest(j, a) : f(j, a);
}
bool __cdecl joystickButton(void* j, int b) {
    static const auto f = realFunction<bool(__cdecl*)(void*, int)>("SDL_GetJoystickButton");
    return !gamepadMasked() && f(j, b);
}
uint8_t __cdecl joystickHat(void* j, int c) {
    static const auto f = realFunction<uint8_t(__cdecl*)(void*, int)>("SDL_GetJoystickHat");
    return gamepadMasked() ? uint8_t{0} : f(j, c);
}
uint32_t __cdecl mouseState(float* sx, float* sy) {
    static const auto f = realFunction<uint32_t(__cdecl*)(float*, float*)>("SDL_GetMouseState");
    if (!mouseSimulated) return f(sx, sy);
    if (sx) *sx = x;
    if (sy) *sy = y;
    return buttons;
}

bool __cdecl startText(void* f) {
    session::noteOnce("input: the game opens a text field");
    textActive = false;
    return realFunction<bool(__cdecl*)(void*)>("SDL_StartTextInput")(f);
}
bool __cdecl startTextWithProperties(void* f, uint32_t properties) {
    session::noteOnce("input: the game opens a text field (with properties)");
    textActive = false;
    return realFunction<bool(__cdecl*)(void*, uint32_t)>("SDL_StartTextInputWithProperties")(f, properties);
}

// The game creates its own cursors. SDL-UWP cannot make them: it returns an empty cursor, then crashes when showing it.
// Ours is drawn by draw(); the system one keeps its arrow.
bool __cdecl chooseCursor(void*) { return true; }

// ---- Letters from the console keyboard -----------------------------------------------------------------------------------------

// Each letter arrives in two forms, a key then a text, and the game then writes two characters. While this keyboard is
// open, only the text reaches it. Other keys (backspace, enter, arrows) pass through normally.
std::set<uint32_t> heldKeys;

bool isLetterKey(const uint8_t* event) {
    uint32_t code = 0;
    uint16_t modifiers = 0;
    std::memcpy(&code, event + 28, sizeof(code));
    std::memcpy(&modifiers, event + 32, sizeof(modifiers));
    constexpr uint16_t SHORTCUT = 0x0DC0;  // Ctrl, left Alt, Windows: these combinations do not produce text
    constexpr uint32_t NO_CHARACTER = 0x40000000, EXTENDED = 0x20000000, DELETE_KEY = 0x7F;
    return code >= 0x20 && code != DELETE_KEY && !(code & (NO_CHARACTER | EXTENDED)) && !(modifiers & SHORTCUT);
}
bool holdKey(const uint8_t* event, bool keyDown) {
    uint32_t position = 0;
    std::memcpy(&position, event + 24, sizeof(position));
    // A release always follows the fate of its press: otherwise the key would stay down for the game.
    if (!keyDown) return heldKeys.erase(position) != 0;
    if (!keyboard || !isLetterKey(event)) return false;
    heldKeys.insert(position);
    session::noteOnce("input: letters sent as text only");
    return true;
}

// ---- Simulated mouse ---------------------------------------------------------------------------------------------------------------

void sendEvent(EventBuffer& e, uint32_t type) {
    static const auto f = realFunction<bool(__cdecl*)(void*)>("SDL_PushEvent");
    static const auto number = realFunction<uint32_t(__cdecl*)(void*)>("SDL_GetWindowID");
    e.put(0, type);
    e.put(4, EVENT_MARK);
    e.put(16, number(gameWindow));
    f(e.raw);  // SDL adds the time
}
void moveMouse(float dx, float dy) {
    EventBuffer e;
    e.put(24, buttons);
    e.put(28, x);
    e.put(32, y);
    e.put(36, dx);
    e.put(40, dy);
    sendEvent(e, MOUSE_MOTION);
}
void press(uint8_t number, bool buttonDown) {
    const uint32_t mask = 1u << (number - 1);
    if (((buttons & mask) != 0) == buttonDown) return;
    buttons = buttonDown ? buttons | mask : buttons & ~mask;
    EventBuffer e;
    e.put(24, number);
    e.put(25, static_cast<uint8_t>(buttonDown));
    e.put(26, uint8_t{1});
    e.put(28, x);
    e.put(32, y);
    sendEvent(e, buttonDown ? MOUSE_BUTTON_PRESSED : MOUSE_BUTTON_RELEASED);
}
void turnWheel(int notches) {
    EventBuffer e;
    e.put(28, static_cast<float>(notches));
    e.put(36, x);
    e.put(40, y);
    e.put(48, static_cast<int32_t>(notches));
    sendEvent(e, MOUSE_WHEEL_TURNED);
}

void toggleCursor(int width, int height) {
    cursor = !cursor;
    if (cursor) {
        if (x == 0 && y == 0) { x = static_cast<float>(width) / 2; y = static_cast<float>(height) / 2; }
        mouseSimulated = true;
        wheel = 0;
        moveMouse(0, 0);
    } else {
        press(1, false);
        press(3, false);
    }
    session::noteOnce(cursor ? "input: cursor shown (L3)" : "input: cursor hidden (L3)");
}

// ---- Console keyboard ------------------------------------------------------------------------------------------------------------

bool keyboardVisible() {
    static const auto f = realFunction<bool(__cdecl*)(void*)>("SDL_ScreenKeyboardShown");
    return f && f(gameWindow);
}
// Keyboard closed: text input returns to the state chosen by the game.
void releaseText(bool wasVisible) {
    if (!wasVisible || !textActive) return;
    textActive = false;
    static const auto stopInput = realFunction<bool(__cdecl*)(void*)>("SDL_StopTextInput");
    stopInput(gameWindow);
}
void toggleKeyboard() {
    static const auto activeTime = realFunction<bool(__cdecl*)(void*)>("SDL_TextInputActive");
    static const auto startInput = realFunction<bool(__cdecl*)(void*)>("SDL_StartTextInput");
    try {
        const auto inputPane = winrt::Windows::UI::ViewManagement::InputPane::GetForCurrentView();
        if (keyboard) {
            keyboardIgnored = true;  // if the closing is never announced, the gamepad comes back anyway
            const bool ok = inputPane.TryHide();
            session::noteOnce(ok ? "input: closing the keyboard (R3)" : "input: closing the keyboard refused");
            return;
        }
        // Without active text input, SDL would ignore the characters.
        const bool alreadyActive = activeTime(gameWindow);
        session::noteOnce(alreadyActive ? "input: text already enabled by the game" : "input: text enabled by the loader");
        if (!alreadyActive) textActive = startInput(gameWindow);
        const bool ok = keyboardVisible() || inputPane.TryShow();
        session::noteOnce(ok ? "input: keyboard requested (R3)" : "input: console keyboard REFUSED");
    } catch (const winrt::hresult_error& e) {
        session::noteOnce(format("input: keyboard unavailable, error %08x", static_cast<unsigned>(static_cast<int32_t>(e.code()))));
    }
}

// Our own access to the gamepad: SDL counts openings, so the game's one is not affected.
bool findGamepad(uint64_t now) {
    static const auto connected = realFunction<bool(__cdecl*)(void*)>("SDL_GamepadConnected");
    static const auto enumerate = realFunction<uint32_t*(__cdecl*)(int*)>("SDL_GetGamepads");
    static const auto openDevice = realFunction<void*(__cdecl*)(uint32_t)>("SDL_OpenGamepad");
    static const auto closeDevice = realFunction<void(__cdecl*)(void*)>("SDL_CloseGamepad");
    static const auto freeStrings = realFunction<void(__cdecl*)(void*)>("SDL_free");
    if (gamepad && connected(gamepad)) return true;
    if (gamepad) {
        closeDevice(gamepad);
        gamepad = nullptr;
        press(1, false);
        press(3, false);
    }
    if (lastSearch && now - lastSearch < 1000000) return false;
    lastSearch = now;
    int itemCount = 0;
    uint32_t* list = enumerate(&itemCount);
    if (list && itemCount > 0) gamepad = openDevice(list[0]);
    if (list) freeStrings(list);
    if (gamepad) session::noteOnce("input: gamepad ready, L3 cursor, R3 keyboard");
    return gamepad != nullptr;
}

// ---- Drawing -----------------------------------------------------------------------------------------------------------------------

struct Gl {
    void(WINAPI* getIntegers)(unsigned, int*) = nullptr;
    void(WINAPI* getFloats)(unsigned, float*) = nullptr;
    void(WINAPI* getBooleans)(unsigned, uint8_t*) = nullptr;
    uint8_t(WINAPI* activeTime)(unsigned) = nullptr;
    void(WINAPI* enable)(unsigned) = nullptr;
    void(WINAPI* disable)(unsigned) = nullptr;
    void(WINAPI* setScissor)(int, int, int, int) = nullptr;
    void(WINAPI* color)(float, float, float, float) = nullptr;
    void(WINAPI* mask)(uint8_t, uint8_t, uint8_t, uint8_t) = nullptr;
    void(WINAPI* clearScreen)(unsigned) = nullptr;
    void(WINAPI* target)(unsigned, unsigned) = nullptr;
    bool isReady = false;
};

Gl loadGl() {
    Gl g;
    const auto lookup = realFunction<void*(__cdecl*)(const char*)>("SDL_GL_GetProcAddress");
    if (!lookup) return g;
    bool ok = true;
    const auto fetch = [&](auto& f, const char* name) {
        f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(lookup(name));
        ok = ok && f;
    };
    fetch(g.getIntegers, "glGetIntegerv");
    fetch(g.getFloats, "glGetFloatv");
    fetch(g.getBooleans, "glGetBooleanv");
    fetch(g.activeTime, "glIsEnabled");
    fetch(g.enable, "glEnable");
    fetch(g.disable, "glDisable");
    fetch(g.setScissor, "glScissor");
    fetch(g.color, "glClearColor");
    fetch(g.mask, "glColorMask");
    fetch(g.clearScreen, "glClear");
    fetch(g.target, "glBindFramebuffer");
    g.isReady = ok;
    if (!ok) session::noteOnce("input: OpenGL functions missing, cursor invisible");
    return g;
}

// Arrow: X black outline, . white inside.
constexpr const char* ARROW[] = {
    "X", "XX", "X.X", "X..X", "X...X", "X....X", "X.....X", "X......X", "X.......X", "X........X", "X.........X",
    "X......XXXXX", "X...X..X", "X..XX..X", "X.X  X..X", "XX   X..X", "X     X..X", "      X..X", "       XX",
};
struct Stroke { int x, y, width; bool white; };
std::vector<Stroke> strokes() {
    std::vector<Stroke> r;
    int line = 0;
    for (const char* s : ARROW) {
        for (int i = 0; s[i];) {
            int j = i;
            while (s[j] == s[i]) ++j;
            if (s[i] != ' ') r.push_back({i, line, j - i, s[i] == '.'});
            i = j;
        }
        ++line;
    }
    return r;
}

}  // namespace

namespace input {

void prepare(HMODULE sdl) { moduleSdl = sdl; }

void window(void* f) {
    gameWindow = f;
    windowThread = GetCurrentThreadId();
    cursor = keyboard = keyboardIgnored = textActive = false;
    heldKeys.clear();
    buttons = 0;
    lastStep = 0;
}

void refresh() {
    if (!gameWindow || GetCurrentThreadId() != windowThread) return;
    const uint64_t now = microsecs();
    if (lastStep && now - lastStep < MIN_STEP_US) return;
    const float seconds = lastStep ? std::min(static_cast<float>(now - lastStep) * 1e-6f, 0.1f) : 0.0f;
    lastStep = now;

    const bool wasVisible = keyboard;
    keyboard = keyboardVisible();
    if (keyboard) session::noteOnce("input: console keyboard visible");
    else {
        keyboardIgnored = false;
        releaseText(wasVisible);
    }
    if (!findGamepad(now)) return;

    static const auto byteSize = realFunction<bool(__cdecl*)(void*, int*, int*)>("SDL_GetWindowSize");
    int width = 0, height = 0;
    if (!byteSize(gameWindow, &width, &height) || width <= 0 || height <= 0) return;

    const bool toggleCursorNow = realButton(gamepad, LEFT_STICK_CLICK), keyboardAsked = realButton(gamepad, RIGHT_STICK_CLICK);
    if (keyboardAsked && !keyboardBefore) toggleKeyboard();
    keyboardBefore = keyboardAsked;
    // The console keyboard uses the gamepad itself.
    const bool inputActive = keyboard && !keyboardIgnored;
    if (toggleCursorNow && !toggleCursorBefore && !inputActive) toggleCursor(width, height);
    toggleCursorBefore = toggleCursorNow;
    if (!cursor) return;
    if (inputActive) {
        press(1, false);
        press(3, false);
        return;
    }

    const float sx = static_cast<float>(realAxis(gamepad, AXIS_X)) / 32767.0f, sy = static_cast<float>(realAxis(gamepad, AXIS_Y)) / 32767.0f;
    const float tilt = std::sqrt(sx * sx + sy * sy);
    if (tilt > DEAD_ZONE) {
        // Squared speed: precise near the centre, fast at full tilt.
        const float force = std::min((tilt - DEAD_ZONE) / (1.0f - DEAD_ZONE), 1.0f);
        const float distance = force * force * SCREENS_PER_SECOND * static_cast<float>(height) * seconds;
        const float nx = std::clamp(x + sx / tilt * distance, 0.0f, static_cast<float>(width - 1));
        const float ny = std::clamp(y + sy / tilt * distance, 0.0f, static_cast<float>(height - 1));
        const float dx = nx - x, dy = ny - y;
        x = nx;
        y = ny;
        if (dx != 0 || dy != 0) moveMouse(dx, dy);
    }
    press(1, realAxis(gamepad, RIGHT_TRIGGER) > TRIGGER_PRESSED || realButton(gamepad, BUTTON_A));
    press(3, realAxis(gamepad, LEFT_TRIGGER) > TRIGGER_PRESSED);

    const float right = static_cast<float>(realAxis(gamepad, AXIS_RIGHT_Y)) / 32767.0f;
    if (std::fabs(right) < 0.3f) wheel = 0;
    else wheel -= right * NOTCHES_PER_SECOND * seconds;
    if (const int notches = static_cast<int>(wheel)) {
        turnWheel(notches);
        wheel -= static_cast<float>(notches);
    }
}

bool filterEvent(void* event) {
    if (!event) return false;
    auto* o = static_cast<uint8_t*>(event);
    uint32_t type = 0, reserved = 0, deviceId = 0;
    std::memcpy(&type, o, 4);
    std::memcpy(&reserved, o + 4, 4);
    std::memcpy(&deviceId, o + 16, 4);
    const auto neutralize = [&](int16_t value) { std::memcpy(o + 24, &value, 2); };
    switch (type) {
        case KEY_PRESSED: case KEY_RELEASED: return holdKey(o, type == KEY_PRESSED);
        case TEXT_ENTERED:
            session::noteOnce("input: text reaches the game (content never recorded)");
            return false;
        case MOUSE_MOTION: case MOUSE_BUTTON_PRESSED: case MOUSE_BUTTON_RELEASED:
            if (reserved != EVENT_MARK) {
                mouseSimulated = cursor;
                session::noteOnce("input: a real mouse is in use");
            }
            return false;
        // Releases always pass through: otherwise a button would stay down for the game.
        case GAMEPAD_BUTTON_DOWN: case GAMEPAD_BUTTON_UP:
            if (o[20] == LEFT_STICK_CLICK || o[20] == RIGHT_STICK_CLICK) return true;
            return type == GAMEPAD_BUTTON_DOWN && gamepadMasked();
        case GAMEPAD_AXIS:
            if (gamepadMasked()) neutralize(0);
            return false;
        case JOYSTICK_AXIS:
            if (gamepadMasked()) {
                static const auto finder = realFunction<void*(__cdecl*)(uint32_t)>("SDL_GetJoystickFromID");
                neutralize(atRest(finder(deviceId), o[20]));
            }
            return false;
        case JOYSTICK_HAT:
            if (gamepadMasked()) o[21] = 0;
            return false;
        case JOYSTICK_BUTTON_DOWN: return gamepadMasked();
        default: return false;
    }
}

// Rectangles cleared through the scissor: this depends on neither the game's shaders nor its textures, and few settings need restoring.
void draw() {
    if (!cursor || !gameWindow || GetCurrentThreadId() != windowThread) return;
    static const Gl g = loadGl();
    static const std::vector<Stroke> arrow = strokes();
    if (!g.isReady) return;
    static const auto windowSize = realFunction<bool(__cdecl*)(void*, int*, int*)>("SDL_GetWindowSize");
    static const auto pixels = realFunction<bool(__cdecl*)(void*, int*, int*)>("SDL_GetWindowSizeInPixels");
    int l = 0, h = 0, pixelWidth = 0, pixelHeight = 0;
    if (!windowSize(gameWindow, &l, &h) || !pixels(gameWindow, &pixelWidth, &pixelHeight) || l <= 0 || h <= 0) return;

    constexpr unsigned CURRENT_TARGET = 0x8CA6, DRAW_TARGET = 0x8CA9, SCISSOR_TEST = 0x0C11, SCISSOR_BOX = 0x0C10, COLOR_MASK = 0x0C22, COLOR_WRITE_MASK = 0x0C23, BACK_BUFFER_BYTES = 0x4000;
    int target = 0, relayArea[4] = {};
    float color[4] = {};
    uint8_t mask[4] = {};
    g.getIntegers(CURRENT_TARGET, &target);
    g.getIntegers(SCISSOR_BOX, relayArea);
    g.getFloats(COLOR_MASK, color);
    g.getBooleans(COLOR_WRITE_MASK, mask);
    const bool scissorWasOn = g.activeTime(SCISSOR_TEST) != 0;

    if (target) g.target(DRAW_TARGET, 0);
    g.enable(SCISSOR_TEST);
    g.mask(1, 1, 1, 1);
    const int unit = std::max(1, pixelHeight / 540);
    const int cursorX = static_cast<int>(x * static_cast<float>(pixelWidth) / static_cast<float>(l)), cursorY = static_cast<int>(y * static_cast<float>(pixelHeight) / static_cast<float>(h));
    for (const bool white : {false, true}) {
        const float c = white ? 1.0f : 0.0f;
        g.color(c, c, c, 1.0f);
        for (const auto& t : arrow) {
            if (t.white != white) continue;
            g.setScissor(cursorX + t.x * unit, pixelHeight - cursorY - (t.y + 1) * unit, t.width * unit, unit);  // OpenGL counts from the bottom
            g.clearScreen(BACK_BUFFER_BYTES);
        }
    }

    g.color(color[0], color[1], color[2], color[3]);
    g.mask(mask[0], mask[1], mask[2], mask[3]);
    g.setScissor(relayArea[0], relayArea[1], relayArea[2], relayArea[3]);
    if (!scissorWasOn) g.disable(SCISSOR_TEST);
    if (target) g.target(DRAW_TARGET, static_cast<unsigned>(target));
}

const std::map<std::string, void*>& functions() {
#define F(name, f) {name, reinterpret_cast<void*>(&f)}
    static const std::map<std::string, void*> list = {
        F("SDL_GetGamepadAxis", axis), F("SDL_GetGamepadButton", button), F("SDL_GetJoystickAxis", joystickAxis),
        F("SDL_GetJoystickButton", joystickButton), F("SDL_GetJoystickHat", joystickHat), F("SDL_GetMouseState", mouseState),
        F("SDL_StartTextInput", startText), F("SDL_StartTextInputWithProperties", startTextWithProperties),
        F("SDL_SetCursor", chooseCursor),
    };
#undef F
    return list;
}

}  // namespace input
