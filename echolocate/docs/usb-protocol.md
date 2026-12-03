# Echolution 2 USB protocol

Recovered from the original Pigtronix app (`Echolution 2.app`, build 1.0.35, Xojo, 2014)
by disassembly, then checked against a real pedal (firmware 107) on 2026-11-13.
Items marked **✓** were confirmed on hardware. Items marked *(inferred)* come from reading
the code, not from seeing them on the wire.

## Seen on the wire (firmware 107)

```
→ SI      ← [SI 107 0000000000000002 0 ]          fw 107, serial (same as the USB serial number), flag
→ RG      ← [RG 200006A36E000000]
→ RP99    ← [RP99 00000020004080100000BD5F0038…7FD8B503 0]   trailing 0 = live buffer
→ RP0     ← [RP00 00000020004080180000BD5F0038…7FD8B503 1]   trailing 1 = stored preset
← :UP 00000020004080100000BD5F0038…7FD8B503 00 1 00384 00355]   pushed spontaneously; note the stray ']'
```

- USB: **VID 0x03EB (Atmel), PID 0x210D**, product "Echolution 2", vendor "Pigtronix powered by Atmel".
  On macOS it appears as `/dev/cu.usbmodem…`. ✓
- `RP<n>` is **read-only**: it doesn't switch the pedal's sound (RP99 was unchanged before and after). ✓
  All 60 reads take under a second.
- Knob bytes use the **full 0–255 range** (byte 10, now known to be REPEATS, read back as 0xBD). ✓
- Preset 0 and the live buffer differed only in byte 7 bit 3 (`led_engage`), and the pedal was bypassed. ✓
- `SP99 <hex>` changes the live sound immediately. The pedal replies with a `:UP` carrying the new buffer, and a
  following `RP99` returns exactly what was sent. ✓
- `SP<nn> <hex>` stores to memory silently (no reply). Reading it back with `RP<nn>` returns the same bytes. ✓
  Tested by rewriting slot 59 with its own contents.

Method names below (`EcholutionPort.StorePreset`, etc.) are the original app's symbols,
so anyone can re-check a claim with `tools/re/xd.py`.

## Transport

- ✓ The pedal appears as a **USB serial (CDC) port**. It is not HID and not USB-MIDI.
  The app scans every serial port and sends `SI` to each one to find the pedal
  (`EcholutionDetector.Event_Action`).
- ✓ **115200 baud, 8 data bits**, no parity, 1 stop bit. It works with no flow control. The app sets RTS and turns on
  CTS flow control; whether the firmware needs it is unknown.
- Everything is **ASCII text**. Hex is uppercase.
- **Host → pedal:** each command ends with CRLF (`\r\n`). Writes are often preceded
  by a bare CRLF to flush any half-written line.
- **Pedal → host:** lines end with CRLF. The app trims each line, then routes it by its
  first character:
  - `[` → a command response, e.g. `[RP05 <hex>]`. One line can hold several bracketed
    groups.
  - `:` → an unsolicited update (`:UP …`).

## Commands

| Send | Reply | Meaning |
|---|---|---|
| `SI` | `[SI <fields…>]` | Identify. The app treats any `[SI …]` reply as "pedal found". It reads firmware version and serial number from the fields *(field order inferred)*. |
| `RP<n>` | `[RP<nn> <64 hex>]` | **Read** preset *n* (0–59). `n` is sent as a plain decimal (`RP5`). The reply's number is two digits, read with `Val(Mid(tok,3,2))`. |
| `RP99` | `[RP99 <64 hex>]` | Read the **live edit buffer** (current sound). The app polls this on a timer. |
| `SP<nn> <64 hex>` | — | **Write** preset *nn* (zero-padded to 2 digits) with 32 bytes. |
| `SP99 <64 hex>` | — | Write the **live edit buffer** (audition without saving). The app sends this on every knob or LED change. |
| `IN <13 digits><10 hex>` | — | Simulate a touch switch. The digits are one per pad (0–12). The active pad's digit is the action (`1` short press, `2` long press, `3` button down, `4` button up); the others are `0`. Then come the five knob bytes as 2-digit hex, in the order repeats, time, mix, speed, depth. |
| `RG` | `[RG <hex>]` | Read global settings (8 bytes *(inferred)*). |
| `SG <16 hex>` | — | Write globals. Byte 0: low nibble and high nibble are two menu indices, MIDI channel and beat-clock subdivision *(which nibble is which is unconfirmed)*. Bytes 1–7 are echoed back unchanged. |
| `UP` | — | Sent by the app's tempo timer *(purpose unclear; possibly a request for an update)*. |
| `FU …` | `[FU Start]`, `[FU Okay]`, `[FU Same]`, `[FU Error: …]` | Firmware update. **Do not implement.** A bad flash could brick the pedal. |

Unsolicited update from the pedal:

```
:UP <64 hex> <t2> <t3> <t4> <t5>
```

- `<64 hex>` is the live edit buffer. It is pushed when you turn a knob or press a switch
  on the pedal.
- `t5` is the tap-tempo period. The app sets the tempo-LED timer to `t5 × 1.36533` ms.
- `t4` is the current tap tempo in ms (decimal), the same value as bytes 25–26. ✓

## The 32-byte preset

A preset travels as 64 hex characters, so it is 32 bytes. The byte numbers below are
0-based. Field names are from the original `EcholutionPreset` class
(`EcholutionPreset.parse_string_prefix`).

| Byte | Bits | Field | Notes |
|---|---|---|---|
| 0–1 | 16-bit word, MSB first | envelope / invert flags | For knob *k* (0 repeats, 1 time, 2 mix, 3 speed, 4 depth): bit `15-2k` = `env_k` (envelope controls this knob), bit `14-2k` = `inv_k` (inverted). Bits 5–0 unknown. |
| 2 | 7–5 | `led_modulation` ✓ | LFO wave: 0 TRI, 1 SQR, 2 RAMP, 3 RAND, 4–7 = the same with SUPER (MIDI CC 24 = 3–10). *(MIDI → USB mapper, 2026-11-17.)* |
| 2 | 4 | `led_modulation_taptempo` ✓ | LFO sync. Toggled by MIDI CC 24 = 2. *(MIDI → USB mapper, 2026-11-17.)* |
| 3 | 7–5 | `led_range` ✓ | Bits 6–5 = time range: 0 short, 1 med, 2 long (MIDI CC 17 = 3–5). `0x80` = delay line off (CC 17 = 2 toggles it; the range comes back afterwards, so the pedal keeps it elsewhere). *(MIDI → USB mapper, 2026-11-17.)* Earlier tests saw `SP99` writes ignored and a value `60`, so writes still need a hardware check. |
| 4 | 6, 5 | FX ✓ | Bit 6 = **HALO**, bit 5 = **PONG** (MIDI CC 18 = 4/5/6 gives `20`/`40`/`60`). *(MIDI → USB mapper, 2026-11-17.)* Angels = `0x60` = pong+halo. Some factory Pong presets show `0x00`, so they may get pong another way. Bits 4–0 unknown. |
| 5 | 7–5, 4–2 | `led_taps` ✓ | Multi-taps. Bits 7–5 = first tap, bits 4–2 = second tap (0 = none). Codes: 1 = 1, 2 = ¾, 3 = ⅔, 4 = ½, 5 = PHI. Bits 1–0 always 0. Decoded from the factory Multi-Tap Rhythms presets, e.g. "1 + PHI" = `0x34`, "1/2 + PHI" = `0x94`, "3/4 + 2/3" = `0x4C`. **Confirmed on hardware**: TAPS cycled `28 2C 30 34`. The long press gives `20` (one tap), then `24` (second tap = first, briefly). |
| 6 | 7–6, 5, 4 | filters ✓ | Bits 7–6 type: 0 none, 1 LP, 2 TAPE, 3 COMB. Bit 4 SWEEP. Bit 5 CRUSH (from Pure Crush / DynaCrush presets). **Confirmed on hardware**: the FILTER switch cycles `40 80 C0 10 50 90 D0 00` (LP, TAPE, COMB, sweep, LP+sweep, TAPE+sweep, COMB+sweep, none). |
| 7 | 7–5, 4, 3 | `led_bypass` ✓ | Bits 7–5 = delay line I/O: 0 normal, 1 trails, 2 listen (MIDI CC 21 = 3–5). Bit 4 = **dry signal on**: clear = dry kill (CC 21 = 7 on, 6 off). Confirmed by ear 2026-11-17. Bit 3 = `led_engage`: MIDI CC 27 engage sets it. *(MIDI → USB mapper, 2026-11-17.)* Whether an `SP99` write of bit 3 engages the pedal is still unconfirmed. |
| 8 | 7–5 | special functions ✓ | 0 off, 1 = **Reverse**, 2 = **Duck**, 3 = both (same order as MIDI CC 22). From factory presets: tape REVERSE / Crystal / Acid Head = 1, hey you... DUCK / 2290 Duck Pong = 2. |
| 8 | 4 | `env_sum` ✓ | **ENV → EXP** (MIDI CC 23 = 9/10). Turning it on also halved the mix byte (121 → 60). *(MIDI → USB mapper, 2026-11-17.)* |
| 9 | 7–4, 3–0 | **tap pitch size** ✓ | High nibble = tap 1, low nibble = tap 2, in semitones 0–12 (0 = no jump, as in all stored presets). MIDI CC 77/78 = 15 + semitones (3 = −12 … 27 = +12; 15 ignored). Up and down store the same nibble, so the direction isn't in these 32 bytes. *(mapper sweep, 2026-11-17)* |
| 10 | | **REPEATS** knob | fw 107. The 2014 app called this `knob_time`, but turning TIME doesn't move it and writing it doesn't change the delay. The knobs moved down one byte when the delay time moved to bytes 25–26. Confirmed by the user: repeats were wrong with byte 9. *(Needs a knob-turn check.)* |
| 11 | | `knob_mix` | |
| 12 | | `knob_speed` | |
| 13 | | `knob_depth` | |
| 14 | 7–6 | `glob_sens` | Envelope sensitivity (shared). |
| 14 | 5–0 | `glob_rel` | Envelope release (shared). |
| 15–24 | 5 × 16-bit words, MSB first, knob order as above | per-knob expression/envelope range | Bits 15–14 = `sens_k`, 13–10 = `rel_k`, 9–5 = `heel_k` (0–31), 4–0 = `toe_k` (0–31). |
| 25–26 | 16-bit, MSB first | **delay time** ✓ | Delay time in ms (same as `:UP` t4). **Firmware 107, tested:** the TIME knob and tap tempo both write here (the knob swept 73→732 ms). `SP99` with 500 ms plays 500 ms. **Writing 0 drops the delay to 4 ms**: never zero it. The 2014 app zeroed it so byte 10 would rule, but fw 107 ignores byte 10. |
| 27 | 7–3 | `exp_k` | Bit `7-k`: knob *k* follows the expression pedal. |
| 27 | 2–0 | `led_expression` ✓ | EXP target: 0 R, 1 T, 2 M, 3 S, 4 D, 5 none (MIDI CC 23 = 4–8, 3). The MIDI target doesn't set bits 7–3. *(MIDI → USB mapper, 2026-11-17.)* |
| 28 | | **default filter cutoff** ✓ | Signed byte −128…127. MIDI CC 74 (filter off) writes 4×CC − 128, so CC 64–127 wrap. `7F` = fully open. *(mapper sweep, 2026-11-17)* |
| 29 | | **LP cutoff** ✓ | As byte 28, with LP selected. COMB has no cutoff byte (CC 74 changes nothing). *(mapper sweep, 2026-11-17)* |
| 30 | | **TAPE cutoff** ✓ | As byte 28, with TAPE selected. *(mapper sweep, 2026-11-17)* |
| 31 | | **2nd tap volume** ✓ | Stored as attenuation: CC 76 = v → 255 − 2v (`FF` … `0F` at 120); 127 → `03`. *(MIDI → USB mapper, 2026-11-17.)* |

Preset **names are not stored on the pedal**. The app keeps them in its own SQLite DB,
keyed `device_preset-<serial>-<n>`.

The five LED panels in the app are 5-bit masks (`LightPanel.value`: bit *i* lights LED
*i*). `EcholutionDisplay.update_lights` builds those masks from the bytes above. That
function, plus the `led_panel_*_ButtonN` click handlers that write the bytes back, is
the place to finish decoding what each value means musically.

## What this enables (beyond the MIDI map)

- **Reading presets back from the pedal**, all 60 slots, which MIDI can't do.
- Absolute (not toggle) control of LFO sync, delay off, etc. The whole state is
  written in one `SP99`.
- Expression and envelope mapping, heel/toe ranges, sensitivity and release. None of
  these are in the MIDI map.
- Live sync both ways: the pedal pushes `:UP` when it is played.

## Still open

- The third `SI` field (`0`) and the trailing flag on `RP` replies (only 0 and 1 seen so far).
- Musical meaning of each LED byte value (needs `update_lights` and the click handlers,
  ideally confirmed on hardware).
- The pad index → physical switch mapping for `IN`.
- Bytes 0–1 bits 5–0 and bytes 28–31.
- The last `:UP` field changes on every update (355, 93, 125…). The app reads it as a tempo period, but it may be a counter.
