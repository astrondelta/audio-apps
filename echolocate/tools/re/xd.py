#!/usr/bin/env python3
# Tiny pseudo-decompiler for Xojo i386 codegen. Usage: xd.py BIN DIS STUBS FUNCNAME_SUBSTR
import sys, re, struct
binp, disp, stubp, want = sys.argv[1:5]
d = open(binp, 'rb').read()
def off(va): return va - 0x35b000 + 3514368 if va >= 0x35b000 else va - 0x1000
stubs = {}
for l in open(stubp):
    m = re.match(r'0x([0-9a-f]+)\s+\d+\s+(\S+)', l)
    if m: stubs[int(m.group(1), 16)] = m.group(2)

def lit(va):
    if 0x35d120 <= va < 0x375108 and (va - 0x35d120) % 24 == 0:
        p = struct.unpack('<I', d[off(va)+4:off(va)+8])[0]
        n = struct.unpack('<I', d[off(va)+12:off(va)+16])[0]
        if 0x342763 <= p < 0x35a9b1:
            return repr(d[off(p)+1:off(p)+1+n].decode('latin1'))
    return None

STUB_ARITY = {'_RuntimeAddString': 2, '_RuntimeStringCompare': 2, '_RuntimeLockObject': 1, '_RuntimeUnlockObject': 1,
    '_RuntimeLockString': 1, '_RuntimeUnlockString': 1, '_StringToVariant': 1, '_RuntimeNewObject': 1,
    '_CreateArray': 3, '_RuntimeStackCheck': 0, '_RaiseNilObjectException': 0, '_RuntimeBackgroundTask': 0,
    '_RuntimeReraiseException': 1, '_VariantToInt32': 1, '_VariantToString': 1, '_Int32ToVariant': 1,
    '_RuntimeObjectIsa': 2, '_RuntimeRaiseException': 1, '_StringCompareBinary': 2,
    '_RuntimeArrayGetValue': 2, '_RuntimeDirectRead': 2}
SKIP = re.compile(r'RuntimeLock|RuntimeUnlock|RaiseNil|StackCheck|BackgroundTask')

def arity_from_name(name):
    # Name%ret%args ; args: i4,i8,u1,s,b,f8,v,o<X>,A1x,p
    parts = name.split('%')
    if len(parts) < 3: return None
    a = parts[2]; n = 0; i = 0
    while i < len(a):
        if a[i] == 'o' and i+1 < len(a) and a[i+1] == '<':
            depth = 0
            while i < len(a):
                if a[i] == '<': depth += 1
                elif a[i] == '>':
                    depth -= 1
                    if depth == 0: i += 1; break
                i += 1
            n += 1; continue
        if a[i] == 'A':  # A1<type>
            i += 2
            if i < len(a) and a[i] == 'o':
                continue  # object array, parsed next loop as o<..>, counted there
            i += 1 if a[i:i+1] in ('s', 'b', 'v', 'p') else 2
            n += 1; continue
        if a[i] in 'sbvp': i += 1; n += 1; continue
        if a[i] in 'iuf': i += 2; n += 1; continue
        i += 1
    return n

regs = {}; slots = {}; pushes = []; on = False
def val(op):
    op = op.strip()
    m = re.match(r'\$(-?0x[0-9a-f]+)$', op)
    if m:
        v = int(m.group(1), 16); s = lit(v)
        return s if s else (str(v) if v < 0x10000 else hex(v))
    m = re.match(r'(-?0x[0-9a-f]+)\(%ebp\)$', op)
    if m:
        k = int(m.group(1), 16)
        if k == 8: return 'self'
        if k == 12: return 'arg1'
        if k == 16: return 'arg2'
        if k == 20: return 'arg3'
        return slots.get(k, 'v%x' % (-k))
    m = re.match(r'(-?0x[0-9a-f]+)?\((%e[a-z]{2})\)$', op)
    if m and regs.get(m.group(2)[1:]) == 'EBP':
        k = int(m.group(1) or '0', 16)
        return {8: 'self', 12: 'arg1', 16: 'arg2', 20: 'arg3', 24: 'arg4'}.get(k, 'ebp%+d' % k)
    if m:
        r = m.group(2)[1:]
        return '%s.f%s' % (regs.get(r, r), m.group(1) or '0')
    if False:
        return '%s.f%s' % (regs.get(m.group(2), m.group(2)), m.group(1) or '0')
    m = re.match(r'%(e[a-z]{2}|[a-d]l)$', op)
    if m:
        r = m.group(1); r = 'e%sx' % r[0] if r.endswith('l') else r
        return regs.get(r, r)
    return op

def short(e, n=200):
    return e if len(e) <= n else e[:n] + '…'

for line in open(disp):
    if re.match(r'^[0-9a-f]+ <', line):
        on = want in line
        if on: print('\n####', line.strip()); regs = {}; slots = {}; pushes = []
        continue
    if not on: continue
    m = re.match(r'\s*([0-9a-f]+):\s+(\S+)\s*(.*)$', line.rstrip())
    if not m: continue
    addr, op, args = m.groups()
    args = re.sub(r'\s+## .*', '', args)
    if op == 'pushl':
        pushes.append(('PAD' if args.strip()=='%eax' else '') + val(args)); continue
    if op == 'calll':
        mm = re.match(r'0x([0-9a-f]+) <_?([^>]*)>', args)
        if mm:
            tgt = int(mm.group(1), 16)
            name = stubs.get(tgt) if 'windowZoomIconSetter' in mm.group(2) else mm.group(2)
            name = name or mm.group(2)
            n = STUB_ARITY.get(name)
            if n is None: n = arity_from_name(name)
        else:
            name = 'VCALL[%s]' % val(args.lstrip('*')); n = None
        if n is None:
            # heuristic: drop leading eax padding
            k = 0
            while k < len(pushes)-1 and pushes[k].startswith('PAD'): k += 1
            n = len(pushes) - k
        a = [x[3:] if x.startswith('PAD') else x for x in reversed(pushes[-n:])] if n else []
        pushes = []
        expr = '%s(%s)' % (name.split('%')[0], ', '.join(a))
        if not SKIP.search(name):
            print('  %s  %s' % (addr, short(expr)))
        regs['eax'] = '<%s>' % short(expr, 4000)
        continue
    if op == 'movl':
        src, dst = [x.strip() for x in args.split(',', 1)] if ',' in args and not args.startswith('(') else (None, None)
        if src is None:
            mm = re.match(r'(.*\)),\s*(%\w+)$', args) or re.match(r'(%\w+),\s*(.*)$', args)
            if not mm: continue
            src, dst = mm.groups()
        mm = re.match(r'(-?0x[0-9a-f]+)\(%ebp\)$', dst)
        if mm:
            slots[int(mm.group(1), 16)] = val(src); continue
        mm = re.match(r'%(e[a-z]{2})$', dst)
        if mm:
            regs[mm.group(1)] = 'EBP' if src == '%ebp' else val(src); continue
        if re.match(r'(-?0x[0-9a-f]+)?\(%e[a-z]{2}\)$', dst):
            print('  %s  STORE %s = %s' % (addr, val(dst), short(val(src), 4000)))
        continue
    if op == 'movb':
        mm = re.match(r'(.*),\s*(.*)$', args)
        if mm and '(%ebp)' in mm.group(2):
            slots[int(re.match(r'(-?0x[0-9a-f]+)', mm.group(2)).group(1), 16)] = val(mm.group(1))
        elif mm and re.match(r'%[a-d]l$', mm.group(2)):
            r = 'e%sx' % mm.group(2)[1]; regs[r] = val(mm.group(1))
        continue
    if op == 'xorl':
        a1, a2 = [x.strip() for x in args.split(',')]
        if a1 == a2: regs[a1[1:]] = '0'
        continue
    if op in ('addl', 'subl', 'imull', 'andl', 'orl', 'shll', 'sarl', 'shrl', 'leal', 'movsbl', 'movzbl', 'movswl', 'movzwl', 'cltd', 'idivl', 'negl', 'incl', 'decl', 'notl'):
        mm = re.match(r'(.*),\s*%(e[a-z]{2})$', args)
        if mm:
            r = mm.group(2); sym = {'addl': '+', 'subl': '-', 'imull': '*', 'andl': '&', 'orl': '|', 'shll': '<<', 'sarl': '>>', 'shrl': '>>>'}.get(op)
            if sym: regs[r] = '(%s %s %s)' % (regs.get(r, r), sym, val(mm.group(1)))
            elif op.startswith('mov'): regs[r] = val(mm.group(1))
            elif op == 'leal': regs[r] = '&' + mm.group(1)
        if op == 'idivl': regs['eax'] = '(%s / %s)' % (regs.get('eax'), val(args)); regs['edx'] = '(%s mod %s)' % (regs.get('eax'), val(args))
        continue
    if op in ('cmpl', 'cmpb', 'testl'):
        a1, a2 = [x.strip() for x in args.split(',', 1)]
        print('  %s  CMP %s , %s' % (addr, short(val(a2), 100), val(a1)))
        continue
    if op.startswith('j') or op.startswith('set'):
        mm = re.search(r'\+0x([0-9a-f]+)>', args)
        tgt = re.match(r'0x([0-9a-f]+)', args)
        if op.startswith('j'):
            print('  %s  %s %s' % (addr, op, tgt.group(1) if tgt else args))
        continue
    if op == 'retl':
        print('  %s  RET' % addr)
