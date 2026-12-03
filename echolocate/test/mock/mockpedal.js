// Mock Echolution 2 on a fake Web Serial port, speaking the protocol from docs/usb-protocol.md.
(() => {
  const hx = (n) => n.toString(16).toUpperCase().padStart(2, "0");
  const mk = (n) => Array.from({ length: 32 }, (_, i) => hx((n * 7 + i * 13) & 255)).join("");
  const pedal = { presets: Array.from({ length: 60 }, (_, n) => mk(n)), live: mk(77), written: [], rx: [] };
  window.__pedal = pedal;
  let ctrl;
  const enc = new TextEncoder(), dec = new TextDecoder();
  const send = (s) => ctrl && ctrl.enqueue(enc.encode(s));
  pedal.push = () => send(`:UP ${pedal.live} 00 1 00384 00355]\r\n\r\n`);
  let buf = "";
  function handle(line) {
    pedal.rx.push(line);
    let m;
    if (line === "SI") send("[SI 104 E2TEST0001]\r\n");
    else if (line === "RG") send("[RG 0300000000000000]\r\n");
    else if ((m = /^RP(\d+)$/.exec(line))) {
      const n = +m[1];
      // split a reply across two chunks to exercise line buffering
      const r = `[RP${String(n).padStart(2, "0")} ${n === 99 ? pedal.live : pedal.presets[n]}]\r\n`;
      send(r.slice(0, 10)); setTimeout(() => send(r.slice(10)), 5);
    } else if ((m = /^SP(\d\d) ([0-9A-F]{64})$/.exec(line))) {
      const n = +m[1]; pedal.written.push(n);
      let v = m[2];
      if (n === 99 && pedal.lockEngage) { // simulate firmware that ignores the engage bit over USB
        const b = v.match(/../g); const old = parseInt(pedal.live.substr(14, 2), 16);
        b[7] = hx((parseInt(b[7], 16) & ~8) | (old & 8)); v = b.join("");
      }
      if (n === 99) pedal.live = v; else pedal.presets[n] = v;
    }
  }
  const port = {
    readable: null, writable: null, opened: null,
    async open(opts) {
      this.opened = opts;
      this.readable = new ReadableStream({ start(c) { ctrl = c; } });
      this.writable = new WritableStream({ write(chunk) {
        buf += dec.decode(chunk);
        let i; while ((i = buf.search(/[\r\n]/)) >= 0) { const l = buf.slice(0, i).trim(); buf = buf.slice(i + 1); if (l) handle(l); }
      } });
    },
    async setSignals() {},
    async close() { try { ctrl.close(); } catch {} },
  };
  Object.defineProperty(navigator, "serial", { value: { requestPort: async () => port, getPorts: async () => [port] } });
})();
