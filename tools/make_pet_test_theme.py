#!/usr/bin/env python3
"""A tiny test theme for the Pet (THEME_CAPS 58), for the simulator.

    python3 tools/make_pet_test_theme.py sim/sdcard/themes/pet-test

Writes a tinted plate, a glass, an ember sprite sheet (16 px cells, all four columns, no
rare rows), pet_style.json exercising a glow, a pill, a curve, ALL CAPS, renamed needs and
moved lines, and a theme.json declaring the three pictures. Every other Pet asset is left
out on purpose, so the compiled egg, props and the other two lines show the per-sprite
fallback. Then run the simulator from the repo root (--petshot, --pagesshot, --themeshot or
SIM_SELFTEST=1); with no other theme on sim/sdcard it wears this one. See docs/pet.md.
"""
import zlib, struct, json, math, os, sys
out = sys.argv[1] if len(sys.argv) > 1 else "sim/sdcard/themes/pet-test"
os.makedirs(out, exist_ok=True)
def png(path, w, h, px):   # px(x,y) -> (r,g,b,a)
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w): raw += bytes(px(x, y))
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    data = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0)) \
         + chunk(b'IDAT', zlib.compress(bytes(raw), 9)) + chunk(b'IEND', b'')
    open(os.path.join(out, path), 'wb').write(data)

# Plate: a deep teal tint, darker toward a brass-ish bezel ring outside r=190.
def plate(x, y):
    r = math.hypot(x - 233, y - 233)
    if r > 190:
        t = min(1, (r - 190) / 43)
        return (int(120 + 60 * t), int(90 + 40 * t), int(40 + 10 * t), 255)
    k = 1 - r / 260
    return (int(8 + 20 * k), int(40 + 50 * k), int(48 + 60 * k), 255)
png('pet_plate.png', 466, 466, plate)

# Glass: a soft dark vignette at the rim and a faint highlight top-left.
def glass(x, y):
    r = math.hypot(x - 233, y - 233)
    a = 0
    if r > 200: a = int(min(1, (r - 200) / 33) * 140)
    hl = math.hypot(x - 160, y - 120)
    if hl < 70 and r < 200: return (255, 255, 255, int(28 * (1 - hl / 70)))
    return (0, 0, 0, a)
png('pet_overlay.png', 466, 466, glass)

# Ember sheet: 16 px cells, 4 columns (idle, eyes shut, eating, sad) x 3 rows (forms).
# An original round "pip" creature, a little bigger each form; drawn for this test only.
CELL = 16
BODY = [(90, 200, 255), (60, 150, 240), (40, 100, 220)]
def sheet(x, y):
    col, row = x // CELL, y // CELL
    cx, cy = x % CELL, y % CELL
    rad = 4.5 + row * 1.6
    ox, oy = 7.5, 15 - rad - 0.5
    d = math.hypot(cx - ox, cy - oy)
    if d > rad + 0.5: return (0, 0, 0, 0)
    if d > rad - 0.6: return (20, 24, 40, 255)          # outline
    ey = int(oy - rad * 0.2)
    for ex in (int(ox - rad * 0.4), int(ox + rad * 0.4) + 1):
        if cx == ex and cy == ey:
            if col == 1: return BODY[row] + (255,)        # eyes shut: body colour...
            return (10, 10, 20, 255)
        if col == 1 and cx == ex and cy == ey + 1: return (20, 24, 40, 255)   # ...lid line
    my = int(oy + rad * 0.45)
    if abs(cx - ox) < 1.5 and cy == my:
        if col == 2: return (60, 10, 20, 255)             # mouth open
        if col == 3: return (40, 40, 60, 255)             # sad: flat
        return (230, 90, 110, 255)
    r, g, b = BODY[row]
    return (r, g, b, 255)
png('pet_ember.png', CELL * 4, CELL * 3, sheet)

style = {
    "bg": 0x08242C,
    "stageY": 118,
    "barsY": 296, "barRowGap": 24,
    "barTrack": 0x183038, "barHigh": 0x4FD1C5, "barMid": 0xF2C14E, "barLow": 0xF25F5C,
    "barRadius": 3, "barH": 8,
    "dotY": 328,
    "needNames": ["Hunger", "Fun", "Rest", "Bath"],
    "text": {
        "title":  {"y": 76,  "color": 0xF4E3B2, "glow": 6, "glowColor": 0xD08A2E, "size": 24, "upper": True},
        "sub":    {"y": 104, "color": 0x0B1F24, "bg": 0x9FD8D0, "bgOpa": 200, "radius": 6, "fmt": "Level {level}"},
        "labels": {"color": 0x9FD8D0},
        "action": {"y": 342, "size": 22, "color": 0xFFFFFF, "fmt": "{act}"},
        "pos":    {"y": 368, "color": 0x6FA8A0},
        "status": {"color": 0xF4E3B2, "curved": True, "curveR": 170, "arcDeg": 180, "glow": 3, "glowColor": 0x000000}
    }
}
json.dump(style, open(os.path.join(out, 'pet_style.json'), 'w'), indent=1)
json.dump({"name": "Pet Test", "author": "orb-os pet theming test",
           "assets": ["pet_plate.png", "pet_overlay.png", "pet_ember.png"]},
          open(os.path.join(out, 'theme.json'), 'w'), indent=1)
open(os.path.join(out, '_installed'), 'w').write('1\n')
print('wrote', sorted(os.listdir(out)))
