#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
"""Hold every object dump.c wrote against what qpdf reads from the same file.

A file is intact when qpdf reads it without a warning.  Every intact file must
have loaded without repairing anything, and every object must be equal.  Two differences are expected and
counted: qpdf leaves out a dictionary key whose value refers to null or to
nothing, which the comparison does too; and it lists a cross-reference stream
that has no entry for itself, which by 7.5.8.3 it should have.

A file that is not intact is counted, by how far the two readers agree on it;
nothing there fails the run, since each repairs by guessing.  Run it where qpdf is, from the
library's directory:  compare.py [--self-test] [--damaged] DUMP-DIRECTORY
"""
import base64, concurrent.futures, json, os, pathlib, re, subprocess, sys, tempfile
PDFDOC = dict(zip(range(0x18,0x20),'\u02d8\u02c7\u02c6\u02d9\u02dd\u02db\u02da\u02dc'))
PDFDOC.update(zip(range(0x80,0xA1),'\u2022\u2020\u2021\u2026\u2014\u2013\u0192\u2044\u2039\u203a\u2212\u2030\u201e\u201c\u201d\u2018\u2019\u201a\u2122\ufb01\ufb02\u0141\u0152\u0160\u0178\u017d\u0131\u0142\u0153\u0161\u017e\ufffd\u20ac'))
def texts(b):
    if b[:2]==b'\xfe\xff': yield b[2:].decode('utf-16-be','replace')
    if b[:2]==b'\xff\xfe': yield b[2:].decode('utf-16-le','replace')
    if b[:3]==b'\xef\xbb\xbf': yield b[3:].decode('utf-8','replace')
    yield ''.join(PDFDOC.get(c,chr(c)) for c in b)
def qname(s):
    if s.startswith('n:'): 
        return re.sub(rb'#([0-9a-fA-F]{2})',lambda m:bytes([int(m[1],16)]),s[3:].encode('utf-8','surrogatepass'))
    return s[1:].encode('utf-8','surrogatepass')
def same(o,q):
    """ours (tagged) against qpdf's JSON value; None when equal, else why."""
    if o is None: return None if q is None else 'null vs %.60r'%(q,)
    if isinstance(o,bool): return None if q is o else 'bool'
    if isinstance(o,int): return None if type(q) in (int,float) and q==o else 'int %r vs %.60r'%(o,q)
    if isinstance(o,list):
        if not isinstance(q,list) or len(q)!=len(o): return 'array length'
        for a,b in zip(o,q):
            w=same(a,b)
            if w: return w
        return None
    if 'r' in o: return None if type(q) in (int,float) and abs(float(o['r'])-q)<=1e-9*max(1,abs(q)) else 'real %s vs %.60r'%(o['r'],q)
    if 's' in o:
        b=bytes.fromhex(o['s'])
        if not isinstance(q,str): return 'string vs %.60r'%(q,)
        if q.startswith('b:'): return None if bytes.fromhex(q[2:])==b else 'binary string'
        if q.startswith('u:'): return None if q[2:] in list(texts(b)) else 'text string %r vs %.60r'%(b[:30],q)
        return 'string vs %.60r'%(q,)
    if 'N' in o:
        b=bytes.fromhex(o['N'])
        return None if isinstance(q,str) and q[:1] in '/n' and qname(q)==b else 'name %r vs %.60r'%(b,q)
    if 'R' in o: return None if q==o['R']+' R' else 'ref %s vs %.60r'%(o['R'],q)
    if 'D' in o:
        if not isinstance(q,dict): return 'dict vs %.60r'%(q,)
        mine={bytes.fromhex(k):v for k,v in o['D']}
        mine={k:v for k,v in mine.items() if v is not None}
        theirs={qname(k):v for k,v in q.items() if v is not None}
        if set(mine)!=set(theirs): return 'keys %r'%(sorted(set(mine)^set(theirs))[:4],)
        for k in mine:
            w=same(mine[k],theirs[k])
            if w: return '/%s: %s'%(k.decode('latin-1'),w)
        return None
    return 'unknown'
def alike(ours,theirs,intact):
    """Data equal; or, with a guessed end, theirs keeping the end of line."""
    return ours==theirs or not intact and theirs in (ours+b'\n',ours+b'\r\n',ours+b'\r')
def one(path):
    lines=path.read_text().split('\n'); src=lines[0]
    r=subprocess.run(['qpdf','--json-output=2','--json-stream-data=inline','--decode-level=none',src],capture_output=True,timeout=300)
    intact = r.returncode==0
    out={'path':path,'src':src,'intact':intact,'load':None,'bad':[]}
    if lines[1].startswith('L '): out['load']=lines[1][2:]; out['qerr']=r.stderr[:200]; return out
    encrypted=lines[1]=='E 1'
    try: q=json.loads(r.stdout)['qpdf'][1]
    except Exception:
        out['silent']=True; out['bad']=[('qpdf','no output')] if intact else []; return out
    seen=set()
    if intact and lines[-2:]==['P 1','']: out['bad'].append(('repaired','an intact file'))
    # qpdf writes null for a reference to nothing, and leaves such a key out.
    there={tuple(l.split(' ',3)[1:3]) for l in lines[2:] if l.startswith(('X ','O '))}
    nulls={tuple(l.split(' ',3)[1:3]) for l in lines[2:] if l.startswith('O ') and l.split(' ',3)[3]=='null'}
    def prune(v):
        if isinstance(v,list): return [prune(x) for x in v]
        if isinstance(v,dict):
            if 'R' in v: return v if tuple(v['R'].split()) in there else None
            if 'D' in v: return {'D':[[k,prune(x)] for k,x in v['D'] if not (isinstance(x,dict) and 'R' in x and tuple(x['R'].split()) in nulls)]}
            if 'S' in v: return {'S':prune(v['S']),'data':v['data']}
        return v
    for l in lines[2:]:
        if l.startswith('X '):
            _,n,g,why=l.split(' ',3); seen.add(f'obj:{n} {g} R')
            if not (encrypted and 'encrypted' in why): out['bad'].append(('unreadable',f'{n}: {why}'))
        elif l.startswith('O '):
            _,n,g,v=l.split(' ',3); key=f'obj:{n} {g} R'; o=prune(json.loads(v)); seen.add(key)
            if key not in q:
                if o is not None: out['bad'].append(('ours only',f'{n}: {v[:80]}'))
                continue
            e=q[key]
            if isinstance(o,dict) and 'S' in o:
                s=e.get('stream')
                if not s: out['bad'].append(('differs',f'{n}: stream vs not')); continue
                mine=dict(o['S']); mine['D']=[kv for kv in mine['D'] if bytes.fromhex(kv[0])!=b'Length']
                theirs={k:v for k,v in s['dict'].items() if k!='/Length'}
                if encrypted: continue
                w=same(mine,theirs)
                if w: out['bad'].append(('differs',f'{n}: {w}'))
                elif not alike(bytes.fromhex(o['data']),base64.b64decode(s.get('data','')),intact): out['bad'].append(('data',f'{n}: {len(o["data"])//2} vs {len(base64.b64decode(s.get("data","")))}'))
            else:
                if encrypted: continue
                w=same(o,e.get('value')) if 'value' in e else 'stream vs not'
                if w: out['bad'].append(('differs',f'{n}: {w}'))
    for k,e in q.items():
        if k.startswith('obj:') and k not in seen and e.get('value',1) is not None: out['bad'].append(('an xref stream with no entry' if e.get('stream',{}).get('dict',{}).get('/Type')=='/XRef' else 'qpdf only',k))
    return out
EXPECTED = 'an xref stream with no entry'

def failures(results):
    intact = [r for r in results if r['intact']]
    bad = [(r['src'], 'refused: ' + r['load']) for r in intact if r['load']]
    bad += [(r['src'], '%s: %s' % kv) for r in intact for kv in r['bad'] if kv[0] != EXPECTED]
    if not intact:
        bad.append(('-', 'no intact file: nothing was compared'))
    return bad

def altered(directory, results):
    """The control: change one value of one intact file and compare again."""
    for r in results:
        path = r['path']
        lines = path.read_text().split('\n')
        if not r['intact'] or r['load'] or r['bad'] or lines[1] != 'E 0':
            continue
        for i, line in enumerate(lines):
            if line.startswith('O ') and '"D":[[' in line:
                with tempfile.TemporaryDirectory() as work:
                    lines[i] = line.replace('"D":[[', '"D":[["5a",1],[', 1)
                    copy = pathlib.Path(work) / path.name
                    copy.write_text('\n'.join(lines))
                    return bool(failures([one(copy)]))
    return False

def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    if len(args) != 1:
        sys.exit('usage: compare.py [--self-test] DUMP-DIRECTORY')
    paths = sorted(pathlib.Path(args[0]).glob('*.graph'))
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as ex:
        results = list(ex.map(one, paths))
    intact = [r for r in results if r['intact']]
    print('files %d, intact per qpdf %d' % (len(results), len(intact)))
    print('intact and equal: %d' % sum(1 for r in intact if not r['load'] and not r['bad']))
    print('intact with no entry for an xref stream: %d' % sum(
        1 for r in intact if r['bad'] and all(k == EXPECTED for k, _ in r['bad'])))
    damaged = [r for r in results if not r['intact']]
    read = [r for r in damaged if not r['load'] and not r.get('silent')]
    print('not intact: %d loaded, %d refused' % (
        sum(1 for r in damaged if not r['load']),
        sum(1 for r in damaged if r['load'])))
    print('  both read it: %d equal, %d only in objects qpdf alone lists, %d otherwise' % (
        sum(1 for r in read if all(k == EXPECTED for k, _ in r['bad'])),
        sum(1 for r in read if any(k == 'qpdf only' for k, _ in r['bad'])
            and all(k in (EXPECTED, 'qpdf only') for k, _ in r['bad'])),
        sum(1 for r in read if any(k not in (EXPECTED, 'qpdf only') for k, _ in r['bad']))))
    print('  qpdf alone read it: %d; we alone: %d' % (
        sum(1 for r in damaged if r['load'] and not r.get('silent')),
        sum(1 for r in damaged if not r['load'] and r.get('silent'))))
    if '--damaged' in sys.argv:
        for r in damaged:
            if r['load']:
                print('D refused%s\t%s\t%s' % (' (qpdf too)' if r.get('silent') else '', r['load'], r['src']))
            for kind, what in r['bad'][:3]:
                if kind != EXPECTED:
                    print('D %s\t%s\t%s' % (kind, what[:150], r['src']))
    bad = failures(results)
    for src, why in bad[:30]:
        print('graphs: %s: %s' % (src, why[:200]), file=sys.stderr)
    if bad:
        sys.exit('graphs: %d failures' % len(bad))
    if '--self-test' in sys.argv:
        if not altered(args[0], results):
            sys.exit('graphs: an altered value went unnoticed')
        print('control: an altered value is reported')

if __name__ == '__main__':
    main()
