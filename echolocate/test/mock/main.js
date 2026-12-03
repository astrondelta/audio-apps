const { app, BrowserWindow, session } = require("electron");
const path = require("path");
const SRC = process.argv.find(a => a.startsWith("--src=")).slice(6);
const OUT = process.argv.find(a => a.startsWith("--out=")).slice(6);
const results = [];
const ok = (name, cond, extra) => { results.push(`${cond ? "PASS" : "FAIL"}  ${name}${extra ? "  — " + extra : ""}`); };
setTimeout(() => { console.log(results.join("\n")); console.log("FAIL  harness timeout"); app.exit(2); }, 120000);
let ERRS = [];
process.on("unhandledRejection", e => { console.log(results.join("\n")); console.log("FAIL  harness error: " + (e && e.message) + " | renderer: " + ERRS.join(" | ")); app.exit(3); });
app.whenReady().then(async () => {
  session.defaultSession.on("will-download", (_e, item) => item.setSavePath(path.join(OUT, item.getFilename())));
  const win = new BrowserWindow({ show: false, webPreferences: { contextIsolation: false, sandbox: false, preload: path.join(__dirname, "mockpedal.js") } });
  const errs = [];
  win.webContents.on("console-message", (_e, level, msg) => { if (level >= 2) { errs.push(msg); ERRS.push(msg); } });
  win.webContents.on("dialog", () => {});
  await win.loadFile(path.join(SRC, "index.html"));
  const js = (s) => win.webContents.executeJavaScript(s);
  const wait = (ms) => new Promise(r => setTimeout(r, ms));
  const until = async (expr, ms = 2000) => { const end = Date.now() + ms; while (Date.now() < end) { if (await js(expr)) return true; await wait(50); } return false; };
  await js(`window.confirm=()=>true; localStorage.clear(); true`);

  await js(`usbConnect()`); await wait(600);
  const st = await js(`({info:usb.info, globals:usb.globals, live:usb.live, status:usbStatus.textContent, opened:__pedal&&true})`);
  ok("handshake SI", st.info && st.info.join(" ") === "104 E2TEST0001", JSON.stringify(st.info));
  ok("globals RG", st.globals === "0300000000000000", st.globals);
  ok("live RP99 read", st.live === (await js(`__pedal.live`)), st.live);
  ok("status text", /Echolution/.test(st.status), st.status);
  ok("connect reads all 60 presets", (await js(`lib.slots.filter((s,i)=>s.raw===__pedal.presets[i]).length`))===60);

  // knob bytes -> editor (byte 9..13 of mock live), scale 255
  const kn = await js(`({S:[S.repeats,S.mix,S.speed,S.depth], b:[10,11,12,13].map(i=>hexBytes(usb.live)[i]), t:S.time, want:knobFromMs(usbTempoMs(usb.live))})`);
  ok("knobs from live bytes (TIME from delay ms)", kn.S.every((v, i) => v === Math.round(kn.b[i] * 127 / 255)) && kn.t === kn.want, JSON.stringify(kn));

  // pedal pushes :UP with a changed knob
  await js(`(()=>{ const b=hexBytes(__pedal.live); b[11]=255; __pedal.live=bytesHex(b); usb.lastSent=0; __pedal.push(); })()`); await until(`S.mix===127`);
  ok(":UP updates mix knob", (await js(`S.mix`)) === 127, String(await js(`S.mix`)));
  ok("changed byte flashes", (await js(`document.querySelectorAll('#usbBytes span.chg').length`)) >= 1);

  // multi-taps: pedal -> editor
  await js(`(()=>{ const b=hexBytes(__pedal.live); b[5]=0x94; __pedal.live=bytesHex(b); usb.lastSent=0; __pedal.push(); })()`); await until(`S.tap1==="1/2"`);
  const tp = await js(`({t1:S.tap1,t2:S.tap2, on:[...document.querySelectorAll('.ts')][1].querySelectorAll('.leds .led.on').length})`);
  ok("taps byte 0x94 → 1/2 + PHI", tp.t1==="1/2" && tp.t2==="PHI" && tp.on===2, JSON.stringify(tp));
  // multi-taps: editor -> pedal (click the 3/4 LED with no second tap)
  await js(`S.tap2=null; S.tap1="1"; (()=>{ const leds=[...document.querySelectorAll('.ts')][1].querySelectorAll('.leds .led'); leds[1].click(); })(); true`); await wait(300);
  const b5 = await js(`hexBytes(__pedal.live)[5]`);
  ok("click 3/4 → SP99 with taps byte 0x40", b5===0x40, "0x"+b5.toString(16));
  // 1ST / 2ND selector: add a second tap, then change the first while the second stays
  await js(`(()=>{ const ts=[...document.querySelectorAll('.ts')][1]; const L=ts.querySelectorAll('.leds .led'); const m=ts.querySelectorAll('.tapmode button');
    m[1].click(); L[4].click(); m[0].click(); L[3].click(); })(); true`); await wait(300);
  const t12 = await js(`({t1:S.tap1,t2:S.tap2,b5:hexBytes(__pedal.live)[5]})`);
  ok("2ND → PHI, then 1ST → 1/2 keeps PHI (byte 0x94)", t12.t1==="1/2"&&t12.t2==="PHI"&&t12.b5===0x94, JSON.stringify(t12));
  await js(`(()=>{ const ts=[...document.querySelectorAll('.ts')][1]; ts.querySelectorAll('.tapmode button')[0].click(); ts.querySelectorAll('.leds .led')[4].click(); })(); true`); await wait(300);
  const tsw = await js(`({t1:S.tap1,t2:S.tap2})`);
  ok("1ST on the second tap's value swaps them", tsw.t1==="PHI"&&tsw.t2==="1/2", JSON.stringify(tsw));

  // tap tempo from the app -> bytes 25-26 (ms) via SP99
  await js(`settings.noteDiv="1/4"; true`);
  await js(`$("tapBtn").click(); true`); await wait(400); await js(`$("tapBtn").click(); true`); await wait(150);
  const tt = await js(`({ms:usbTempoMs(__pedal.live), toast:$("toast").textContent})`);
  ok("tap tempo writes ms to bytes 25-26", tt.ms>=380 && tt.ms<=460 && /sent to pedal/.test(tt.toast), JSON.stringify(tt));
  // note value: dotted eighth of the tapped beat, then a typed BPM with eighth notes
  await js(`[...$("noteBtns").children].find(b=>b.dataset.n==="1/8.").click(); true`); await wait(150);
  const nv = await js(`({ms:usbTempoMs(__pedal.live), beat:beatMs, t:S.time, k:knobFromMs(usbTempoMs(__pedal.live)), on:$("noteBtns").querySelector(".on").dataset.n})`);
  ok("note value 1/8. → delay = ¾ × tapped beat", Math.abs(nv.ms-Math.round(nv.beat*0.75))<=1 && nv.t===nv.k && nv.on==="1/8.", JSON.stringify(nv));
  await js(`[...$("noteBtns").children].find(b=>b.dataset.n==="1/8").click(); const i=$("bpmIn"); i.value="120"; i.dispatchEvent(new Event("change")); true`); await wait(150);
  const nb = await js(`({ms:usbTempoMs(__pedal.live), label:$("noteMs").textContent})`);
  ok("120 BPM + 1/8 → 250 ms", nb.ms===250 && /250 ms/.test(nb.label), JSON.stringify(nb));
  // SYNC: wheel steps note values; dragging snaps to the nearest one
  await js(`settings.sync=false; $("syncBtn").click(); true`); await wait(100);
  await js(`[...document.querySelectorAll('.knob svg')][1].dispatchEvent(new WheelEvent("wheel",{deltaY:-1,cancelable:true})); true`); await wait(150);
  const sy = await js(`({n:settings.noteDiv, ms:usbTempoMs(__pedal.live), on:$("syncBtn").classList.contains("on")})`);
  ok("SYNC + wheel up from 1/8 → 1/8. = 375 ms", sy.on && sy.n==="1/8." && sy.ms===375, JSON.stringify(sy));
  await js(`timeSync(knobFromMs(480)); true`); await wait(150);
  const sn = await js(`({n:settings.noteDiv, ms:usbTempoMs(__pedal.live)})`);
  ok("SYNC snaps 480 ms → 1/4 = 500 ms", sn.n==="1/4" && sn.ms===500, JSON.stringify(sn));
  await js(`$("syncBtn").click(); true`);
  // turning TIME writes the delay in ms (bytes 25-26), never 0, and leaves byte 10 alone
  const b10 = await js(`hexBytes(__pedal.live)[10]`);
  await js(`[...document.querySelectorAll('.knob svg')][1].dispatchEvent(new WheelEvent("wheel",{deltaY:1,cancelable:true})); true`); await wait(200);
  const tk = await js(`({ms:usbTempoMs(__pedal.live), want:msFromKnob(S.time), b10:hexBytes(__pedal.live)[10], label:[...document.querySelectorAll('.knob .val')][1].textContent})`);
  ok("TIME knob sets delay ms", tk.ms===tk.want && tk.ms>0 && tk.b10===b10 && tk.label===(tk.ms>=1000?(tk.ms/1000).toFixed(2)+" s":tk.ms+" ms"), JSON.stringify(tk));

  // engage over USB: byte 7 bit 3
  const eng0 = await js(`usbEngaged(__pedal.live)`);
  await js(`$("engBtn").click(); true`); await wait(900);
  ok("engage button flips byte 7 bit 3", (await js(`usbEngaged(__pedal.live)`)) === !eng0 && (await js(`engaged`)) === !eng0);
  await js(`__pedal.lockEngage=true; $("engBtn").click(); true`); await wait(1000);
  const lk = await js(`({ped:usbEngaged(__pedal.live), ui:engaged, toast:$("toast").textContent})`);
  ok("pedal ignoring engage → UI reverts + warns", lk.ped === !eng0 && lk.ui === !eng0 && /didn't accept/.test(lk.toast), JSON.stringify(lk));
  await js(`__pedal.lockEngage=false; true`);
  // loading a preset keeps the current engage state; saving always stores engaged
  await js(`$("engBtn").click(); true`); await wait(900);   // now bypassed or engaged = eng0
  const cur = await js(`usbEngaged(__pedal.live)`);
  await js(`loadSlot(2,true); true`); await wait(300);
  ok("loading a slot keeps engage state", (await js(`usbEngaged(__pedal.live)`)) === cur);
  await js(`name="EngSave"; storeTo(8); true`); await wait(600);
  ok("saved preset always has engage bit", await js(`usbEngaged(__pedal.presets[8])`));

  // special functions: byte 8 bits 7-5 (1 reverse, 2 duck); bit 4 (envelope) must survive
  await js(`(()=>{ const b=hexBytes(__pedal.live); b[8]=0x30; __pedal.live=bytesHex(b); usb.lastSent=0; __pedal.push(); })()`); await until(`S.reverse===true`);
  const rv = await js(`({rev:S.reverse, duck:S.duck, lit:[...document.querySelectorAll('.ts')][3].querySelector('.leds .led').classList.contains('on')})`);
  ok("byte 8 = 0x30 → reverse on + LED lit", rv.rev && !rv.duck && rv.lit, JSON.stringify(rv));
  await js(`[...document.querySelectorAll('.ts')][3].querySelector('.leds .led').click(); true`); await wait(300);
  ok("click REVERSE → byte 8 = 0x10 (env bit kept)", (await js(`hexBytes(__pedal.live)[8]`)) === 0x10, "0x"+(await js(`hexBytes(__pedal.live)[8]`)).toString(16));
  await js(`[...document.querySelectorAll('.ts')][3].querySelectorAll('.led')[1].click(); true`); await wait(300);
  ok("click DUCK → byte 8 = 0x50", (await js(`hexBytes(__pedal.live)[8]`)) === 0x50, "0x"+(await js(`hexBytes(__pedal.live)[8]`)).toString(16));

  // filters: byte 6 bits 7-6 type, bit 5 crush, bit 4 sweep, low nibble kept
  await js(`(()=>{ const b=hexBytes(__pedal.live); b[6]=0x93; __pedal.live=bytesHex(b); usb.lastSent=0; __pedal.push(); })()`); await until(`S.filter==="tape"`);
  const fl = await js(`({f:S.filter, sw:S.sweep, cr:S.crush, lit:[...[...document.querySelectorAll('.ts')][0].querySelectorAll('.leds .led.on')].map(e=>e.textContent)})`);
  ok("byte 6 = 0x93 → TAPE + SWEEP lit", fl.f==="tape" && fl.sw && !fl.cr && fl.lit.join()==="TAPE,SWEEP", JSON.stringify(fl));
  await js(`[...document.querySelectorAll('.ts')][0].querySelectorAll('.leds .led')[2].click(); true`); await wait(300);
  ok("click COMB → byte 6 = 0xD3", (await js(`hexBytes(__pedal.live)[6]`)) === 0xD3, "0x"+(await js(`hexBytes(__pedal.live)[6]`)).toString(16));
  await js(`[...document.querySelectorAll('.ts')][0].querySelector('.padrow .led').click(); true`); await wait(300);
  ok("click CRUSH → byte 6 = 0xF3", (await js(`hexBytes(__pedal.live)[6]`)) === 0xF3, "0x"+(await js(`hexBytes(__pedal.live)[6]`)).toString(16));

  // halo: byte 4 bit 6, other bits kept
  await js(`(()=>{ const b=hexBytes(__pedal.live); b[4]=0x40|0x05; __pedal.live=bytesHex(b); usb.lastSent=0; __pedal.push(); })()`); await until(`S.halo===true`);
  ok("byte 4 bit 6 → HALO lit", await js(`S.halo && [...document.querySelectorAll('.ts')][7].querySelector('.padrow .led').classList.contains('on')`));
  await js(`[...document.querySelectorAll('.ts')][7].querySelector('.padrow .led').click(); true`); await wait(300);
  ok("click HALO off → byte 4 = 0x05", (await js(`hexBytes(__pedal.live)[4]`)) === 0x05, "0x"+(await js(`hexBytes(__pedal.live)[4]`)).toString(16));

  // editor knob -> SP99
  await js(`__pedal.written.length=0; S.mix=64; usbStateSoon(); true`); await wait(200);
  const sp = await js(`({w:__pedal.written.slice(), b11:hexBytes(__pedal.live)[11]})`);
  ok("knob edit sends SP99", sp.w.includes(99) && sp.b11 === Math.round(64 * 255 / 127), JSON.stringify(sp));

  // backup all 60
  await js(`usbBackup()`); await wait(3500);
  const bk = await js(`({n:lib.slots.filter(s=>s.raw).length, eq:lib.slots.every((s,i)=>s.raw===__pedal.presets[i])})`);
  ok("backup reads 60 slots", bk.n === 60 && bk.eq, JSON.stringify(bk));
  const fs = require("fs");
  const f = fs.readdirSync(OUT).find(x => x.endsWith(".e2usb.json"));
  ok("backup file downloaded", !!f, f);
  const backup = f && JSON.parse(fs.readFileSync(path.join(OUT, f), "utf8"));
  ok("backup file format", backup && backup.format === "echolocate-usb-backup" && backup.slots.length === 60);

  // save to slot over USB (verified)
  await js(`name="Test Save"; storeTo(5); true`); await wait(600);
  const sv = await js(`({p:__pedal.presets[5], live:usb.live, raw:lib.slots[5].raw, toast:$("toast").textContent})`);
  ok("Save To writes SP05 + verifies", sv.p === sv.raw && sv.p === (await js(`usbWithEngage(usb.live,true)`)) && /verified/.test(sv.toast), sv.toast);

  // with MIDI also connected, a USB save must not replay the MIDI patch; only a Program Change follows
  await js(`window.__midi=[]; out={name:"mock",send:m=>__midi.push(Array.from(m))}; name="Both"; storeTo(6); true`); await wait(1200);
  const both = await js(`({midi:__midi, p:__pedal.presets[6]===lib.slots[6].raw, toast:$("toast").textContent}); `);
  await js(`out=null; true`);
  ok("USB+MIDI save: bytes written + verified", both.p && /verified/.test(both.toast), both.toast);
  ok("USB+MIDI save: only Program Change on MIDI", both.midi.length===1 && (both.midi[0][0]&0xF0)===0xC0 && both.midi[0][1]===5, JSON.stringify(both.midi));

  // restore: scramble pedal, restore backup
  await js(`__pedal.presets=__pedal.presets.map(()=> "00".repeat(32)); true`);
  await js(`usbRestore(${JSON.stringify(backup)})`); await wait(9000);
  const rs = await js(`({eq:__pedal.presets.every((p,i)=>p===${JSON.stringify(backup.slots.map(s => s.raw))}[i]), toast:$("toast").textContent})`);
  ok("restore writes + verifies 60", rs.eq && /all verified/.test(rs.toast), rs.toast);

  // loading a slot with raw auditions it via SP99
  await js(`__pedal.written.length=0; loadSlot(3,true); true`); await wait(200);
  ok("loading slot auditions SP99", (await js(`usbWithEngage(__pedal.live,true)===usbWithEngage(__pedal.presets[3],true)`)), "");

  // clicking a slot with no raw bytes reads it from the pedal, then plays it
  await js(`delete lib.slots[7].raw; __pedal.written.length=0; loadSlot(7,true); true`); await wait(400);
  const c7 = await js(`({live:usbWithEngage(__pedal.live,true)===usbWithEngage(__pedal.presets[7],true), raw:lib.slots[7].raw===__pedal.presets[7], knobs:[S.repeats,S.time,S.mix,S.speed,S.depth].join(), want:(()=>{ const b=hexBytes(__pedal.presets[7]); return [b[10],0,b[11],b[12],b[13]].map((v,i)=>i===1?knobFromMs(usbTempoMs(__pedal.presets[7])):Math.round(v*127/255)).join(); })()})`);
  ok("click un-captured slot → RP then SP99", c7.live && c7.raw, JSON.stringify(c7));
  ok("drawn knobs follow loaded slot", c7.knobs===c7.want, c7.knobs+" vs "+c7.want);

  // fields decoded with the mapper (2026-11-17): pedal → editor
  await js(`(()=>{ const b=hexBytes(__pedal.live); b[2]=0xB0; b[3]=0x40; b[4]=0x20; b[7]=(b[7]&0x0F)|0x50; b[8]=(b[8]&0x0F)|0x10; b[27]=(b[27]&0xF8)|3; b[31]=0x7F; __pedal.live=bytesHex(b); usb.lastSent=0; __pedal.push(); })()`);
  await until(`S.lfo===5`);
  const dc = await js(`({lfo:S.lfo,sync:S.lfoSync,range:S.range,off:S.delayOff,pong:S.pong,io:S.io,dry:S.dryKill,env:S.env,exp:S.exp,t2:S.tap2Vol})`);
  ok("decode LFO/range/pong/io/dry/env/exp/tap2 from bytes", dc.lfo===5&&dc.sync&&dc.range==="long"&&!dc.off&&dc.pong&&dc.io==="listen"&&!dc.dry&&dc.env&&dc.exp==="S"&&dc.t2===64, JSON.stringify(dc));
  // editor → pedal
  await js(`S.lfo=2; S.lfoSync=false; S.range="short"; S.pong=false; S.io="trails"; S.dryKill=false; S.env=false; S.exp="none"; S.tap2Vol=0; usbStateSoon(); true`); await wait(300);
  const ec = await js(`(()=>{ const b=hexBytes(__pedal.live); return {b2:b[2]&0xF0,b3:b[3]&0xE0,b4:b[4]&0x60,b7:b[7]&0xF0,b8:b[8]&0x10,b27:b[27]&7,b31:b[31]}; })()`);
  ok("compose LFO/range/pong/io/dry/env/exp/tap2 into SP99", ec.b2===0x40&&ec.b3===0&&ec.b4===0&&ec.b7===0x30&&ec.b8===0&&ec.b27===5&&ec.b31===0xFF, JSON.stringify(ec));
  await js(`S.delayOff=true; usbStateSoon(); true`); await wait(300);
  ok("delay off → byte 3 = 0x80", ((await js(`hexBytes(__pedal.live)[3]`))&0xE0)===0x80);
  await js(`S.delayOff=false; S.range="med"; usbStateSoon(); true`); await wait(300);

  // cutoffs (bytes 28-30, signed) and tap pitch sizes (byte 9 nibbles), from the mapper sweep
  await js(`(()=>{ const b=hexBytes(__pedal.live); b[28]=0x7F; b[29]=0xD8; b[30]=0xB5; b[9]=0xC3; __pedal.live=bytesHex(b); usb.lastSent=0; __pedal.push(); })()`);
  await until(`S.cutoffLP===44`);
  const cp = await js(`({d:S.cutoffDefault,l:S.cutoffLP,t:S.cutoffTape,p1:S.pitch1,p2:S.pitch2})`);
  ok("decode cutoffs 7F/D8/B5 → 127/44/27 and pitches 0xC3 → 12/3", cp.d===127&&cp.l===44&&cp.t===27&&Math.abs(cp.p1)===12&&Math.abs(cp.p2)===3, JSON.stringify(cp));
  await js(`S.cutoffLP=0; S.cutoffTape=64; S.pitch1=-1; S.pitch2=7; usbStateSoon(); true`); await wait(300);
  const cw = await js(`(()=>{ const b=hexBytes(__pedal.live); return {b28:b[28],b29:b[29],b30:b[30],b9:b[9]}; })()`);
  ok("compose cutoffs + pitches (unchanged byte kept as is)", cw.b28===0x7F&&cw.b29===0x80&&cw.b30===0x00&&cw.b9===0x17, JSON.stringify(cw));
  ok("MIDI tap pitch CC = 15 + semitones", (await js(`[pitchVal(-12),pitchVal(-1),pitchVal(0),pitchVal(1),pitchVal(12)].join()`))==="3,14,15,16,27");
  ok("MIDI cutoff CC stays in 0-63 (pedal wraps above)", (await js(`[cutoffCC(0),cutoffCC(64),cutoffCC(127)].join()`))==="0,32,63");

  // MIDI → USB mapper: a fake MIDI port where CC24 (LFO) sets byte 2 bits 7-5 and byte 30 drifts on its own
  await js(`settings.mapSettle=250; window.__midi=[]; out={name:"mock",send:m=>{ m=Array.from(m); __midi.push(m);
      if((m[0]&0xF0)===0xB0&&m[1]===24&&m[2]>=3){ const b=hexBytes(__pedal.live); b[2]=((m[2]-3)<<5)|(b[2]&31); __pedal.live=bytesHex(b); } }};
    window.__drift=setInterval(()=>{ const b=hexBytes(__pedal.live); b[30]=(b[30]+1)&255; __pedal.live=bytesHex(b); },100);
    window.__liveBefore=__pedal.live; mapRun(); true`);
  await until(`!map.running && map.result && map.result.probes.length>0`, 45000);
  await js(`clearInterval(__drift); out=null; true`);
  const mp = await js(`(()=>{ const r=map.result, lfo=r.probes.filter(p=>p.group==="lfo");
    return { n:r.probes.length, want:MAP_PROBES.length, noise:r.noise,
      lfoOk:lfo.every(p=>{ const c=p.changed.filter(x=>!x.noisy); const want=(p.value-3)<<5;
        return (hexBytes(p.after)[2]&0xE0)===want && c.every(x=>x.byte===2); }),
      othersQuiet:r.probes.filter(p=>p.group!=="lfo").every(p=>p.changed.every(x=>x.noisy)),
      back:(()=>{ const a=hexBytes(__pedal.live), b=hexBytes(__liveBefore); return a.every((v,i)=>i===30||v===b[i]); })(),
      mapping:!!usb.mapping, save:!$("mapSave").disabled, text:$("mapOut").textContent.split("\\n").slice(-2)[0] }; })()`);
  ok("mapper runs every probe", mp.n===mp.want, mp.n+"/"+mp.want);
  ok("mapper flags a self-changing byte as noise", mp.noise.includes(30), JSON.stringify(mp.noise));
  ok("mapper finds LFO in byte 2 bits 7-5", mp.lfoOk && mp.othersQuiet);
  ok("mapper restores the live sound and finishes cleanly", mp.back && !mp.mapping && mp.save && /Done/.test(mp.text), JSON.stringify(mp));

  // polling keeps working quietly
  await js(`usb.lastUp=0; usb.lastSent=0; __pedal.rx.length=0; true`); await wait(1500);
  ok("poll RP99 when quiet", (await js(`__pedal.rx.filter(l=>l==="RP99").length`)) >= 1);

  await js(`usbDisconnect()`); await wait(200);
  ok("disconnect", (await js(`usb.port===null && $("usbBtn").textContent==="Connect USB"`)));
  ok("no console errors", errs.length === 0, errs.join(" | "));
  console.log(results.join("\n"));
  app.exit(results.some(r => r.startsWith("FAIL")) ? 1 : 0);
});
