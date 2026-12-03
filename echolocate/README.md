# Echolocation

A replacement preset editor for the Pigtronix Echolution 2 delay pedal (Ultra Pro / Filter Pro / Deluxe). It replaces the original 2014 Pigtronix app, which no longer runs on modern macOS.

The editor talks to the pedal in two ways:

- **MIDI** (app → pedal only), using the CC map published in the E2 User's Guide.
- **USB serial** (both ways), reverse-engineered from the original app and tested on a real pedal (firmware 107). Over USB the app can read presets back, back up all 60 slots, and follow the pedal live.

It's an Electron app, and the same page also runs in Chrome or Edge (MIDI only).

## Folder layout

| Path | What's in it |
|---|---|
| `src/` | The app: Electron `main.js` / `preload.js`, the UI in `index.html`, and the build config. See [src/README.md](src/README.md) for install, run and usage. |
| `index.html` | A standalone copy of the UI to open in a browser. |
| `docs/` | [FEATURES.md](docs/FEATURES.md) (what works and how each control maps) and [usb-protocol.md](docs/usb-protocol.md) (the USB byte-level spec). |
| `test/` | `mock/` is a fake pedal for testing without hardware; `hardware/` runs against a real pedal; also a saved MIDI-to-USB map. |
| `tools/` | Python scripts for probing the pedal's serial port, plus `re/`, the helpers used to reverse-engineer the original app. |
| `backups/` | A USB backup of a pedal's 60 presets. |
| `Echolution 2.app` | The original Pigtronix app, kept for reverse-engineering reference. |

## Quick start

```sh
cd src
npm install
npm start          # run the app
npm run dist:mac   # build a universal DMG and zip into src/dist/
```
