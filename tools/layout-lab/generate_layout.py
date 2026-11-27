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

def generate(root):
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
