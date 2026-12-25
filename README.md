# DivaFrame

A [DivaModLoader](https://github.com/blueskythlikesclouds/DivaModLoader) plugin for **Hatsune Miku: Project DIVA Mega Mix+**. It uses the game's built-in 1024×576 mode for 3D scenes while keeping the selected display resolution for the interface. The default preset uses two-tap smoothing and a small DXVK texture bias.

**[Download the latest release](https://github.com/RuriChoco/DivaFrame/releases/latest)**

## Install

1. Close the game and mod manager. Install DivaModLoader if needed.
2. Download `DivaFrame-vX.Y.Z.zip` from Releases. Extract the `DivaFrame` folder into the game's `mods` directory. Check that `mods/DivaFrame/config.toml` sits beside `DivaFrame.dll`.
3. Enable DivaFrame in your mod manager. If you used the earlier Radeon610M build, remove that copy from `mods` first. Keep any logs you want to save.
4. Launch the game and check `mods/DivaFrame/DivaFrame.log` for the detected scene size and filter.

DivaFrame works independently of PotatoMM. Avoid running two mods that change the same resolution or filter settings. To uninstall, close the game and remove the `DivaFrame` folder. The plugin makes no permanent changes to the game executable.

## Settings

Edit `DivaFrame.ini` and restart the game. Each setting accepts `0` to leave the corresponding override or diagnostic off.

| Section | Key | Default | Effect |
| --- | --- | ---: | --- |
| Graphics | `LimitSceneResolution` | `1` | Request the reduced 3D preset. The engine can skip it, for example with supersampling active. |
| Graphics | `NativeMenus` | `0` | Experimental. Set to `1` with the scene limit on for full-resolution menu and Customization previews and a reduced gameplay viewport. |
| Graphics | `SceneFilter` | `5` | Reduced mode only: `1` bilinear, `5` light smoothing, `4` stronger smoothing, `0` engine default. |
| Graphics | `DisableAnisotropy` | `1` | Disable anisotropic filtering in DXVK. Try `0` for more detail on angled surfaces. |
| Graphics | `MipBiasQuarters` | `1` | DXVK mip bias in steps of +0.25, from `0` to `4`. Affects all mipmapped textures. |
| Graphics | `ShowStats` | `0` | Show FPS and average frame time in the upper left. Game capture can record this overlay. |
| Debug | `LogPerformance` | `0` | Write per-second timing and hardware samples to the log and a timestamped CSV under `logs/`. |

Lower scene resolution can leave visible stair-steps on distant outlines. The mip bias can reduce texture shimmer but may soften detail. Try `MipBiasQuarters=0` if textures look blurry. No global MSAA override is applied.

### Sharper module previews

Set `NativeMenus=1` and restart. This reserves full-size render targets at startup and switches the active 3D viewport on menu transitions. Full-size targets use more graphics memory even during songs. Test a demanding song before keeping this option. Set it back to `0` if performance drops or the image looks wrong.

Check `DivaFrame.log` for `Viewport: menu` and `Viewport: reduced` entries. The engine can pad the internal height to a multiple of 16, so a 1080p display may report 1088. Switching is limited to a recognized renderer layout with compatible targets. Supersampling or a competing renderer mod can prevent it.

## Compatibility and diagnostics

- Developed on Linux with Proton, DXVK, DivaModLoader 0.0.16 and an AMD Radeon 610M. The renderer checks the 64-bit game build and key instructions at startup. On an unrecognized build it skips scene changes. DXVK overrides and diagnostics are independent of this check.
- The two texture options require DXVK. The overlay needs a compatible, single-sample D3D11 back buffer. The plugin leaves the system's power profile and capture settings alone.
- With both diagnostics off, DivaFrame skips frame timing, HUD drawing and hardware sampling. A short startup log is still written. With logging enabled, the CSV measures intervals between pre-Present callbacks, including menus, loading and pauses. Each row has its own percentiles and overlapping slow-frame counts. For an average across rows, divide total frames by total window duration.
- Hardware sampling runs on a worker thread. GPU sensors currently target AMD PCI ID `1002:1506` via Linux sysfs. CPU and memory pressure readings use procfs through Wine's `Z:` mapping. Game CPU usage of 100% corresponds to one logical CPU. Missing readings are `-1` or `unknown`. Logs stay local.
- The optional [GameMode wrapper](tools/with-gamemode.sh) is separate from the mod ZIP. On Linux, prefix your game command with `sh /path/to/with-gamemode.sh` to request GameMode. Set `DIVA_GAMEMODE=0` to skip the request. It tries `gamemoderun` first, then the host's 64-bit client libraries inside Steam Runtime. Some 32-bit helpers may warn about the library architecture.

## Build and test

On Linux, install GNU Make, the MinGW-w64 x86-64 C compiler and `zip`. The headless tests also require Wine. No game files are needed.

```sh
make          # build/DivaFrame.dll
make test     # preset, renderer guards, timing and CSV checks
make package  # dist/DivaFrame-vX.Y.Z.zip
```

Override `MINGW` or `WINE` with the path to your compiler or Wine executable if needed. `make clean` removes `build/` and `dist/`.

This is an unofficial mod. Game files and third-party plugins are not included.
