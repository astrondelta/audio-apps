import sys,re
name=None;typ=None;out=[]
for l in sys.stdin:
    m=re.search(r"movl\s+\$0x[0-9a-f]+, %e[ds]x\s+; '([a-zA-Z_][\w.]*)'",l)
    if m: name=m.group(1); typ=None; continue
    m=re.search(r"movl\s+\$0x[0-9a-f]+, %eax\s+; '([a-z0-9A-Z<>]+)'",l)
    if m and name: typ=m.group(1); continue
    m=re.search(r"movl\s+\$0x([0-9a-f]+), %eax$",l)
    if m and name and typ:
        print('0x%02x  %-4s %s'%(int(m.group(1),16),typ,name)); name=None; typ=None
