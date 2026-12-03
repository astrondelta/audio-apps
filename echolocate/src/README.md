# Echolocation

A replacement preset editor for the Pigtronix Echolution 2 (Ultra Pro / Filter Pro / Deluxe), built on the MIDI CC map published in the E2 User's Guide.

(Formerly "Echolocate" and "Echolution 2 Editor". Saved libraries carry over automatically on first launch.)

## Connecting
The editor talks MIDI. Plug a USB-MIDI interface into the pedal's **MIDI IN** (5-pin DIN), set the same channel in the editor and on the pedal (hold PRESET at power-up), and choose the interface under **MIDI Out**.
(The original app's USB protocol was never published, so the pedal's USB port isn't used.)

## Run it
- **Mac app:** unzip, drag *Echolocation.app* to Applications. It's unsigned, so the first time run
  `xattr -cr "/Applications/Echolocation.app"` in Terminal (or right-click > Open). If macOS says it's damaged, also run
  `codesign --force --deep -s - "/Applications/Echolocation.app"`.
- **No install:** open `index.html` in Chrome or Edge (Safari has no Web MIDI).
- **From source:** `npm install && npm start`; `npm run dist:mac` builds a signed-able DMG on a Mac.

## Using it
- Knobs: drag up and down, scroll, Shift for fine control, double-click to type a value.
- Touch switches: click = short press, hold = long press, click an LED label to jump to that state.
- Preset encoder: scroll or drag to choose, click to load, hold to save. Arrow keys / Enter / Space (tap) / Cmd-S also work.
- **Save To…** stores the patch in the library and, when connected, writes it to the pedal (Program Change, then all settings, then CC 28 Save).
- Presets, banks and the whole 60-slot device set save to and load from JSON files.

## Limits (from the published MIDI map)
- The pedal can't send its presets back, so factory presets start out "not captured". Rebuild them in the editor and save to capture them.
- LFO Sync and Delay Off only exist as long-press toggles, so they're sent as toggles and can't be restored absolutely.
- Advanced EXP/envelope mapping, envelope/ducking sensitivity and the feedback filter aren't in the MIDI map.
- Assumed values (the manual is ambiguous): CC 21 = 6 is Dry Kill ON, 7 OFF; CC 22 = 6 is Reverse + Duck; CC 28 save uses value 1.
