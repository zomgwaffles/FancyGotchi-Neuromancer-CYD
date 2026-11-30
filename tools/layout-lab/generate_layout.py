"""Build-time layout JSON -> typed C++ constants."""
import json
import re
from pathlib import Path

PAGES = ["RUN", "OVERALL", "HANDSHAKES", "GPS", "RADIO", "STORAGE", "AP_INTEL", "MODS_RADIO", "MODS_CAPTURE", "MODS_DISPLAY", "MODS_WEB", "MODS_DECK"]
def color(v):
    if not isinstance(v, str) or not re.fullmatch(r"#[0-9a-fA-F]{6}", v):
        raise ValueError("Invalid RGB color: " + str(v))
    n = int(v[1:], 16)
    return ((n >> 8) & 0xf800) | ((n >> 5) & 0x07e0) | ((n >> 3) & 0x001f)

def ident(s):
    if not isinstance(s, str) or not re.fullmatch(r"[a-zA-Z0-9_.]+", s):
        raise ValueError("Invalid layout ID: " + str(s))
    return s.replace(".", "_")

# The source art pack is losslessly compressed only for repository transport.
# Firmware uses native flash-resident one-bit images, without runtime decoding.
# Cigarette is authored once into each native bitmap, never spawned by a
# runtime animation. Only ember/smoke above the fixed tip can animate.
# anchor x/y, tip x/y, state: 0 absent, 1 unlit, 2 lit, 3 clenched,
# 4 angry/hot, 5 damaged. Coordinates are native to each distinct portrait.
CASE_PROPS = {
    "awake": (47,56,30,64,2), "grit": (40,55,24,59,3),
    "happy": (39,53,21,59,2), "angry": (44,63,25,66,4),
    "look_l": (30,53,12,57,2), "look_r": (75,52,94,57,2),
    "bored": (50,57,68,63,1), "sad": (45,64,25,66,1),
    "lonely": (37,41,18,47,2), "curious": (49,60,30,65,2),
    "excited": (39,53,20,59,2), "broken": (45,58,28,68,5),
    "ice": (46,52,28,57,1), "awake_2": (63,50,81,58,2),
    "sleep": (0,0,0,0,0), "upload": (0,0,0,0,0),
}

def case_prop_bitmap(name, bits):
    buf = bytearray(bits)
    def put(x,y,on):
        if 0 <= x < 103 and 0 <= y < 96:
            p=y*103+x
            if on: buf[p>>3] |= 0x80>>(p&7)
            else: buf[p>>3] &= ~(0x80>>(p&7))
    # Remove the old floating smoke in lonely and the alternate smoking pose;
    # preserve all hair, headset and cigarette strokes.
    if name in ("lonely","awake_2"):
        x0,y0,x1,y1 = (5,15,20,50) if name=="lonely" else (83,7,99,55)
        for y in range(y0,y1+1):
            for x in range(x0,x1+1): put(x,y,False)
    ax,ay,tx,ty,state=CASE_PROPS[name]
    if not state or name=="awake_2":
        return bytes(buf)
    points=[(ax,ay),(tx,ty)] if state!=5 else [(ax,ay),(35,60),(34,64),(tx,ty)]
    # Integer rasterization; the black outline separates the paper from
    # cyan cheek shading. Shorten outline at the lip to preserve the teeth.
    pixels=[]
    for (x0,y0),(x1,y1) in zip(points,points[1:]):
        dx,dy=abs(x1-x0),-abs(y1-y0)
        sx,sy=1 if x0<x1 else -1,1 if y0<y1 else -1
        err=dx+dy
        while True:
            pixels.append((x0,y0))
            if (x0,y0)==(x1,y1): break
            e=2*err
            if e>=dy: err+=dy; x0+=sx
            if e<=dx: err+=dx; y0+=sy
    for i,(x,y) in enumerate(pixels):
        if i>=2:
            for yy in (-1,0,1,2):
                put(x,y+yy,False)
    for x,y in pixels:
        put(x,y,True)
        put(x,y+1,True)
    if state==5:
        # Visible dark crack at the kink and a shortened, damaged tip.
        put(34,63,False); put(34,64,False)
    return bytes(buf)

def generate_case_moods(root):
    import base64
    import zlib
    names = ["happy","angry","look_l","look_r","sleep","bored","sad","lonely",
             "curious","excited","broken","upload","ice","awake_2"]
    expected = [0x818df1f5,0x8cd59654,0xfcb8fd1e,0x739e22a1,0xd4b8898b,
                0xa61df19e,0x8911d575,0x48847abc,0xa0710415,0xef882ceb,
                0xdbe1a85c,0xb92d963c,0x4e635747,0x185e17c4]
    source = root / "tools/layout-lab/case-moods.zlib.b64"
    raw = zlib.decompress(base64.b64decode(source.read_text(encoding="ascii").strip(), validate=True))
    stride = 103*96//8
    if len(raw) != len(names)*stride:
        raise ValueError("Invalid Case mood pack length")
    lines = ["// Generated from case-moods.zlib.b64; do not edit.",
             "#pragma once", '#include "neuromancer_art.h"']
    # Include the original approved neutral/grit source art without changing
    # its source arrays. Their prop-baked derivatives are used by every HUD.
    base_header=(root / "include/grid_case_art.h").read_text(encoding="utf-8")
    base=[]
    for name,source_name,checksum in (("awake","case",0x0232163a),("grit","case_grit",0x09cec912)):
        match=re.search(r"grid_"+source_name+r"_bits\[\]\s+PROGMEM\s*=\s*\{([^}]+)\}",base_header)
        if not match: raise ValueError("Missing original Case portrait: "+name)
        bits=bytes(int(v,16) for v in re.findall(r"0x([0-9a-fA-F]{2})",match.group(1)))
        base.append((name,bits,checksum))
    entries=[(name,raw[i*stride:(i+1)*stride],expected[i]) for i,name in enumerate(names)]+base
    lines.append("struct CasePropSpec { int8_t ax,ay,tx,ty; uint8_t state; };")
    for name,bits,checksum in entries:
        check = 2166136261
        for byte in bits:
            check = ((check ^ byte)*16777619) & 0xffffffff
        if len(bits)!=stride or check != checksum:
            raise ValueError("Case bitmap checksum mismatch: "+name)
        bits=case_prop_bitmap(name,bits)
        symbol = "case_mood_"+name+"_bits"
        lines.append("static const uint8_t "+symbol+"[] PROGMEM={")
        for j in range(0,len(bits),16):
            lines.append("  "+",".join("0x%02x"%v for v in bits[j:j+16])+",")
        lines.append("};")
        lines.append('static_assert(sizeof('+symbol+')*8==103*96,"'+name+' bitmap length");')
        lines.append('static const NeuromancerArt CASE_MOOD_'+name.upper()+'={"'+name+'",103,96,'+symbol+'};')
        lines.append("static constexpr CasePropSpec CASE_PROP_"+name.upper()+"={"+",".join(str(v) for v in CASE_PROPS[name])+"};")
    out = root / "include/grid_case_moods_generated.h"
    data = "\n".join(lines)+"\n"
    if not out.exists() or out.read_text(encoding="utf-8") != data:
        out.write_text(data,encoding="utf-8")
    print("[CASE] verified",len(names),"dedicated native portraits")
    
def generate(root):
    generate_case_moods(root)
    src = root / "tools/layout-lab/neuromancer-layout.json"
    out = root / "include/fg_layout_generated.h"
    d = json.loads(src.read_text(encoding="utf-8"))
    if d.get("schema") != "neuromancer-layout-lab-v0.1" or (d.get("width"),d.get("height")) != (320,240):
        raise ValueError("Unsupported layout format; export 320x240 from Layout Lab V0.2")
    es = d["elements"]
    ids = [ident(e["id"]) for e in es]
    if len(ids) != len(set(ids)):
        raise ValueError("Duplicate layout IDs")
    lines = ["// Generated from tools/layout-lab/neuromancer-layout.json; do not edit.",
             "#pragma once", "#include <stdint.h>",
             "enum LayoutTextId : uint8_t {"]
    lines += ["  LT_" + i + "," for i in ids]
    lines += ["  LT_COUNT", "};",
              "struct LayoutTextStyle { int16_t x,y; uint8_t size; uint16_t color; uint8_t align; bool hide; int8_t page; const char* text; };",
              "static constexpr LayoutTextStyle L_TEXT[LT_COUNT] = {"]
    for e in es:
        x,y,size=e["x"],e["y"],e["size"]
        if type(x) is not int or type(y) is not int or not (0<=x<320 and 0<=y<240) or size not in (1,2,3,4):
            raise ValueError("Invalid position/font: "+e["id"])
        hide=e.get("hide",False)
        if type(hide) is not bool:
            raise ValueError("Invalid hide flag: "+e["id"])
        page=PAGES.index(e["page"]) if "page" in e else -1
        align={"left":0,"center":1,"right":2}[e["align"]]
        label=e["text"]
        if not isinstance(label,str) or len(label)>128:
            raise ValueError("Invalid text: "+e["id"])
        lines.append(f'  {{{x},{y},{size},0x{color(e["color"]):04X},{align},{str(hide).lower()},{page},{json.dumps(label,ensure_ascii=True)}}},')
    lines += ["};", "struct LayoutBox {int x,y,w,h; uint16_t color; uint8_t thickness;};"]
    fmap={"operator.frame":"L_OPERATOR","rf.frame":"L_RF","mods.frame":"L_MODS","operator.button.frame":"L_BUTTON","operator.portrait.frame":"L_PORTRAIT"}
    for f in d["frames"]:
        x,y,w,h=[f[k] for k in ("x","y","w","h")]
        t=f.get("thickness",1)
        if not (0<=x<320 and 0<=y<240 and w>0 and h>0 and x+w<=320 and y+h<=240 and 1<=t<=4):
            raise ValueError("Invalid frame geometry: "+f["id"])
        lines.append(f'static constexpr LayoutBox {fmap[f["id"]]}={{{x},{y},{w},{h},0x{color(f["color"]):04X},{t}}};')
    for div in d["dividers"]:
        y=div["y"]
        if type(y) is not int or not 0<=y<240:
            raise ValueError("Invalid divider: "+div["id"])
        lines.append(f'static constexpr int LD_{ident(div["id"])}={y};')
    g=d["gpsIcon"]
    if not (0<=g["x"]<=301 and 0<=g["y"]<=227):
        raise ValueError("GPS icon outside canvas")
    lines.append(f'static constexpr int L_GPS_X={g["x"]}, L_GPS_Y={g["y"]};')
    data="\n".join(lines)+"\n"
    if not out.exists() or out.read_text(encoding="utf-8") != data:
        out.write_text(data,encoding="utf-8")
    print("[LAYOUT] generated",len(es),"independent text elements")

try:
    Import("env")
except NameError:
    generate(Path(__file__).resolve().parents[2])
else:
    generate(Path(env.subst("$PROJECT_DIR")))
