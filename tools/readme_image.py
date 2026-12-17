"""Makes the README pictures: the front, with the main parts named; the back, with the connectors and main parts named; and a
close-up of each connector on the back, with every pin named.

Run from the project folder with kicad_builder's Python (it has Pillow):
    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B -m tools.readme_image [board.kicad_pcb]

It renders the real board unless told otherwise, and writes board-front.png, board-connectors.png (the back) and the
pins-*.png close-ups to docs/images. It works on a copy and never changes the board.

Label positions are measured. The same view is rendered without parts, so the edges of that picture are the edges of the
board. Part positions come from the board file, so labels follow parts that move. A label whose part is missing, or
has been renamed, is an error.
"""
import math
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
BOARD = ROOT / "pcb" / "nerf_board.kicad_pcb"
IMAGES = ROOT / "docs" / "images"
CLI = r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe"
FONTS = Path(r"C:\Windows\Fonts")

# KiCad has no model for these two packages. This one has the same 3 x 3 mm, 16-pin body. Picture only.
STAND_IN = "TQFN-16-1EP_3x3mm_P0.5mm_EP1.6x1.6mm.step"
NO_MODEL = ("VQFN-16-1EP_3x3mm_P0.5mm_EP1.6x1.6mm.step", "TQFN-16-1EP_3x3mm_P0.5mm_EP1.23x1.23mm.step")

# Value on the board: (label, what it is for). Each line runs to the part itself. Left or right, as seen in the picture, is
# chosen here, so that lines do not cross other labelled parts. F1 goes by its reference, so changing its rating does not lose
# its label.
MODULE = "WROOM-1-N16R8"
LABELS = {
    "F": ({MODULE: ("PROCESSOR", "ESP32-S3 module")},
          {"red": ("STATUS LED", "set by the firmware")}),
    "B": ({"LED": ("LED", "APA102: 5 V, CI, DI, ground"),
           "TRIGGER": ("TRIGGER", "power on and fire"),
           "BQ24074RGTR": ("CHARGER", "battery and USB power"),
           "F1": ("FUSE", "battery, 2 A")},
          {"SPEAKER": ("SPEAKER", "sound output"),
           "MODE": ("MODE", "mode switch"),
           "BATTERY": ("BATTERY", "1S LiPo, check polarity"),
           "10k B3950": ("THERMISTOR", "board temperature")}),
}
BOTTOM_LABELS = {
    "BOOT": ("BOOT", "button"),
    "TYPE-C-31-M-12": ("USB-C", "charge and data"),
    "RESET": ("RESET", "button"),
}

# The close-up of each connector on the back: reference: (name, file, its pins in order). Each pin is (label, detail, the net
# the board must have on it), so a connector that is rewired cannot keep an old label.
PINS = {
    "J6": ("LED", "pins-led.png", [("5 V", "LED power", "VLED"), ("CI", "clock, or strip 2", "LED_CLK_OUT"),
                                   ("DI", "data", "LED_DATA_OUT"), ("GND", "ground", "GND")]),
    "J3": ("TRIGGER", "pins-trigger.png", [("SIGNAL", "to the switch", "TRIG"), ("GND", "to the switch", "GND")]),
    "J5": ("SPEAKER", "pins-speaker.png", [("SPK +", "never to ground", "SPK_P"), ("SPK -", "never to ground", "SPK_N")]),
    "J4": ("MODE", "pins-mode.png", [("SIGNAL", "to the switch", "MODE_IN"), ("GND", "to the switch", "GND")]),
    "J2": ("BATTERY", "pins-battery.png", [("BAT +", "check polarity", "VBAT_IN"), ("N/C", "not used", None),
                                           ("BAT -", "check polarity", "GND")]),
}
POWER, GROUND, UNUSED = (207, 34, 46), (31, 35, 40), (140, 149, 159)
PIN_SCALE = 80                               # close-up pixels per mm
PIN_RENDER = 4800                            # render size for the close-ups, so they are not enlarged
THUMB = 6                                    # pixels per mm of the small whole-board picture beside each close-up

SCALE = 30                                   # picture pixels per mm
SIDE, TOP, BOTTOM = 470, 60, 190             # space around the board and module, in pixels
LEADER = 64
GAP = 88                                     # least distance between two labels on one side of a picture
BG, INK, MUTED, LINE = (228, 233, 239), (31, 35, 40), (89, 99, 110), (9, 105, 218)


def font(name, size):
    return ImageFont.truetype(str(FONTS / name), size)


def footprints(text):
    """{value: [(reference, x, y, side)]} for every footprint, in the board file's millimetres."""
    found = {}
    for block in re.split(r"\n\t\(footprint ", text)[1:]:
        at = re.search(r"\n\t\t\(at ([-\d.]+) ([-\d.]+)", block)
        ref = re.search(r'\(property "Reference" "([^"]*)"', block)
        value = re.search(r'\(property "Value" "([^"]*)"', block)
        side = re.search(r'\n\t\t\(layer "([FB])\.Cu"\)', block)[1]
        found.setdefault(value[1], []).append((ref[1], float(at[1]), float(at[2]), side))
    return found


def pads(text, reference):
    """[(number, x, y, net)] for every pad of one footprint, in the board file's millimetres. The metal tabs that hold a
    header down are numbered "MP"."""
    block = next((b for b in re.split(r"\n\t\(footprint ", text)[1:]
                  if re.search(rf'\(property "Reference" "{re.escape(reference)}"', b)), None)
    assert block, f"no part {reference!r} on the board"
    fx, fy, *turn = map(float, re.search(r"\n\t\t\(at ([^)]*)\)", block)[1].split())
    angle = math.radians(turn[0] if turn else 0)
    found = []
    for pad in re.split(r"\n\t\t\(pad ", block)[1:]:
        lx, ly = map(float, re.search(r"\(at ([^)]*)\)", pad)[1].split()[:2])
        net = re.search(r'\(net (?:\d+ )?"([^"]*)"', pad)
        # KiCad turns a footprint anticlockwise on the screen, where Y points down
        found.append((pad.split()[0].strip('"'), fx + lx * math.cos(angle) + ly * math.sin(angle),
                      fy - lx * math.sin(angle) + ly * math.cos(angle), net[1] if net else None))
    return found


def render(folder, name, text, project, quality, side, size=2400):
    board = folder / f"{name}.kicad_pcb"
    board.write_text(text, encoding="utf-8", newline="")
    if project.exists():
        shutil.copy(project, folder / f"{name}.kicad_pro")
    png = folder / f"{name}.png"
    subprocess.run([CLI, "pcb", "render", "--side", side, "-w", str(size), "-h", str(size), "--zoom", "0.62", "--quality", quality,
                    "--background", "transparent", "-o", str(png), str(board)], check=True, stdout=subprocess.DEVNULL)
    return Image.open(png).convert("RGBA")


def solid_box(image):
    return image.getchannel("A").point(lambda a: 255 if a > 128 else 0).getbbox()


def measured(board, side, width, height, size=2400):
    """Renders one side of the board. Returns the picture, the box of the board's edges in it and its pixels per mm across
    and down. The floor shadow KiCad draws around the board is taken out of the picture."""
    text = board.read_text(encoding="utf-8")
    for missing in NO_MODEL:
        text = text.replace("/" + missing, "/" + STAND_IN)
    bare, removed = re.subn(r'\n\t\t\(model ".*?\n\t\t\)', "", text, flags=re.S)
    assert removed and "(model " not in bare, "could not remove every 3D model for the measuring picture"

    with tempfile.TemporaryDirectory() as tmp:
        project = board.with_suffix(".kicad_pro")
        full = render(Path(tmp), "full", text, project, "high", side, size)
        edges = solid_box(render(Path(tmp), "bare", bare, project, "basic", side, size))
    px, py = (edges[2] - edges[0]) / width, (edges[3] - edges[1]) / height
    assert abs(px / py - 1) < 0.005, f"the measured scales disagree: {px:.3f} and {py:.3f} px/mm"

    # Keep the solid pixels. The rest is the floor shadow.
    alpha = full.getchannel("A")
    full.putalpha(alpha.point(lambda a: max(0, (a - 200) * 255 // 55)))
    return full, edges, px, py


def spread(heights):
    """Moves sorted heights at least GAP apart. Each crowded group stays centred on the heights it started from."""
    groups = []                              # [heights in the group, its centre]
    for height in heights:
        groups.append([[height], height])
        while len(groups) > 1:
            (above, a), (below, b) = groups[-2:]
            if b - a >= GAP * (len(above) + len(below)) / 2:
                break
            joined = above + below
            groups[-2:] = [[joined, sum(joined) / len(joined)]]
    return [centre + (i - (len(group) - 1) / 2) * GAP for group, centre in groups for i in range(len(group))]


def picture(board, side, out):
    front = side == "top"
    facing = "F" if front else "B"
    outline = yaml.safe_load((ROOT / "board.yaml").read_text(encoding="utf-8"))["outline"]
    width, height, (ox, oy) = outline["w"], outline["h"], outline["kicad_origin"]

    parts = footprints(board.read_text(encoding="utf-8"))
    full, (x0, y0, _, _), px, py = measured(board, side, width, height)
    bx0, by0, bx1, by1 = solid_box(full)
    assert min(bx0, by0) > 0 and bx1 < full.width and by1 < full.height, "the board is cut off: lower the zoom"

    k = SCALE / px
    cut = full.crop((bx0, by0, bx1, by1))
    cut = cut.resize((round(cut.width * k), round(cut.height * k)), Image.LANCZOS)
    page = Image.new("RGBA", (cut.width + 2 * SIDE, cut.height + TOP + BOTTOM), BG + (255,))
    page.alpha_composite(cut, (SIDE, TOP))
    solid = cut.getchannel("A")

    def to_page(x, y):
        """Board file millimetres to picture pixels. The back is seen mirrored, so its X counts from the right edge."""
        across = x - (ox - width / 2) if front else (ox + width / 2) - x
        return (SIDE + (across * px + x0 - bx0) * k, TOP + ((y - (oy - height / 2)) * py + y0 - by0) * k)

    draw = ImageDraw.Draw(page)
    big, small = font("segoeuib.ttf", 36), font("segoeui.ttf", 25)

    def dot(x, y):
        draw.ellipse((x - 6, y - 6, x + 6, y + 6), fill=LINE)

    def caption(left, y, name, detail):
        """Write a label in the margin. Returns the X where its line ends."""
        end = SIDE - LEADER if left else page.width - SIDE + LEADER
        tx, anchor = (end - 14, "r") if left else (end + 14, "l")
        draw.text((tx, y + 2), name, font=big, fill=INK, anchor=anchor + "s")
        draw.text((tx, y + 8), detail, font=small, fill=MUTED, anchor=anchor + "a")
        return end

    def side_label(x, y, name, detail):
        """Label level with y, with its line starting at the outermost solid pixel of that row."""
        row = solid.crop((0, round(y) - TOP, cut.width, round(y) - TOP + 1)).point(lambda a: 255 if a > 128 else 0).getbbox()
        left = x < page.width / 2
        edge = SIDE + (row[0] if left else row[2])
        draw.line((edge, y, caption(left, y, name, detail), y), fill=LINE, width=3)
        dot(edge, y)

    def only(key):
        """The one part with this value or, if no part has that value, with this reference."""
        found = parts.get(key) or [part for same in parts.values() for part in same if part[0] == key]
        assert len(found) == 1, f"expected one part with the value or reference {key!r}, found {found}"
        return found[0]

    def part_labels(left, labels):
        """Labels for parts anywhere on the board. Each line is level over the board, then slopes to its label."""
        rows = []
        for key, (name, detail) in labels.items():
            ref, x, y, on = only(key)
            assert on == facing, f"{key!r} ({ref}) is on the other side of the board: move its label in LABELS"
            rows.append((*to_page(x, y), name, f"{ref}: {detail}"))
        rows.sort(key=lambda row: row[1])
        edge = SIDE - 10 if left else page.width - SIDE + 10
        for (x, y, name, detail), level in zip(rows, spread([row[1] for row in rows])):
            line = [(x, y), (edge, y), (caption(left, level, name, detail), level)]
            draw.line(line, fill=BG, width=7, joint="curve")        # a pale edge, so the line shows up on the board
            draw.ellipse((x - 9, y - 9, x + 9, y + 9), fill=BG)
            draw.line(line, fill=LINE, width=3, joint="curve")
            dot(x, y)

    for left, labels in zip((True, False), LABELS[facing]):
        part_labels(left, labels)

    for value, (name, detail) in BOTTOM_LABELS.items():
        ref, x, _, on = only(value)
        cx = to_page(x, 0)[0]
        col = solid.crop((round(cx) - SIDE, 0, round(cx) - SIDE + 1, cut.height)).point(lambda a: 255 if a > 128 else 0)
        edge, end = TOP + col.getbbox()[3], page.height - BOTTOM + LEADER
        draw.line((cx, edge, cx, end), fill=LINE, width=3)
        dot(cx, edge)
        draw.text((cx, end + 6), name, font=big, fill=INK, anchor="ma")
        if on != facing:
            detail = "on the back" if front else "on the front"
        draw.text((cx, end + 50), f"{ref}: {detail}", font=small, fill=MUTED, anchor="ma")

    # The antenna is the part of the module past the top edge of the board
    ref, x, _, _ = only(MODULE)
    top_edge = to_page(x, oy - height / 2)[1]
    side_label(page.width - SIDE, (TOP + top_edge) / 2, "ANTENNA", f"{ref}: keep metal away")

    out.parent.mkdir(parents=True, exist_ok=True)
    page.convert("RGB").save(out, optimize=True)
    print(f"{out.relative_to(ROOT)}: {page.width} x {page.height}, {out.stat().st_size / 1e6:.2f} MB, "
          f"measured {px:.2f} x {py:.2f} px/mm, from {board.name}")


def pin_pictures(board):
    """A close-up of each connector on the back, with every pin named, beside a small picture of the whole back that shows
    where the close-up is. Pin positions come from the board file's pads, and each pin's net is checked against PINS."""
    outline = yaml.safe_load((ROOT / "board.yaml").read_text(encoding="utf-8"))["outline"]
    width, height, (ox, oy) = outline["w"], outline["h"], outline["kicad_origin"]
    text = board.read_text(encoding="utf-8")
    full, (x0, y0, x1, _), px, py = measured(board, "bottom", width, height, PIN_RENDER)
    flat = Image.new("RGBA", full.size, BG + (255,))
    flat.alpha_composite(full)

    def at(x, y):
        """Board file millimetres to render pixels. The back is seen mirrored, so X counts from the right edge."""
        return x0 + ((ox + width / 2) - x) * px, y0 + (y - (oy - height / 2)) * py

    whole = solid_box(full)
    tk = THUMB / px
    thumb = flat.crop(whole)
    thumb = thumb.resize((round(thumb.width * tk), round(thumb.height * tk)), Image.LANCZOS)

    big, small, title, number = (font("segoeuib.ttf", 44), font("segoeui.ttf", 30), font("segoeuib.ttf", 52),
                                 font("segoeuib.ttf", 31))
    margin, labels, gap, header = 36, 330, 40, 116
    most = max(len(spec) for _, _, spec in PINS.values())   # every close-up is as tall as the one with the most pins
    k = PIN_SCALE / px
    for ref, (name, filename, spec) in PINS.items():
        every = pads(text, ref)
        numbered = sorted((int(n), x, y, net) for n, x, y, net in every if n.isdigit())
        assert [n for n, *_ in numbered] == list(range(1, len(spec) + 1)), f"{ref} has pins {numbered}, not {len(spec)}"
        for (n, _, _, net), (label, _, want) in zip(numbered, spec):
            unused = want is None and (net is None or net.startswith("unconnected"))
            assert net == want or unused, f"{ref} pin {n} is on {net!r}, but PINS calls it {label} on {want!r}"

        points = [at(x, y) for _, x, y, _ in numbered]
        body = [at(x, y) for _, x, y, _ in every]
        left = sum(x for x, _ in points) / len(points) < (x0 + x1) / 2
        edge = x0 if left else x1
        middle = sum(y for _, y in points) / len(points)
        reach = ((most - 1) * 1.2 / 2 + 2.6) * py
        inward, outward = 5.4 * px, 0.7 * px
        box = tuple(map(round, (edge - outward if left else edge - inward, middle - reach,
                                edge + inward if left else edge + outward, middle + reach)))
        crop = flat.crop(box)
        crop = crop.resize((round(crop.width * k), round(crop.height * k)), Image.LANCZOS)

        def zoom(x, y):
            return (x - box[0]) * k, (y - box[1]) * k

        # Pale out everything but the connector, which reaches from its pads and tabs to the board's edge
        pad = 0.55 * px
        bx = [x for x, _ in body] + [edge]
        by = [y for _, y in body]
        hole = (*zoom(min(bx) - pad, min(by) - pad), *zoom(max(bx) + pad, max(by) + pad))
        mask = Image.new("L", crop.size, 150)
        ImageDraw.Draw(mask).rounded_rectangle(hole, radius=18, fill=0)
        crop = Image.composite(Image.new("RGBA", crop.size, BG + (255,)), crop, mask)

        tall = max(crop.height, thumb.height)
        page = Image.new("RGBA", (2 * margin + labels + crop.width + gap + thumb.width, header + tall + margin), BG + (255,))
        cx = margin + labels if left else margin + thumb.width + gap
        tx = cx + crop.width + gap if left else margin
        cy, ty = header + (tall - crop.height) // 2, header + (tall - thumb.height) // 2
        page.alpha_composite(crop, (cx, cy))
        page.alpha_composite(thumb, (tx, ty))
        draw = ImageDraw.Draw(page)
        draw.rectangle((cx, cy, cx + crop.width - 1, cy + crop.height - 1), outline=LINE, width=3)
        draw.rectangle(((box[0] - whole[0]) * tk + tx, (box[1] - whole[1]) * tk + ty,
                        (box[2] - whole[0]) * tk + tx, (box[3] - whole[1]) * tk + ty), outline=LINE, width=3)

        draw.text((margin, 80), name, font=title, fill=INK, anchor="ls")
        draw.text((margin + draw.textlength(name, font=title) + 20, 80), f"{ref}, back of the board", font=small, fill=MUTED,
                  anchor="ls")

        badge = cx - 48 if left else cx + crop.width + 48
        for (n, *_), (label, detail, want), (x, y) in zip(numbered, spec, points):
            colour = UNUSED if want is None else GROUND if want == "GND" else POWER if want in ("VLED", "VBAT_IN") else LINE
            zx, zy = zoom(x, y)
            zx, zy = zx + cx, zy + cy
            line = (zx, zy, badge, zy)
            draw.line(line, fill=BG, width=9)
            draw.line(line, fill=colour, width=4)
            draw.ellipse((zx - 11, zy - 11, zx + 11, zy + 11), fill=BG)
            draw.ellipse((zx - 7, zy - 7, zx + 7, zy + 7), fill=colour)
            draw.ellipse((badge - 26, zy - 26, badge + 26, zy + 26), fill=colour)
            draw.text((badge, zy + 1), str(n), font=number, fill=(255, 255, 255), anchor="mm")
            words, anchor = (badge - 40, "r") if left else (badge + 40, "l")
            draw.text((words, zy + 4), label, font=big, fill=INK, anchor=anchor + "s")
            draw.text((words, zy + 10), detail, font=small, fill=MUTED, anchor=anchor + "a")

        out = IMAGES / filename
        page.convert("RGB").save(out, optimize=True)
        print(f"{out.relative_to(ROOT)}: {page.width} x {page.height}, {out.stat().st_size / 1e6:.2f} MB")


def main(board=BOARD):
    picture(Path(board), "top", IMAGES / "board-front.png")
    picture(Path(board), "bottom", IMAGES / "board-connectors.png")
    pin_pictures(Path(board))


if __name__ == "__main__":
    main(*sys.argv[1:])
