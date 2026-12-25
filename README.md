# DivaFrame

DivaFrame lets you set separate 3D resolutions for menus, character customization and gameplay in *Hatsune Miku: Project DIVA Mega Mix+*. The interface keeps the selected display resolution. You can also enable an FPS overlay or record frame times.

## Install

1. Close the game and mod manager. Install [DivaModLoader](https://github.com/blueskythlikesclouds/DivaModLoader) if needed.
2. Download the mod ZIP from [Releases](https://github.com/RuriChoco/DivaFrame/releases/latest). Extract it so `mods/DivaFrame/` contains `config.toml`, `DivaFrame.ini`, and `DivaFrame.dll`.
3. Remove any older `Radeon610M` copy from `mods`, then enable DivaFrame. PotatoMM is optional.
4. Launch the game. Check `mods/DivaFrame/DivaFrame.log` for the scene size and filter.

Tested on Linux with Proton, DXVK, DivaModLoader 0.0.16 and a Radeon 610M. DivaFrame skips scene changes on unrecognized game builds. The DXVK texture settings and diagnostics work independently.

## 3D resolution

Edit `mods/DivaFrame/DivaFrame.ini` and restart the game. Leave `LimitSceneResolution=1` under `[Graphics]`. For example, to use 720p menus, full-resolution character previews and 576p gameplay:

```ini
[Resolution]
MenuResolution=1280x720
CustomizationResolution=native
GameplayResolution=1024x576
```

- `MenuResolution` covers the main menu and song list.
- `CustomizationResolution` (v1.6.1+) covers standalone and song-specific Customization. If omitted or invalid, it follows `MenuResolution`.
- `GameplayResolution` covers songs and loading.

Each accepts `native` (the current display size) or a 16:9 size from `960x540` up to the display size. An oversized request uses the display size. The engine rounds dimensions up to multiples of 16, so 1920×1080 can appear as `1920x1088` in `DivaFrame.log`.

To check switching, open Customization from the song list and return. Look for `Viewport: menu` → `Viewport: customization` → `Viewport: menu` in the log. All three can show `state 2:5`. If the game build lacks a recognized customization task, the song-specific preview uses the menu resolution.

Switching reserves full-size buffers throughout the session. Set all three values to `1024x576` for lower graphics memory use or `native` to leave the scene size alone.

Older INIs still work. Missing or invalid menu and gameplay settings default to 1024×576, except `NativeMenus=1` in `[Graphics]` supplies a native menu fallback.

## Graphics settings

`0` disables each override.

| `[Graphics]` | Default | Effect |
| --- | ---: | --- |
| `LimitSceneResolution` | `1` | Enable the resolution settings. Supersampling can prevent switching. |
| `SceneFilter` | `5` | Upscaling: `1` bilinear, `5` two-tap smoothing, `4` four-tap smoothing. |
| `DisableAnisotropy` | `1` | Disable anisotropic filtering in DXVK. Try `0` for more detail on angled surfaces. |
| `MipBiasQuarters` | `1` | DXVK mip bias: `0`–`4` in steps of +0.25. Try `0` if textures look soft. |
| `ShowStats` | `0` | Show FPS and average frame time on compatible single-sample D3D11 back buffers. Visible in recordings. |

## Diagnostics

`[Debug] LogPerformance=1` writes roughly one row per second to `logs/*.csv` and `DivaFrame.log`. By default only startup and viewport changes are logged.

- Timing covers pre-Present callbacks, including loading and pauses. Divide total frames by total `window_s` for average FPS. Percentiles apply to each row; slow-frame counts overlap.
- Game CPU usage of 100% means one logical CPU. Linux sensors require Wine's `Z:` mapping. GPU readings target PCI ID `1002:1506`. Missing readings appear as `-1` or `unknown`.
- Optional Linux [GameMode wrapper](tools/with-gamemode.sh): prefix the game command with `sh /path/to/with-gamemode.sh`. Set `DIVA_GAMEMODE=0` to skip it. The wrapper ships separately from the ZIP.

## Build and test

On Linux, install GNU Make, MinGW-w64 (x86-64), `zip`, and Wine for tests. No game files are required.

```sh
make          # build/DivaFrame.dll
make test     # headless checks with simulated renderer transitions
make package  # dist/DivaFrame-vX.Y.Z.zip
```

Set `MINGW` or `WINE` to override the compiler or Wine executable. `make clean` removes `build/` and `dist/`.
