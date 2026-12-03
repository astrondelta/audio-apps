import os, sys, termios, time, select
dev = sys.argv[1]; cmds = sys.argv[2:]
fd = os.open(dev, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
a = termios.tcgetattr(fd)
a[0] = 0; a[1] = 0
a[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
a[3] = 0
a[4] = a[5] = termios.B115200
termios.tcsetattr(fd, termios.TCSANOW, a)
termios.tcflush(fd, termios.TCIOFLUSH)
def rd(t):
    out = b""; end = time.time() + t
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.05)
        if r:
            try: out += os.read(fd, 4096)
            except BlockingIOError: pass
    return out
print("idle:", repr(rd(0.5)))
for c in cmds:
    os.write(fd, b"\r\n" + c.encode() + b"\r\n")
    print(f"{c!r} ->", repr(rd(1.2)))
os.close(fd)
