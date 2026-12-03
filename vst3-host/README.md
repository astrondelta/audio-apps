# VST3 Host

A small macOS app for playing live audio through one VST3 plugin. It takes a mono (default) or stereo input from your audio interface, runs it through the plugin, and sends stereo out. It's built with JUCE.

## What it does

- Load any `.vst3` file and open its editor window.
- Switch between mono and stereo input. The host asks the plugin for a 1-in/2-out or 2-in/2-out layout. If the plugin refuses mono input, the host copies the mono signal to both inputs.
- Input gain, level meters, mute output (on at launch) and plugin bypass.
- Choose the audio device in Audio settings. Settings are saved between launches.
- A headless test mode, `VST3Host --test <plugin.vst3>`, checks channel routing and levels for a plugin. `run_test.py` runs it over several installed plugins, and `test_results.txt` holds a sample run.

## Folder layout

| Path | What's in it |
|---|---|
| `VST3 Host/Main.cpp` | All of the app's source: the audio engine, the UI and the test mode. |
| `VST3 Host/build.sh` | Builds `VST3 Host.app` (Apple Silicon, macOS 12+) using only Xcode's command-line compiler, with no Projucer or CMake. |
| `VST3 Host/Info.plist`, `AppIcon.icns`, `icon.png`, `make_icon.swift` | App bundle metadata and the icon. |
| `VST3 Host/previous/` | Earlier builds (not tracked by git). |
| `JUCE/` | The JUCE framework, used as-is. |

## Build and run

```sh
cd "VST3 Host"
./build.sh
open "VST3 Host.app"
```

Object files go into `obj/`, and later builds only recompile the files that changed.
