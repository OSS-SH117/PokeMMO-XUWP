# How the Windows version of PokeMMO runs on Xbox Series

`PokeMMO.exe` is made for Windows PCs. This page explains how it runs on an Xbox Series console in developer mode, and what you need to
know to make it work. It covers loader version 0.9.0 and the December 2026 client (revision 36321).

To install and play, see the [installation guide](../README.md#installation). This is an unofficial project.

## The short version

An Xbox Series is very close to a Windows PC: same type of processor (x64), and a system based on Windows. **It can already run the game's
code.** There is no emulation, and the game is not recompiled.

What is missing is everything around the game. The console only opens its own kind of apps, called UWP apps, and it has no desktop windows,
no OpenGL, and usually no mouse or keyboard.

So this project adds a small UWP app, the **loader**. It:

1. loads `PokeMMO.exe` into memory;
2. connects it to the Windows functions it needs;
3. gives it a window, graphics and controller support;
4. starts it the normal way.

The loader changes some links between programs, in memory only. The `PokeMMO.exe` file and the game's code stay untouched.

## Why it is possible

- **The game is already compiled.** PokeMMO is written in Java, but the Windows client is built with GraalVM, which turns Java into a normal
  program. There is no Java to install on the console.
- **It uses common building blocks.** SDL3 handles the window, OpenGL the graphics and OpenAL the sound. SDL3 and OpenGL already have versions
  that work on Xbox.
- **The Windows functions are there.** We tested 1,386 functions used by the game and its libraries. All of them exist on the console. Only 15
  had to be found in a library with a different name.

> **Lesson:** Microsoft's tools hide many functions from UWP apps, but that does not mean they are missing. Test on the console before giving up.

## Step 1: load the game

Code: [src/image_loader.cpp](../src/image_loader.cpp)

Windows can load an EXE into another app with `LoadLibraryExW`, but it only does half the work. It puts the file in memory, but does not connect
it to Windows functions and does not start it. The loader does both.

**The trap: always use the real starting point.** Our first test called GraalVM directly, and it crashed. A Windows program prepares several
things before its main code runs. Skip that part, and the game uses memory that was never set up. The loader therefore starts the game at the
entry point written in the EXE, just like Windows does.

## Step 2: make the game feel at home

Code: [loader/hooks.cpp](../loader/hooks.cpp)

The game now runs inside another app, which confuses it. The loader steps in for a few functions:

| When the game... | The loader... |
|---|---|
| asks which program is running | answers `PokeMMO.exe`, not the loader. The game needs this to find its own data |
| loads SDL3 or OpenGL | gives it the Xbox versions |
| wants to close | saves a report first |
| wants to start another program | refuses, because it cannot work on the console |

If one of the required functions cannot be found, the game does not start at all. This is safer than running it half connected.

## Step 3: window and graphics

Code: [loader/sdl.cpp](../loader/sdl.cpp)

- **SDL3-UWP** replaces the game's SDL3 and creates an Xbox window.
- **Mesa** translates OpenGL into Direct3D 12, the graphics system of the console.
- **Sound** needs no change.

Four things to know:

1. **The game must run on the window's thread.** A thread is a line of work inside a program. On UWP, only the thread that owns the window can
   read its events, so the game has to run there.
2. **SDL is not loaded by the game itself, but by `lwjgl.dll`,** one of its libraries. The loader has to adapt that library too.
3. **Mesa forces a 4K image on Xbox Series X,** even when the game uses 1080p, and the two sizes no longer match. The loader stops Mesa from
   detecting the console model, so it uses the window size instead.
4. **`dxil.dll` is required** for Mesa's graphics. It is not in the Mesa download: it comes from the Windows SDK.

## Step 4: controller, mouse and keyboard

Code: [loader/input.cpp](../loader/input.cpp)

The game supports controllers, but some screens, such as the login page, need a mouse and a keyboard.

- **L3** shows a cursor, moved with the left stick. The game thinks a real mouse is connected.
- **R3** opens the console keyboard.
- While you use either one, the game sees an idle controller. Otherwise, your character would move too.

Two bugs we had to solve:

| Problem | Cause | Fix |
|---|---|---|
| Crash when the cursor touched a text field | The Xbox version of SDL cannot change the cursor shape | The request is ignored |
| Every letter typed twice | The keyboard sends each letter as a key and as text, and the game used both | Letters are sent as text only |

## Step 5: network

Code: [loader/network.cpp](../loader/network.cpp)

The network works without any special change. As a safety choice, the loader only allows PokeMMO's own servers: files, login, game and chat.

The chat server is given to the game as a number, not a name, so its address is written in the loader. **If PokeMMO changes it, the chat will
stop working until the loader is updated.**

## Step 6: the `mmo64.dll` crashes

Code: [loader/relay.cpp](../loader/relay.cpp)

`mmo64.dll` is a PokeMMO library that checks the system and the running programs. We did not modify or decompile it. What follows comes from
crash reports and from tests of the console itself.

**The problem.** Each Windows library has a list of the functions it offers, like a phone book. Most programs ask Windows to look up a function
for them. `mmo64.dll` seems to read the phone books itself, and on Xbox they are not organized like on a PC:

| Crash | What it looked for | What it found on Xbox |
|---|---|---|
| At login | Registry functions, in `advapi32.dll` | A note saying "see another library", which it tried to run as code |
| During the game | The list of running programs, in `kernelbase.dll` | Nothing: on Xbox, it is only listed in `kernel32.dll` |

**The fix.** The loader completes these two phone books, in memory and only inside its own app. The new entries lead to the real Windows
functions. `mmo64.dll` gets the real answers, unchanged.

After adding the entries, the loader checks that all 2,037 original functions of `kernelbase.dll` still work as before. If not, it undoes the
change and does not start the game.

**How we found the second cause.** Our first fix was in the wrong library. But every crash report contained the same number: 2037. We listed the
libraries loaded on the console, and only one had exactly 2,037 functions: `kernelbase.dll`. That was the phone book `mmo64.dll` was reading.

## Settings that matter

| Setting | Why |
|---|---|
| **Game** type in Dev Home | Required. An app only gets 1 GB of memory; a game gets 5 GB |
| Package name `PokeMMO-XUWP` | Never change it after installing. The console would see a new app, without your game files and settings |
| `codeGeneration` in the app manifest | Lets the loader create the small pieces of code used in step 6 |
| `removableStorage` and `broadFileSystemAccess` in the app manifest | Let the game run from a USB drive |
| Exact icon sizes | The build fails if they are wrong |

Players install a ready-made release, built by GitHub Actions. The PokeMMO client is never included. You provide the official
client and your own ROMs, on a USB drive or in the app's storage.

## Finding problems

There is no debugger here, only files copied from the console. These habits helped the most:

- Write each log line to disk right away, so that a crash does not erase it.
- Note each risky step **before** trying it. After a crash, you know where it stopped.
- Compare several crashes. What never changes is often the best clue.
- Measure before fixing. Two of our fixes were based on a wrong guess and did not work.

## When the game updates

The client cannot replace itself on Xbox, because an app cannot start another program from a folder. Our loader downloads and
installs the new version from the official website instead: see the [technical guide](../loader/README.md#tools-menu).
The log then shows `DIFFERENT VERSION`. Before logging in, check that:

1. the game still reaches the login page;
2. the log has no `missing import` line, which means a missing Windows function;
3. the log still has its two `relay` lines, from step 6.

If the game does not start, the report shows `NOT STARTED` and the reason. A console update can cause the same problems.

## What works

**Tested on Xbox Series with version 0.9.0:** login, chat, gameplay at 60 FPS, sound, controller, running from a USB drive, more than an hour of play,
pausing and resuming, and new sessions on later days.

**Account risk:** PokeMMO's rules forbid virtual machines and modified clients. Xbox itself runs on Microsoft's virtualization technology, and the
loader adapts the client in memory. Several days of play did not lead to a ban, but one is still possible.
The loader does not hide the console from the game's checks.
