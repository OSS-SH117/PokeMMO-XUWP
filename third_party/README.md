# Rendering DLLs to provide

| Folder | Content |
|---|---|
| `mesa/` | Mesa built **for UWP**: `opengl32.dll`, `libgallium_wgl.dll`, `dxil.dll`, `spirv_to_dxil.dll`, `z-1.dll` |
| `sdl/` | [SDL3-UWP](https://github.com/XboxEmulationHub/SDL3-UWP) 3.4.22-1: `SDL3.dll` |

A desktop version does not work: it expects a Win32 window. Without these DLLs, the loader cannot start the game.

- **Mesa:** [XboxEmulationHub/mesa-uwp 26.3.1](https://github.com/XboxEmulationHub/mesa-uwp/releases/tag/26.3.1), `bin/` folder of the ZIP.
  Copy only the DLLs listed above. SHA-256 of the ZIP: `fa21af753668225f1d7c6f180e51f3f1066a5bf01a5a8bb9e6f97e9186d2b083`.
- **`dxil.dll`:** not in this ZIP. Take it from the Windows SDK (`Windows Kits\10\Redist\D3D\x64` or `bin\<version>\x64`).

The GitHub workflow takes care of Mesa, `dxil.dll` and SDL3-UWP. Each DLL keeps its own license.
