from pathlib import Path
from PIL import Image
import re, sys

root = Path(__file__).resolve().parents[1]
images = root / 'upstream' / 'images'
output = root / 'include' / 'neuromancer_art.h'
if not images.is_dir():
    raise SystemExit('Missing upstream/images. Run git clone into upstream first.')

preferred = ['awake', 'awake_2', 'happy', 'look_l', 'look_r', 'sleep', 'angry', 'bored', 'sad', 'lonely', 'broken', 'upload', 'upload1', 'upload2', 'ice']
files = {p.stem.lower(): p for p in images.glob('*.png')}
selected = [files[name] for name in preferred if name in files]
if not selected:
    selected = list(sorted(files.values()))[:12]
if not selected:
    raise SystemExit('No PNG artwork found in upstream/images.')

output.parent.mkdir(parents=True, exist_ok=True)
lines = ['#pragma once', '#include <Arduino.h>', '#include <pgmspace.h>', '',
         'struct NeuromancerArt { const char* name; uint16_t w; uint16_t h; const uint8_t* data; };', '']
entries = []
for path in selected:
    img = Image.open(path).convert('RGBA')
    # Keep aspect; cap source resolution at 160 x 160, preserving pixel shapes.
    img.thumbnail((160, 160), Image.Resampling.NEAREST if hasattr(Image, 'Resampling') else Image.NEAREST)
    w, h = img.size
    pixels = list(img.getdata())
    # Most art is black-on-white 1-bit e-ink; invert to illuminate dark strokes.
    values = [((r + g + b) // 3 < 128 and a > 32) for (r,g,b,a) in pixels]
    if sum(values) > len(values) * 0.65:
        values = [not v for v in values]
    data = bytearray((len(values) + 7)//8)
    for i, on in enumerate(values):
        if on: data[i // 8] |= (0x80 >> (i % 8))
    ident = 'art_' + re.sub(r'\W+', '_', path.stem.lower())
    lines.append('static const uint8_t %s[] PROGMEM = {' % ident)
    for j in range(0, len(data), 16):
        lines.append('  ' + ', '.join('0x%02X' % b for b in data[j:j+16]) + ',')
    lines.append('};\n')
    entries.append((path.stem, w, h, ident))
lines.append('static const NeuromancerArt NEURO_ART[] = {')
for name,w,h,ident in entries:
    lines.append('  {"%s", %d, %d, %s},' % (name,w,h,ident))
lines += ['};', 'static constexpr size_t NEURO_ART_COUNT = sizeof(NEURO_ART) / sizeof(NEURO_ART[0]);', '']
output.write_text('\n'.join(lines), encoding='utf-8')
print(f'Imported {len(entries)} portraits into {output}')
for name,w,h,_ in entries: print(f'  {name}: {w}x{h}')
