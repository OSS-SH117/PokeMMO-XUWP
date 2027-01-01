# PokeMMO-XUWP

Play PokeMMO on your Xbox Series console. This app runs the official Windows client in Developer Mode, without modifying the `PokeMMO.exe` file.

![PokeMMO's login page on an Xbox Series console](docs/images/login-page.png)

**What works:** signing in, chat, playing at 60 FPS in full screen for more than an hour, sound, the controller, running from a USB drive, and pausing
and resuming. The controller can also act as a mouse and a keyboard.

> **Before you start:** it should work, and several days of play, including after a game update, did not lead to a ban. However, Xbox is not a platform
> PokeMMO officially supports, and this project is not affiliated with or approved by PokeMMO: **there is still a risk of a ban**. Play with an account
> you are ready to lose, and read [Account risk](#account-risk). The client and ROMs are not included.

## Installation

In short: install the app, put your ROMs on a USB drive, and let the app download PokeMMO from its official website.

### What you need

- An Xbox Series console with **Developer Mode** enabled: see [Microsoft's guide](https://learn.microsoft.com/windows/uwp/xbox-apps/devkit-activation).
  Xbox games you own do not run in this mode. To play them, switch the console back to **Retail Mode** in Dev Home; it restarts.
- A computer on the same network, to open the console's **Device Portal** in a browser. Its address is shown in Dev Home.
- Your own ROMs. Black or White is required.
- A USB drive, NTFS if possible, that is **not** set up for Xbox games. You can also [do without it](#installing-without-a-usb-drive).

### 1. Download the app

1. Open the [Releases page](https://github.com/OSS-SH117/PokeMMO-XUWP/releases) and download `PokeMMO-XUWP.zip` from the latest version.
2. Extract it on your computer.

Only download the app from this page.

### 2. Install it on the console

1. In the Device Portal, add an app and choose `PokeMMO-XUWP.msix`.
2. Add `Microsoft.VCLibs.x64.14.00.appx` as a dependency, then start the installation.
3. In Dev Home, open the app's details and change its type from **App** to **Game**. Without this, the game does not get enough memory.

### 3. Prepare the USB drive

1. At the root of the USB drive, create a folder named exactly `PokeMMO-Client`, and a `roms` folder inside it.
2. Put your `.nds` and `.gba` files in `roms`. Their names do not matter.

```text
E:\
└── PokeMMO-Client\
    └── roms\
        ├── your-black-or-white-rom.nds
        └── your-other-roms.gba
```

### 4. Install PokeMMO and play

1. Plug the drive into the console, then launch the app. The first time, a **Tools** menu opens by itself.

   <img src="docs/images/tools-menu.png" width="600" alt="The Tools menu, with the options to install, update or restore the client">

2. Choose **Install or update the client**, then **Download and install**. The app downloads the official client, about 320 MB, from PokeMMO's website.
3. Choose **Close the app**, then launch it again: the game opens.

The game runs from the drive and saves its settings there. **Keep the drive plugged in while you play.**

## Controls

The gamepad works as usual in the game. The loader adds a mouse and a keyboard for the screens that need them, such as the login page.

| Control | Effect |
|---|---|
| L3 (left stick click) | Shows or hides the cursor |
| Left stick | Moves the cursor |
| RT or A | Left click |
| LT | Right click |
| Right stick, up and down | Wheel |
| R3 (right stick click) | Opens or closes the console keyboard. Select the text field first |

While the cursor or keyboard is in use, the game does not receive the other gamepad buttons.

## If something goes wrong

In the Device Portal's file explorer, open the `LocalState` folder of `PokeMMO-XUWP`, then `report.txt`: it gives the result and its cause. The [technical guide](loader/README.md#results) explains each result.

| Problem | What to check |
|---|---|
| The app closes right away | Read `report.txt` |
| The **Tools** menu opens instead of the game | There is no complete client: choose **Install or update the client**. If you have a USB drive, check the name of its folder |
| "less than 4.5 GB" | Set the app type to **Game** in Dev Home |
| "client missing or incomplete" | The name of the folder or ZIP, and that it is the Windows version. `journal.txt` gives a reason for each "USB drive" line |
| The USB drive is "not available" or "read-only" | Plug it in before launching the app. On a Windows PC, open the properties of `PokeMMO-Client`, then **Security**, and give full control to **ALL APPLICATION PACKAGES** |
| On a Mac, ROMs are reported as invalid | Hidden `._` files may be next to them on the drive. Remove them with `dot_clean -m "/Volumes/YOUR_DRIVE/PokeMMO-Client"` |
| The console refuses an update | Follow the steps in [Updating the app](#updating-the-app) |
| The game closes when you accept its update | See [Updating the game](#updating-the-game) |
| The **Tools** menu does not open | Hold Menu, or press it several times, as soon as the app launches. The gamepad must already be on |
| The game shows a warning about your account or client, or you are banned | Stop using the loader and uninstall it: see [Account risk](#account-risk) |

`journal.txt` has more details. It includes messages from the game: read it before sharing it.

## Updating the game

When PokeMMO offers an update, the game cannot install it by itself on Xbox: it closes instead. Use the app's **Tools** menu:

1. Launch the app, then **hold the Menu button (Start)** right away until the menu opens. If it does not open, press the button several times instead.
2. Choose **Install or update the client**. It shows your version and the latest one.
3. Choose **Download and install**. Your settings, ROMs, mods and themes are kept.
4. Choose **Close the app**, then launch it again without holding Menu.

The client comes directly from PokeMMO's website. The installed one is only replaced once the download is complete and checked.

The menu updates the client the game uses, on the USB drive or in the console's storage. **Work on** lets you choose the other one.

To start over, set **Keep settings** or **Keep ROMs** to **NO** before installing. The old files are not deleted: they go to `PokeMMO-Client-backup`
(`client-backup` in `LocalState`).

The app may not support a new version of the game yet. Check that the login page opens **before you sign in**. If it does not, open the menu again and
choose **Restore the previous client**. The replaced version stays on the drive in `PokeMMO-Client-previous`.

## Updating the app

Download the new release and install it the same way, over the old version. The client, ROMs and settings are kept.

If the console refuses the update, its certificate has changed: uninstall the app, then install the new version. What is on the USB drive is not affected.

**Without a USB drive,** uninstalling deletes the client, ROMs and settings. First copy `client\roms` and `client\config` from `LocalState` to your
computer. After installing, install the client again from the menu, then copy the two folders back into `LocalState\client`.

## Installing without a USB drive

If the app does not find the folder on a USB drive, it uses its own storage on the console:

1. Launch the app. The **Tools** menu opens: choose **Install or update the client**, then **Download and install**.
2. Choose **Close the app**.
3. In the Device Portal's file explorer, open the `LocalState` folder of `PokeMMO-XUWP` and copy your ROMs into `client\roms`.
4. Launch the app again: the game opens.

## Account risk

**Your password:** you sign in on the game's own login page. The loader does not ask for your password or save it, and it
[limits the game's connections](loader/README.md#network) to PokeMMO's servers. The code is public, so anyone can check it.

**So far, so good:** one person has played for several days, including after a game update, without a warning or a ban.

**Good to know:** PokeMMO does not officially support Xbox and has not approved this loader. None of the client's files are modified, and neither is its
code. The loader gives it an environment to run in on Xbox, by redirecting some of its calls to Windows in memory
([details](loader/README.md#what-the-loader-changes)). PokeMMO could still see this as tampering under its
[code of conduct](https://pokemmo.com/en/code_of_conduct/), so a ban remains possible, even after a while. It could be temporary or permanent, and could
extend to your other accounts.

**If you get a warning or a ban, stop using this loader and uninstall it.**

The client and ROMs are not included. Do not use an account you are not ready to lose. You use this software at your own risk; the author is not
responsible for bans or any other loss.

## Project status

This is a personal project, maintained in my free time. Bug reports are welcome, but I may not answer or accept every change. You are free to fork it.
If you would like to take over the project, open an issue.

## Learn more

- [How it works](docs/PORTING.md): how a Windows program runs on Xbox, in simple terms.
- [Technical guide](loader/README.md): results, changes made in memory, network rules, privacy, and how to build the app and publish a release.

## Transparency

- This project was made by [OSS-SH117](https://github.com/OSS-SH117) with the help of [Claude Code](https://claude.com/claude-code), Anthropic's AI
  assistant, credited as co-author. Claude wrote most of the code and documentation; the maintainer directs the project and tests it on the console.
- Commits made with Claude carry a `Co-Authored-By` line.
- Nothing is described as working on Xbox until it has been tested on a console.
- No PokeMMO client, ROM, Microsoft or Nintendo file is, or will be, added to this repository.

## License

The source code is under the [MIT license](LICENSE). Other components keep their own licenses: see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
