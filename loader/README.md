# Technical guide

UWP app that starts the official client with a real window, OpenGL and a **network limited to PokeMMO's servers**.
The gamepad also works as a mouse and keyboard. Unofficial project; the client is not included.

> **Status:** version 0.9.1 works on Xbox Series, including from a USB drive. Tested: signing in, chat, several days of play, 60 FPS full screen,
> sound, ROMs, menus, keyboard, pausing and resuming, and updating the game from the tools menu.

The app's technical identity is `PokeMMO-XUWP`: do not change it after installing, or the console would treat it as another app, without the installed
client and settings.

To understand how the Windows client runs on the console, see [docs/PORTING.md](../docs/PORTING.md).

To install and play, see the [main guide](../README.md#installation).

## Results

| Result | Meaning |
|---|---|
| `RUNNING` | The game has been running for less than 5 minutes. The report is updated every 30 seconds |
| `SUCCESS` | Window open and active for 5 minutes, pauses excluded. The game goes on |
| `CLOSED` | App closed from the console before 5 minutes, noticed at the next launch |
| `NO WINDOW` | No window after 3 minutes |
| `FROZEN` | The game has not read its window events for 60 seconds |
| `EXITED` | The game wanted to close; the journal says through which function |
| `RESTART` | The game wanted to restart, for example after a settings change: launch the app again |
| `EXCEPTION` | Unhandled error, detailed in the journal |
| `CRASH` | Sudden stop, noticed at the next launch |
| `NOT STARTED` | The game did not start: missing files, memory, SDL, Mesa or hook |
| `TOOLS` | The tools menu was opened; the report says what was done |
| `LOADER ERROR` | The loader itself failed; the report gives the error |

The controls are listed in the [main guide](../README.md#controls). L3 and R3 are never passed to the game, and the text you type is never written to
the loader's journal.

## Where the client is

At launch, the loader ([storage.cpp](storage.cpp)) looks for a `PokeMMO-Client` folder at the root of `E:`, `F:`, then `G:`. It uses the first one that
contains the client and accepts new files. The game then runs directly from it: nothing is copied, and settings and logs stay on the drive.
Otherwise, or if the console refuses to load `PokeMMO.exe` from the drive, the loader uses `LocalState\client`.

This needs the `removableStorage` and `broadFileSystemAccess` capabilities. The loader opens nothing else on the drive. Its own files, such as
`report.txt` and `journal.txt`, stay in `LocalState`. The idea comes from [openmohaa-UWP](https://github.com/caorthann-celt/openmohaa-UWP); no code was
copied.

## Tools menu

Holding Menu while the app launches opens a menu ([menu.cpp](menu.cpp)) before the client is loaded. It also opens when there is
no client. The app closes after it, so that a normal launch opens no other window than the game's.
At launch, the loader listens to this button for 1.5 seconds once the app is in the foreground; the journal records the result.

The client can be installed on a USB drive without a `PokeMMO-Client` folder: the menu creates it.

To add a tool, write its function in `menu.cpp` and add a line to the list in `menu::run()`.

**Downloading the client** ([download.cpp](download.cpp)) happens only when the player asks for it:

- The loader asks for `https://pokemmo.com/download_file/1/`, the link of the website's "Portable ZIP" page. The answer gives the address of the current
  ZIP and its revision.
- It then downloads this ZIP from `dl.pokemmo.com`, over HTTPS, and refuses any other server. After a network failure, it continues where it stopped.
- It presents itself as `PokeMMO-XUWP`. Nothing about the player or the console is added to the request.
- The ZIP stays in memory, and is neither modified nor shared. Its programs for Linux and macOS are not installed.

Without a network, `PokeMMO-Client.zip` can still be put in `LocalState` by hand: it is installed at launch if there is no client.

**Installing it** ([update.cpp](update.cpp)) takes three steps:

1. The ZIP is extracted to `PokeMMO-Client-update`, next to the client, and each file is checked. Until the end of this step, the client is not touched.
2. The old files move to `PokeMMO-Client-previous` and the new ones take their place. If a move fails, everything is put back.
   `PokeMMO.exe` leaves first and arrives last: after a power cut, an incomplete client is not launched, and the menu can repair it.
3. `config`, `roms` and `log` are never replaced. If the player asks for it, `config` and `roms` move to `PokeMMO-Client-backup`, which the loader never
   deletes.

In `LocalState`, these folders are named `client-update`, `client-previous` and `client-backup`.

## What the loader changes

- `PokeMMO.exe` is modified neither on disk nor in its code. Only its import tables are adapted, in memory, along with those of `lwjgl.dll`, which
  loads SDL.
- `mmo64.dll` is left as is.
- **Relay** ([relay.cpp](relay.cpp)): `mmo64.dll` looks up its own Windows functions and does not find them all on Xbox. The loader completes two
  Windows tables, in memory and in this process only: the registry functions in `advapi32.dll`, which are only forwarders on Xbox, and the ones that
  list programs, added to `kernelbase.dll`. They all lead to the real Windows functions: requests and answers pass through unchanged. The journal
  records only the names of the functions and the number of calls.
- An Xbox app sees very few programs: 2 when measured, including itself. This check therefore sees less than on a PC, because of the console and
  not of the loader.
- This check also asks for the list of DLLs loaded by the game. It can therefore see SDL3-UWP and Mesa: the loader does not hide them.
- **SDL3** is replaced by [SDL3-UWP](https://github.com/XboxEmulationHub/SDL3-UWP) 3.4.22-1, checked by SHA-256, and **OpenGL** by Mesa UWP. The
  client expects SDL 3.4.12: all its functions exist in this version.
- Mesa forces 3840 x 2160 on Xbox Series X. The loader does not give it the console model: Mesa then uses the real window size, like SDL and the game.
- The game runs on the window's thread, the only one UWP allows to read its events.
- The game's error messages go to the journal, and links to the browser are refused.
- No new process is allowed.

## Network

The manifest declares `internetClient`, outbound access only. The loader then accepts only:

- the app talking to itself;
- the HTTPS port (443) of `dl.pokemmo.com`, `files.pokemmo.com`, `dl.pokemmo.eu`, `files.pokemmo.eu` and `dl.pokemmo.download`, which the client
  uses for its news and updates;
- `loginserver.pokemmo.com` and `gameserver.pokemmo.com`, to sign in and play. The port is recorded;
- the chat server, `185.180.13.136` and its IPv6 address, port 7780 only. If PokeMMO changes it, the journal will show the new one.

Everything else is refused and recorded in the journal.

**Risk:** PokeMMO's rules forbid virtual machines, including Hyper-V, and modifying the client. The Xbox system is based on Hyper-V, and the loader
adapts the client in memory. Signing in can therefore lead to a ban, possibly of all the accounts of the same person. The loader hides none of this
from the game. Several days of play did not lead to a ban, but one can come later: see [Account risk](../README.md#account-risk).

The loader itself only contacts `pokemmo.com` and `dl.pokemmo.com`, to [download the client](#tools-menu).

This filter watches the network functions of `PokeMMO.exe`. The client's other DLLs mention no network library, but a call deliberately hidden in one
of them, `mmo64.dll` for example, would not be seen.

The client cannot update itself: that needs a new process, which is refused. At launch, the journal reports a version different from the one studied.

## Privacy

`journal.txt` includes the game's messages and the end of `client\log\console.log`. Read them before sharing.

## Build the app

Players do not need this: they install a [release](https://github.com/OSS-SH117/PokeMMO-XUWP/releases).

**With GitHub Actions:** the **Build** workflow runs each time code is pushed, or manually from the **Actions** tab. Its result is the `PokeMMO-XUWP`
artifact, kept for 14 days.

**On Windows:** you need Visual Studio 2022 with the UWP workload and its C++ tools, a Windows 10/11 SDK, and CMake 3.24 or later.

1. Add the DLLs listed in [third_party/README.md](../third_party/README.md).
2. Run `.\build.ps1`. The script runs the tests, builds the app and creates a test certificate in your personal store.
3. The package, its certificate and its dependency are in `dist\PokeMMO-XUWP`.

Never add the PokeMMO client or ROMs to the repository.

## Publish a release

1. Change the version in [Package.appxmanifest.in](Package.appxmanifest.in), push, and test the result of the **Build** workflow on a console.
2. In the **Actions** tab, run the **Release** workflow. It builds the app again, creates the tag from this version, and publishes `PokeMMO-XUWP.zip` with
   its SHA-256. By default it is marked as a pre-release.
3. Edit the release on GitHub to describe the changes.

Each build creates a new certificate. If a console refuses an update for this reason, players must uninstall the old version first.
