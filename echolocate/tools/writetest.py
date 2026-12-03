import os, sys, termios, time, select, re
fd = os.open(sys.argv[1], os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
a = termios.tcgetattr(fd); a[0]=0; a[1]=0; a[2]=termios.CS8|termios.CREAD|termios.CLOCAL; a[3]=0; a[4]=a[5]=termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, a); termios.tcflush(fd, termios.TCIOFLUSH)
def rd(t):
    out=b""; end=time.time()+t
    while time.time()<end:
        r,_,_=select.select([fd],[],[],0.05)
        if r:
            try: out+=os.read(fd,4096)
            except BlockingIOError: pass
    return out.decode(errors="replace")
def cmd(c, t=0.8): os.write(fd, ("\r\n"+c+"\r\n").encode()); return rd(t)
def rp(n):
    r = cmd(f"RP{n}"); m = re.search(r"\[RP%02d ([0-9A-F]{64})" % n, r)
    return m.group(1) if m else None
rd(0.3)
L = rp(99); print("live      ", L)
b = bytearray.fromhex(L); b[11] = (b[11] + 32) & 255; L2 = b.hex().upper()
print("SP99 reply:", repr(cmd("SP99 " + L2)))
got = rp(99); print("live now  ", got, "OK" if got == L2 else "MISMATCH")
print("SP99 restore reply:", repr(cmd("SP99 " + L)))
got = rp(99); print("restored  ", got, "OK" if got == L else "MISMATCH")
P = rp(59); print("slot59    ", P)
print("SP59 reply:", repr(cmd("SP59 " + P, 1.5)))
got = rp(59); print("slot59 now", got, "OK" if got == P else "MISMATCH")
os.close(fd)
