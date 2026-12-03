# Reverse-engineering helpers

Used to recover the Echolution 2 USB protocol from the original app
(`Echolution 2.app`, Xojo, i386 Mach-O, symbols intact). See `../../docs/usb-protocol.md`.

```sh
BIN="../../Echolution 2.app/Contents/MacOS/Echolution 2"
objdump -d --no-show-raw-insn "$BIN" > dis.txt
otool -Iv "$BIN" > stubs.txt

# readable pseudo-code for one method (substring match on the symbol)
python3 xd.py "$BIN" dis.txt stubs.txt 'EcholutionPort.StorePreset%'

# raw disassembly with string literals and runtime-stub names filled in
python3 annotate.py "$BIN" dis.txt stubs.txt 'EcholutionPort.Write%' x

# property name -> field offset table for a class
python3 annotate.py "$BIN" dis.txt stubs.txt 'EcholutionPreset.__ctblinit' x | python3 props.py
```

`xd.py` is a heuristic: it tracks stack slots and call arguments, so it reads Xojo's
very regular codegen well. It does not track loop counters, though, so a loop index
shows up as a constant (often `0` or the loop bound). Check the raw `annotate.py`
output when a value looks wrong.

Notes for this binary:
- String literals are 24-byte objects in `__DATA,__basicstring`. +4 holds a pointer to a
  Pascal string in `__cstring` and +12 holds the length.
- Calls into `__symbol_stub` are Xojo runtime imports (`_RuntimeAddString`, etc.).
- `VCALL[self.f0.f0x3c]` on an `EcholutionPort` is `Serial.Write`.
