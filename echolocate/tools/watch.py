# Read-only: print byte changes in the live buffer (RP99 polls + :UP pushes) for N seconds.
import os, sys, termios, time, select, re
dev, secs = sys.argv[1], float(sys.argv[2]); idx = [int(x) for x in sys.argv[3].split(",")]
fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
a = termios.tcgetattr(fd); a[0]=0; a[1]=0; a[2]=termios.CS8|termios.CREAD|termios.CLOCAL; a[3]=0; a[4]=a[5]=termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, a); termios.tcflush(fd, termios.TCIOFLUSH)
TYPES = ["none","LP","TAPE","COMB"]
T = ["?","1","3/4","2/3","1/2","PHI","?","?"]
def dec6(v): return f"{TYPES[v>>6]}{' +crush' if v&32 else ''}{' +sweep' if v&16 else ''}"
last = None; buf = ""; end = time.time() + secs; nextpoll = 0
while time.time() < end:
    if time.time() > nextpoll: os.write(fd, b"RP99\r\n"); nextpoll = time.time() + 0.3
    r,_,_ = select.select([fd],[],[],0.05)
    if r:
        try: buf += os.read(fd, 4096).decode(errors="replace")
        except BlockingIOError: pass
    ms = list(re.finditer(r"(?:RP99 |:UP )([0-9A-F]{64})", buf))
    if ms: buf = buf[ms[-1].end():]   # only look at each reply once
    for m in ms:
        b = bytes.fromhex(m.group(1)); cur = tuple(b[i] for i in idx)
        if cur != last:
            print(f"{time.strftime('%H:%M:%S')}  " + "  ".join(f"b{i}={b[i]:02X} {b[i]:08b}" for i in idx) + (f"   [{dec6(b[6])}]" if 6 in idx else "") + (f"   [taps {T[b[5]>>5]}{'+'+T[(b[5]>>2)&7] if (b[5]>>2)&7 else ''}]" if 5 in idx else "") + (f"   [tempo {b[25]<<8|b[26]} ms]" if 25 in idx else ""), flush=True)
            last = cur
    buf = buf[-200:]
os.close(fd)
