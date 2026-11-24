#!/usr/bin/env python3
"""Import original 88x92 1-bit intrusion images and dialogue from upstream Git checkout.
Never resizes the artwork. The user must have obtained the original project.
"""
from pathlib import Path
import ast, re, sys
from PIL import Image
project=Path(__file__).resolve().parents[1]
upstream=Path(sys.argv[1]) if len(sys.argv)>1 else project/'upstream'
upstream=upstream.resolve()
py=upstream/'neuromancer.py'
imgroot=upstream/'images'/'intrusions'
if not py.is_file() or not imgroot.is_dir():
    raise SystemExit('Original Neuromancer source missing. Supply path to upstream checkout.\nExample: python tools/import_intrusions.py upstream')
cls=next(n for n in ast.parse(py.read_text(encoding='utf-8')).body if isinstance(n,ast.ClassDef) and n.name=='Neuromancer')
cast=next(ast.literal_eval(n.value) for n in cls.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id=='CAST' for t in n.targets))
files=[]
for who, spec in cast.items():
    base=spec['image']
    names=[base]+[f'{base}_{i}' for i in range(2,10) if (imgroot/f'{base}_{i}.png').exists()]
    for name in names:
        path=imgroot/f'{name}.png'
        if not path.exists(): raise SystemExit('Missing source art: '+str(path))
        im=Image.open(path).convert('L')
        w,h=im.size
        if (w,h)!=(88,92): raise SystemExit(f'Unexpected {name}: {w}x{h} instead of 88x92')
        px=[v<128 for v in im.getdata()]
        if sum(px)>len(px)*.65: px=[not p for p in px]
        data=bytearray((len(px)+7)//8)
        for i,bit in enumerate(px):
            if bit: data[i//8]|=0x80>>(i%8)
        files.append((who,name,bytes(data),w,h))

def escaped(s):
    return '"'+s.replace('\\','\\\\').replace('"','\\"').replace('\n',' ')+'"'
lines=['#pragma once','#include <Arduino.h>','#include <pgmspace.h>',
       'struct FGIntrusionPortrait { const char* who; const char* variant; uint8_t w; uint8_t h; const uint8_t* bits; };',
       'struct FGIntrusionLine { const char* who; const char* text; };']
for who,name,data,w,h in files:
    ident='fg_pic_'+re.sub(r'\W','_',name)
    lines.append(f'static const uint8_t {ident}[] PROGMEM = {{')
    for i in range(0,len(data),20): lines.append('  '+', '.join(f'0x{b:02x}' for b in data[i:i+20])+',')
    lines.append('};')
lines.append('static const FGIntrusionPortrait FG_INTRUSION_PORTRAITS[] = {')
for who,name,data,w,h in files:
    lines.append(f'  {{{escaped(who)}, {escaped(name)}, {w}, {h}, fg_pic_{name}}},')
lines.append('};')
lines.append('static constexpr size_t FG_INTRUSION_PORTRAITS_COUNT = sizeof(FG_INTRUSION_PORTRAITS)/sizeof(FG_INTRUSION_PORTRAITS[0]);')
lines.append('static const FGIntrusionLine FG_INTRUSION_LINES[] = {')
for who,spec in cast.items():
    for text in spec['lines']: lines.append(f'  {{{escaped(who)}, {escaped(text)}}},')
lines.append('};')
lines.append('static constexpr size_t FG_INTRUSION_LINES_COUNT = sizeof(FG_INTRUSION_LINES)/sizeof(FG_INTRUSION_LINES[0]);')
out=project/'include'/'neuromancer_intrusions.h'
out.parent.mkdir(parents=True,exist_ok=True)
out.write_text('\n'.join(lines)+'\n',encoding='utf-8')
print(f'[ART] Imported {len(files)} exact-size portraits and {sum(len(v["lines"]) for v in cast.values())} dialogue lines: {out}')
