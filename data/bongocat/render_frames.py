#!/usr/bin/env python3
"""Generate offline PNG sprites and their C layout; not a build dependency."""

import argparse
import hashlib
import json
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont


WIDTH, HEIGHT = 1200, 800
UNIT = 48
UP_POSITIONS = ((246, 153), (767, 240))
# Three source landmarks: the open shoulder's ends, then the visible fingertip.
# A full affine transform preserves the shoulder attachment while reaching a cap.
PAW_LANDMARKS = (
    ((150, 151), (205, 174), (140, 251)),
    ((395, 184), (474, 198), (476, 285)),
)
SHOULDERS = (((283, 239), (367, 270)), ((768, 347), (852, 362)))


def pressed_paw(image, seed):
    """Keep the connected monochrome paw, not the cyan key or detached label."""
    red, green, blue, alpha = image.split()
    color = ImageChops.lighter(
        ImageChops.difference(red, green), ImageChops.difference(red, blue)
    )
    mask = ImageChops.multiply(
        color.point(lambda value: 255 if value == 0 else 0),
        alpha.point(lambda value: 255 if value else 0),
    )
    ImageDraw.floodfill(mask, seed, 128)
    mask = mask.point(lambda value: 255 if value == 128 else 0)
    paw = image.copy()
    paw.putalpha(ImageChops.multiply(alpha, mask))
    return paw


def keyboard_layout():
    keys = []

    def add(code, legend, x, y, width=1, height=1, paw=1):
        keys.append({
            "code": "KEY_" + code, "legend": legend, "paw": paw,
            "x": round(x + 2), "y": round(y + 2),
            "width": round(width * UNIT - 4),
            "height": round(height * 52 - 8),
        })

    def row(y, entries):
        x = 32
        for code, legend, width, paw in entries:
            add(code, legend, x, y, width, paw=paw)
            x += width * UNIT
        assert x == 32 + 15 * UNIT

    add("ESC", "Esc", 32, 410, paw=0)
    for n in range(1, 13):
        x = 32 + UNIT * (n + 1 + (0.5 if n >= 5 else 0) + (0.5 if n >= 9 else 0))
        add(f"F{n}", f"F{n}", x, 410, paw=int(n > 5))
    row(478, [("GRAVE", "` ~", 1, 0)] +
        [(str(n), str(n), 1, int(n == 0 or n > 5)) for n in [1,2,3,4,5,6,7,8,9,0]] +
        [("MINUS", "- _", 1, 1), ("EQUAL", "= +", 1, 1), ("BACKSPACE", "Backspace", 2, 1)])
    row(530, [("TAB", "Tab", 1.5, 0)] +
        [(c, c, 1, int(c not in "QWERT")) for c in "QWERTYUIOP"] +
        [("LEFTBRACE", "[ {", 1, 1), ("RIGHTBRACE", "] }", 1, 1), ("BACKSLASH", "\\ |", 1.5, 1)])
    row(582, [("CAPSLOCK", "Caps", 1.75, 0)] +
        [(c, c, 1, int(c not in "ASDFG")) for c in "ASDFGHJKL"] +
        [("SEMICOLON", "; :", 1, 1), ("APOSTROPHE", "' \"", 1, 1), ("ENTER", "Enter", 2.25, 1)])
    row(634, [("LEFTSHIFT", "Shift", 1.25, 0), ("102ND", "< >", 1, 0)] +
        [(c, c, 1, int(c not in "ZXCVB")) for c in "ZXCVBNM"] +
        [("COMMA", ", <", 1, 1), ("DOT", ". >", 1, 1), ("SLASH", "/ ?", 1, 1), ("RIGHTSHIFT", "Shift", 2.75, 1)])
    row(686, [("LEFTCTRL", "Ctrl", 1.25, 0), ("LEFTMETA", "Super", 1.25, 0),
        ("LEFTALT", "Alt", 1.25, 0), ("SPACE", "Space", 6.25, 1),
        ("RIGHTALT", "Alt", 1.25, 1), ("RIGHTMETA", "Super", 1.25, 1),
        ("COMPOSE", "Menu", 1.25, 1), ("RIGHTCTRL", "Ctrl", 1.25, 1)])
    for y, codes in [(410, [("SYSRQ", "PrtSc"), ("SCROLLLOCK", "Scroll"), ("PAUSE", "Pause")]),
                     (478, [("INSERT", "Ins"), ("HOME", "Home"), ("PAGEUP", "PgUp")]),
                     (530, [("DELETE", "Del"), ("END", "End"), ("PAGEDOWN", "PgDn")]),
                     (686, [("LEFT", "Left"), ("DOWN", "Down"), ("RIGHT", "Right")])]:
        for col, (code, legend) in enumerate(codes):
            add(code, legend, 786 + col * UNIT, y)
    add("UP", "Up", 786 + UNIT, 634)
    for col, (code, legend) in enumerate([("NUMLOCK", "Num"), ("KPSLASH", "/"), ("KPASTERISK", "*"), ("KPMINUS", "-")]):
        add(code, legend, 960 + col * UNIT, 478)
    for y, digits in [(530, "789"), (582, "456"), (634, "123")]:
        for col, digit in enumerate(digits):
            add("KP" + digit, digit, 960 + col * UNIT, y)
    add("KPPLUS", "+", 1104, 530, height=2)
    add("KPENTER", "Enter", 1104, 634, height=2)
    add("KP0", "0", 960, 686, width=2)
    add("KPDOT", ".", 1056, 686)
    assert len(keys) == 105 and len({key["code"] for key in keys}) == 105
    return keys


def affine(source, target):
    """Cairo order: xx, yx, xy, yy, x0, y0; source triangle -> target."""
    (ax, ay), (bx, by), (cx, cy) = source
    (px, py), (qx, qy), (rx, ry) = target
    ux, uy, vx, vy = bx - ax, by - ay, cx - ax, cy - ay
    det = ux * vy - uy * vx
    xx = ((qx - px) * vy - (rx - px) * uy) / det
    xy = ((rx - px) * ux - (qx - px) * vx) / det
    yx = ((qy - py) * vy - (ry - py) * uy) / det
    yy = ((ry - py) * ux - (qy - py) * vx) / det
    return (xx, yx, xy, yy, px - xx * ax - xy * ay, py - yx * ax - yy * ay)


def transform_sprite(sprite, matrix):
    xx, yx, xy, yy, x0, y0 = matrix
    det = xx * yy - yx * xy
    inverse = (yy / det, -xy / det, (xy * y0 - yy * x0) / det,
               -yx / det, xx / det, (yx * x0 - xx * y0) / det)
    return sprite.transform((WIDTH, HEIGHT), Image.Transform.AFFINE, inverse,
                            resample=Image.Resampling.BICUBIC)


def draw_key(image, key, highlighted):
    draw = ImageDraw.Draw(image)
    x, y, w, h = (key[n] for n in ("x", "y", "width", "height"))
    draw.rounded_rectangle((x, y, x + w - 1, y + h - 1), 5,
                           fill="#087f91" if highlighted else "#394957")
    draw.rounded_rectangle((x, y, x + w - 1, y + h - 5), 5,
                           fill="#71efff" if highlighted else "#f3f5f6",
                           outline="#00b6d0" if highlighted else "#9aa7b1", width=2)
    # Keep the legend in the lower half: a down-paw tip contacts the upper half.
    size = 18 if len(key["legend"]) <= 3 else 14
    font = ImageFont.load_default(size=size)
    draw.text((x + w / 2, y + h - 10), key["legend"], font=font,
              anchor="ms", fill="#073642" if highlighted else "#253440")


def export_layout(directory, keys):
    src = directory.parent.parent / "src"
    header = f'''/* Generated by data/bongocat/render_frames.py; do not edit. */
#ifndef SEEKEY_BONGO_LAYOUT_H
#define SEEKEY_BONGO_LAYOUT_H

#include <glib.h>
#include <cairo.h>
#include <linux/input-event-codes.h>

#define SEEKEY_BONGO_KEY_COUNT {len(keys)}
#define SEEKEY_BONGO_CANVAS_WIDTH {WIDTH}
#define SEEKEY_BONGO_CANVAS_HEIGHT {HEIGHT}
#define SEEKEY_BONGO_LEFT_UP_X {UP_POSITIONS[0][0]}
#define SEEKEY_BONGO_LEFT_UP_Y {UP_POSITIONS[0][1]}
#define SEEKEY_BONGO_RIGHT_UP_X {UP_POSITIONS[1][0]}
#define SEEKEY_BONGO_RIGHT_UP_Y {UP_POSITIONS[1][1]}

typedef struct {{
    guint code;
    guint8 paw;
    gint x, y, width, height;
    cairo_matrix_t paw_transform;
}} SeekeyBongoKeyLayout;

extern const SeekeyBongoKeyLayout seekey_bongo_key_layout[SEEKEY_BONGO_KEY_COUNT];
/* One-based layout indexes; unrepresented Linux codes are zero. */
extern const guint16 seekey_bongo_key_index[KEY_MAX + 1];

#endif
'''
    rows = []
    indexes = []
    for index, key in enumerate(keys, 1):
        matrix = ", ".join(f"{value:.12f}" for value in key["matrix"])
        rows.append("    { %s, %d, %d, %d, %d, %d, { %s } }," %
                    (key["code"], key["paw"], key["x"], key["y"], key["width"], key["height"], matrix))
        indexes.append(f"    [{key['code']}] = {index},")
    source = ('/* Generated by data/bongocat/render_frames.py; do not edit. */\n'
              '#include "bongo_layout.h"\n\n'
              'const SeekeyBongoKeyLayout seekey_bongo_key_layout[SEEKEY_BONGO_KEY_COUNT] = {\n' +
              '\n'.join(rows) + '\n};\n\n'
              'const guint16 seekey_bongo_key_index[KEY_MAX + 1] = {\n' +
              '\n'.join(indexes) + '\n};\n')
    (src / "bongo_layout.h").write_text(header)
    (src / "bongo_layout.c").write_text(source)


def write_proofs(directory, base, highlights, up, down, keys):
    directory.mkdir(parents=True, exist_ok=True)

    def scene(active):
        frame = base.copy()
        for key in active:
            x, y, w, h = (key[n] for n in ("x", "y", "width", "height"))
            frame.alpha_composite(highlights.crop((x, y, x + w, y + h)), (x, y))
        for side in range(2):
            key = next((k for k in active if k["paw"] == side), None)
            if key:
                frame.alpha_composite(transform_sprite(down[side], key["matrix"]))
            else:
                frame.alpha_composite(up[side], UP_POSITIONS[side])
        return frame

    scene([]).save(directory / "idle.png")
    by_code = {key["code"][4:]: key for key in keys}
    selected = ["ESC", "F5", "F12", "A", "G", "B", "102ND", "LEFTCTRL",
                "RIGHTSHIFT", "SPACE", "UP", "RIGHT", "NUMLOCK", "KP7", "KPENTER", "KPDOT"]
    sheet = Image.new("RGB", (1200, 4 * 420), "#bac5cd")
    for i, code in enumerate(selected):
        frame = scene([by_code[code]])
        frame.save(directory / f"{code}.png")
        thumbnail = frame.resize((300, 200), Image.Resampling.LANCZOS)
        sheet.paste(thumbnail, (i % 4 * 300, i // 4 * 420 + 25), thumbnail)
        # A close crop exposes the tip/cap contact without shrinking its legend.
        key = by_code[code]
        cx, cy = key["x"] + key["width"] // 2, key["y"] + key["height"] // 2
        crop = frame.crop((cx - 95, cy - 60, cx + 95, cy + 60))
        sheet.paste(crop, (i % 4 * 300 + 55, i // 4 * 420 + 240), crop)
        ImageDraw.Draw(sheet).text((i % 4 * 300 + 10, i // 4 * 420 + 5), code,
                                  fill="#14242e", font=ImageFont.load_default(size=17))
    sheet.save(directory / "contacts.png")
    all_keys = Image.new("RGB", (8 * 300, 14 * 220), "#bac5cd")
    for i, key in enumerate(keys):
        frame = scene([key]).resize((300, 200), Image.Resampling.LANCZOS)
        x, y = i % 8 * 300, i // 8 * 220
        all_keys.paste(frame, (x, y + 20), frame)
        ImageDraw.Draw(all_keys).text((x + 5, y + 3), key["code"], fill="#14242e")
    all_keys.save(directory / "all-105-keys.png")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--proof-dir", type=Path, help="optional non-shipping contact sheets")
    args = parser.parse_args()
    directory = Path(__file__).resolve().parent
    manifest = json.loads((directory / "SOURCE.json").read_text())
    images = {}
    for name, metadata in manifest["files"].items():
        path = directory / "source" / name
        if hashlib.sha256(path.read_bytes()).hexdigest() != metadata["sha256"]:
            raise ValueError(f"Source checksum mismatch: {name}")
        with Image.open(path) as image:
            images[name] = image.convert("RGBA")

    atlas = images["texture_00.png"]
    body = atlas.crop((480, 24, 851, 258))
    ImageDraw.Draw(body).rectangle((0, 0, 19, 60), fill=(0, 0, 0, 0))
    body.alpha_composite(atlas.crop((396, 13, 455, 68)), (70, 90))
    body.alpha_composite(atlas.crop((461, 28, 495, 67)), (190, 123))
    base = Image.new("RGBA", (WIDTH, HEIGHT))
    base.alpha_composite(body.resize((612, 386), Image.Resampling.LANCZOS), (260, 25))
    draw = ImageDraw.Draw(base)
    draw.rounded_rectangle((20, 398, 1166, 752), 18, fill="#26343f", outline="#14242e", width=3)
    draw.rounded_rectangle((25, 400, 1161, 745), 14, fill="#576875", outline="#82919b", width=2)
    keys = keyboard_layout()
    highlights = Image.new("RGBA", base.size)
    for key in keys:
        draw_key(base, key, False)
        draw_key(highlights, key, True)

    up = [atlas.crop((282, 30, 371, 136)).resize((98, 135), Image.Resampling.LANCZOS),
          atlas.crop((858, 114, 951, 218)).resize((100, 133), Image.Resampling.LANCZOS)]
    down = []
    for side, (name, seed) in enumerate([("UpArrow.png", (170, 190)), ("KeyA.png", (440, 220))]):
        paw = pressed_paw(images[name], seed)
        crop = paw.getbbox()
        down.append(paw.crop(crop))
        source = [(x - crop[0], y - crop[1]) for x, y in PAW_LANDMARKS[side]]
        alpha = down[side].getchannel("A")
        visible = [(x, y) for y in range(alpha.height) for x in range(alpha.width)
                   if alpha.getpixel((x, y))]
        for key in keys:
            if key["paw"] != side:
                continue
            tip = (key["x"] + key["width"] / 2, key["y"] + key["height"] * 0.38)
            key["matrix"] = affine(source, (*SHOULDERS[side], tip))
            # This is the artwork generation invariant, not a runtime approximation.
            xx, yx, xy, yy, x0, y0 = key["matrix"]
            for x, y in visible:
                assert 0 <= xx * x + xy * y + x0 < WIDTH, key["code"]
                assert 0 <= yx * x + yy * y + y0 < HEIGHT, key["code"]

    for name, image in [("base", base), ("highlights", highlights),
                        ("left-up", up[0]), ("right-up", up[1]),
                        ("left-down", down[0]), ("right-down", down[1])]:
        image.save(directory / f"{name}.png", optimize=True)
    export_layout(directory, keys)
    if args.proof_dir:
        write_proofs(args.proof_dir, base, highlights, up, down, keys)
    print(f"Generated {len(keys)} key caps, six PNG resources and C metadata ({WIDTH}x{HEIGHT}).")


if __name__ == "__main__":
    main()
