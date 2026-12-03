import sys,re,struct
binp,disp,stubp,start,end=sys.argv[1:6]
d=open(binp,'rb').read()
def off(va): return va-0x35b000+3514368 if va>=0x35b000 else va-0x1000
stubs={}
for l in open(stubp):
    m=re.match(r'0x([0-9a-f]+)\s+\d+\s+(\S+)',l)
    if m: stubs[int(m.group(1),16)]=m.group(2)
def lit(va):
    if 0x35d120<=va<0x375108 and (va-0x35d120)%24==0:
        p=struct.unpack('<I',d[off(va)+4:off(va)+8])[0]
        n=struct.unpack('<I',d[off(va)+12:off(va)+16])[0]
        if 0x342763<=p<0x35a9b1:
            s=d[off(p)+1:off(p)+1+n]
            return repr(s.decode('latin1'))
    return None
on=False
noise=re.compile(r'(pushl\s+%eax\n\Z_never)|(movl\s+-0x[0-9a-f]+\(%ebp\), %esp$)|RuntimeStackCheck')
for l in open(disp):
    if re.match(r'^[0-9a-f]+ <',l):
        on = start in l
        if on: print(l.rstrip()); 
        continue
    if not on: continue
    l=l.rstrip()
    if noise.search(l): continue
    m=re.search(r'calll\s+0x([0-9a-f]+) <_windowZoomIconSetter',l)
    if m: l=l[:m.start()]+'call '+stubs.get(int(m.group(1),16),'?')
    else:
        l=re.sub(r'calll\s+0x[0-9a-f]+ <_?([^>]*)>',r'call \1',l)
    for m in re.finditer(r'\$0x([0-9a-f]+)',l):
        s=lit(int(m.group(1),16))
        if s: l+='   ; '+s
    l=re.sub(r'\s+## imm = 0x[0-9A-F]+','',l)
    print(l)
