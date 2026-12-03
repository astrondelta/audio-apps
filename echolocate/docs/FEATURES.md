# Echolocation: features and mapping status

Echolocation is a preset editor for the Pigtronix Echolution 2. It talks to the pedal in two ways:

- **MIDI** (CC messages, one way: app → pedal). This is the original editor's method.
- **USB** (the pedal's serial port, both ways). Reverse-engineered from the 2014 Pigtronix app and
  tested on a real pedal (firmware 107, E2 Filter Pro). The byte-level spec is in
  [usb-protocol.md](usb-protocol.md).

Status as of 2026-11-17. Rows marked "mapper" were decoded by sending MIDI and reading the USB bytes on the real pedal.

## Legend

| Mark | Meaning |
|---|---|
| ✅ | Works and was confirmed on the real pedal |
| ☑️ | Works in the app and passes the mock-pedal tests, but hasn't been confirmed on hardware |
| 🟡 | Partial |
| ❌ | Not mapped yet |

---

## Features that exist

### Library and files
- ✅ 60-slot library (6 banks × 10), saved locally, with names (the pedal doesn't store names).
- ✅ Load a slot. Over USB it is sent to the pedal straight away (auditioned with `SP99`, not saved).
- ✅ Save to a slot. Over USB this writes pedal memory (`SP<nn>`), reads the slot back and checks it.
- ✅ Export and import files: one preset (`.e2preset.json`), a bank (`.e2bank.json`), or the full device set (`.e2set.json`).
- ✅ **Back Up Pedal**: reads all 60 stored presets over USB into an `.e2usb.json` file.
- ☑️ **Restore Backup**: writes a backup to the pedal, asks for confirmation first, and checks each slot.
- ✅ Slots read from the pedal keep their raw 32 bytes, so settings the app can't show yet still go back unchanged.

### Knobs
| Control | MIDI | USB (both ways) |
|---|---|---|
| Repeats | ✅ CC 12 | ☑️ byte 10 (fixed 2026-11-15; it was wrongly byte 9, which changes pitch) |
| Mix, Speed, Depth | ✅ CC 14–16 | ✅ bytes 11–13 (0–255 on fw 107) |
| Time | ✅ CC 13 (approximate ms, limited to the delay range) | ✅ exact ms in bytes 25–26 (4 ms – 10 s) |

### Tempo
- ✅ Tap tempo from the app: MIDI CC 25, or the exact ms over USB.
- ✅ The TAP TEMPO LED blinks at the pedal's real tempo while USB is connected.
- ☑️ **Note value**: tap or type a quarter-note BPM, then pick 1/2, 1/4., 1/4, 1/4T, 1/8., 1/8, 1/8T or 1/16.
  The delay is the beat × the note value. Over MIDI it is approximate.
- ☑️ **SYNC**: the TIME knob snaps to note values of the current tempo. The mouse wheel steps one note value per notch.
- ✅ MIDI clock in/out/copy globals (CC 79–81).

### Switches and LEDs
| Function | MIDI | USB (both ways) |
|---|---|---|
| Multi-taps: first and second tap (1, ¾, ⅔, ½, PHI) | ✅ CC 19 | ✅ byte 5 |
| Filter type: LP / TAPE / COMB | ✅ CC 20 | ✅ byte 6 bits 7–6 |
| Filter sweep | ✅ CC 20 | ✅ byte 6 bit 4 |
| Bit crush | ✅ CC 20 | 🟡 byte 6 bit 5, decoded from presets (no CRUSH switch on the Filter Pro) |
| Reverse / Duck | ✅ CC 22 | ✅ byte 8 bits 7–5 |
| HALO | ✅ CC 18 | ✅ byte 4 bit 6 (FILTER long press on the Filter Pro) |
| Engage / bypass | ✅ CC 27 | 🟡 byte 7 bit 3, confirmed by the mapper (MIDI bypass/engage moves it). Writing it over USB still isn't confirmed; the app checks and warns. |
| PONG | ✅ CC 18 | ☑️ byte 4 bit 5 (mapper) |
| Delay time range (short / med / long) | ✅ CC 17 | ☑️ byte 3 bits 6–5: 0 short, 1 med, 2 long (mapper). USB writes may be ignored on fw 107. |
| Delay line off | ✅ CC 17 toggle | ☑️ byte 3 = 0x80 (mapper). Absolute over USB, not a toggle. |
| Delay line I/O mode, dry kill | ✅ CC 21 | ☑️ byte 7 bits 7–5: 0 normal, 1 trails, 2 listen; bit 4 = dry signal on, clear = dry kill (mapper; confirmed by ear) |
| LFO waveform (incl. "super" and tap-sync) | ✅ CC 24 | ☑️ byte 2 bits 7–5 = 0–7 (TRI SQR RAMP RAND, then super), bit 4 sync (mapper) |
| Expression target, ENV → EXP | ✅ CC 23 | ☑️ byte 27 bits 2–0: 0 R, 1 T, 2 M, 3 S, 4 D, 5 none; byte 8 bit 4 = ENV (mapper) |
| 2nd tap volume | ✅ CC 76 | ☑️ byte 31, inverted: CC 0 → 0xFF, 64 → 0x7F, 127 → 0x03 (mapper) |
| Tap pitch size (Jump max pitch) | ✅ CC 77–78 (= 15 + semitones; fixed 2026-11-17, it was off by one) | ☑️ byte 9 nibbles, 0–12 semitones. The direction isn't stored. |
| Filter cutoffs (default / LP / TAPE) | ✅ CC 74 (now sent as 0–63; the pedal wraps 64–127 to the bottom) | ☑️ bytes 28 / 29 / 30, signed. COMB has no cutoff. |

### Advanced (MIDI only)
- ✅ Filter cutoffs per filter (CC 74), second-tap volume (CC 76), tap pitch / Jump max pitch (CC 77–78). These are now also linked over USB.
- ✅ Performance: expression pedal (CC 4), remote footswitches (Jump / Freeze / preset), looper (CC 31).
- ✅ MIDI channel, send pacing, auto-send, and a MIDI monitor.

### USB tools
- ✅ Connect / disconnect, firmware and serial number readout, live 32-byte view (changed bytes flash amber).
- ✅ Live sync from the pedal (`:UP` pushes), plus optional polling (`RP99`).
- ✅ Knob scale setting (0–255 for firmware 107, 0–127 for older units).
- 🚫 Firmware update (`FU`) is **deliberately not supported**, because a failed flash can brick the pedal.

---

## Features yet to be mapped (USB)

These work over MIDI but aren't decoded in the USB preset bytes yet. They are kept as raw bytes and written back unchanged.

| Feature | Likely bytes | What's known |
|---|---|---|
| Per-knob expression assignment | byte 27 bits 7–3 | The MIDI EXP target doesn't set these. |
| Envelope → knob, invert | bytes 0–1 | One env bit and one invert bit per knob. ENV→EXP on also halved the mix byte (121 → 60). |
| Heel / toe ranges, sensitivity, release | bytes 14–24 | Layout known from the 2014 app; not on the drawn pedal yet. |
| Unknown bits | bytes 0–1 bits 5–0, byte 4 bits 4–0 | Passed through unchanged. |

### Other open items
- **Preset select / LCD number over USB**: no command is known, so the pedal's display doesn't change when a slot is
  auditioned. MIDI program change does change it.
- **Touch pad simulation (`IN`)**: the command is known, but which pad index is which switch isn't.
- **Hardware tap + note value**: taps on the pedal's own footswitch arrive like TIME knob turns, so the app can't apply a note value to them.
- **Global settings over USB** (`RG`/`SG`): read works; the field meanings (MIDI channel, clock subdivision) aren't confirmed, so the app doesn't write them.
- **Last `:UP` field**: it may be a tempo period or a counter.

### How to map more
**Run Mapper** (USB tools panel, needs MIDI and USB both connected) does this automatically. It sends each MIDI
setting in the table above (49 probes, ~30 s), reads the live bytes (`RP99`) after each one, and lists what changed.
Each probe starts from the same baseline written with `SP99`. Bytes that change on their own are flagged as noise, and
the live sound is put back at the end. Stored slots are never written. **Save Results** exports an `.e2map.json` file.
Known fields (filter, reverse, bypass) are probed too, to check the method.

You can also use [tools/watch.py](../tools/watch.py), or the live byte view in the app, while pressing a switch on the pedal. The byte
that flashes is the one to decode. Factory presets with known names (e.g. "2290 Duck Pong") help too.
