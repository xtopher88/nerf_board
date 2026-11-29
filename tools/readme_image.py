"""Makes the two README pictures: the front, with the main parts named, and the back, with the connectors named.

Run from the project folder with kicad_builder's Python (it has Pillow):
    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B -m tools.readme_image [board.kicad_pcb]

It renders the real board unless told otherwise, and writes board-front.png and board-connectors.png (the back) to
docs/images. It works on a copy and never changes the board.

Label positions are measured. The same view is rendered without parts, so the edges of that picture are the edges of the
board. Part positions come from the board file, so labels follow parts that move. A label whose part is missing, or
has been renamed, is an error.
"""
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

# Back. Value on the board: (label, what it is for). The side and height come from the board.
BACK_LABELS = {
    "LED1": ("LED1", "addressable LEDs"),
    "LED2": ("LED2", "addressable LEDs"),
    "LED3": ("LED3", "addressable LEDs"),
    "SPEAKER": ("SPEAKER", "sound output"),
    "THERMISTOR": ("THERMISTOR", "battery temperature"),
    "BATTERY": ("BATTERY", "1S LiPo, check polarity"),
    "TRIGGER": ("TRIGGER", "power on and fire"),
    "MODE": ("MODE", "mode switch"),
    "AUX1": ("AUX1", "extra switch"),
    "AUX2": ("AUX2", "extra switch"),
}
# Front. The same, but each line runs to the part itself. The side is chosen here, so that lines do not cross other
# labelled parts. F1 goes by its reference, because R11 has the same value (TBD) until both are chosen.
MODULE = "WROOM-1-N16R8"
FRONT_LEFT = {
    MODULE: ("PROCESSOR", "ESP32-S3 module"),
    "USB WAKE": ("USB WAKE", "solder jumper"),
    "TPS2553DBVR": ("LED SWITCH", "LED power and current limit"),
    "BQ24074RGTR": ("CHARGER", "battery and USB power"),
    "F1": ("FUSE", "battery, not chosen yet"),
    "10k B3950 DNI": ("THERMISTOR", "optional, not fitted"),
}
FRONT_RIGHT = {
    ("TXD0", "RXD0", "GND"): ("TEST PADS", "TXD0, RXD0, GND"),      # one label, with its line to the last pad
    "red": ("STATUS LED", "set by the firmware"),
    "TLV75733PDBVR": ("3.3 V", "regulator"),
    "DMP2035U": ("SOFT POWER", "on/off transistor"),
}
BOTTOM_LABELS = {
    "BOOT": ("BOOT", "button"),
    "TYPE-C-31-M-12": ("USB-C", "charge and data"),
    "RESET": ("RESET", "button"),
}

SCALE = 20                                   # picture pixels per mm
SIDE, TOP, BOTTOM = 470, 60, 190             # space around the board and module, in pixels
LEADER = 64
GAP = 88                                     # least distance between two labels on one side of the front
BG, INK, MUTED, LINE = (228, 233, 239), (31, 35, 40), (89, 99, 110), (9, 105, 218)


def font(name, size):
    return ImageFont.truetype(str(FONTS / name), size)


def footprints(text):
    """{value: (reference, x, y)} for every footprint, in the board file's millimetres."""
    found = {}
    for block in re.split(r"\n\t\(footprint ", text)[1:]:
        at = re.search(r"\n\t\t\(at ([-\d.]+) ([-\d.]+)", block)
        ref = re.search(r'\(property "Reference" "([^"]*)"', block)
        value = re.search(r'\(property "Value" "([^"]*)"', block)
        found.setdefault(value[1], []).append((ref[1], float(at[1]), float(at[2])))
    return found


def render(folder, name, text, project, quality, side):
    board = folder / f"{name}.kicad_pcb"
    board.write_text(text, encoding="utf-8", newline="")
    if project.exists():
        shutil.copy(project, folder / f"{name}.kicad_pro")
    png = folder / f"{name}.png"
    subprocess.run([CLI, "pcb", "render", "--side", side, "-w", "2400", "-h", "2400", "--zoom", "0.8", "--quality", quality,
                    "--background", "transparent", "-o", str(png), str(board)], check=True, stdout=subprocess.DEVNULL)
    return Image.open(png).convert("RGBA")


def solid_box(image):
    return image.getchannel("A").point(lambda a: 255 if a > 128 else 0).getbbox()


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
    outline = yaml.safe_load((ROOT / "board.yaml").read_text(encoding="utf-8"))["outline"]
    width, height, (ox, oy) = outline["w"], outline["h"], outline["kicad_origin"]

    text = board.read_text(encoding="utf-8")
    parts = footprints(text)
    for missing in NO_MODEL:
        text = text.replace("/" + missing, "/" + STAND_IN)
    bare, removed = re.subn(r'\n\t\t\(model ".*?\n\t\t\)', "", text, flags=re.S)
    assert removed and "(model " not in bare, "could not remove every 3D model for the measuring picture"

    with tempfile.TemporaryDirectory() as tmp:
        project = board.with_suffix(".kicad_pro")
        full = render(Path(tmp), "full", text, project, "high", side)
        x0, y0, x1, y1 = solid_box(render(Path(tmp), "bare", bare, project, "basic", side))
    px, py = (x1 - x0) / width, (y1 - y0) / height
    assert abs(px / py - 1) < 0.005, f"the measured scales disagree: {px:.3f} and {py:.3f} px/mm"

    # Keep the solid pixels. The rest is the floor shadow KiCad draws around the board.
    alpha = full.getchannel("A")
    full.putalpha(alpha.point(lambda a: max(0, (a - 200) * 255 // 55)))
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
            if isinstance(key, tuple):
                first, (last, x, y) = only(key[0])[0], only(key[-1])
                ref = f"{first} to {last}"
            else:
                ref, x, y = only(key)
            rows.append((*to_page(x, y), name, f"{ref}: {detail}"))
        rows.sort(key=lambda row: row[1])
        edge = SIDE - 10 if left else page.width - SIDE + 10
        for (x, y, name, detail), level in zip(rows, spread([row[1] for row in rows])):
            line = [(x, y), (edge, y), (caption(left, level, name, detail), level)]
            draw.line(line, fill=BG, width=7, joint="curve")        # a pale edge, so the line shows up on the board
            draw.ellipse((x - 9, y - 9, x + 9, y + 9), fill=BG)
            draw.line(line, fill=LINE, width=3, joint="curve")
            dot(x, y)

    if front:
        part_labels(True, FRONT_LEFT)
        part_labels(False, FRONT_RIGHT)
    else:
        for value, (name, detail) in BACK_LABELS.items():
            ref, x, y = only(value)
            side_label(*to_page(x, y), name, f"{ref}: {detail}")

    for value, (name, detail) in BOTTOM_LABELS.items():
        ref, x, _ = only(value)
        cx = to_page(x, 0)[0]
        col = solid.crop((round(cx) - SIDE, 0, round(cx) - SIDE + 1, cut.height)).point(lambda a: 255 if a > 128 else 0)
        edge, end = TOP + col.getbbox()[3], page.height - BOTTOM + LEADER
        draw.line((cx, edge, cx, end), fill=LINE, width=3)
        dot(cx, edge)
        draw.text((cx, end + 6), name, font=big, fill=INK, anchor="ma")
        if front and value == "TYPE-C-31-M-12":
            detail = "on the back"
        draw.text((cx, end + 50), f"{ref}: {detail}", font=small, fill=MUTED, anchor="ma")

    # The antenna is the part of the module past the top edge of the board
    ref, x, _ = only(MODULE)
    top_edge = to_page(x, oy - height / 2)[1]
    side_label(page.width - SIDE, (TOP + top_edge) / 2, "ANTENNA", f"{ref}: keep metal away")

    out.parent.mkdir(parents=True, exist_ok=True)
    page.convert("RGB").save(out, optimize=True)
    print(f"{out.relative_to(ROOT)}: {page.width} x {page.height}, {out.stat().st_size / 1e6:.2f} MB, "
          f"measured {px:.2f} x {py:.2f} px/mm, from {board.name}")


def main(board=BOARD):
    picture(Path(board), "top", IMAGES / "board-front.png")
    picture(Path(board), "bottom", IMAGES / "board-connectors.png")


if __name__ == "__main__":
    main(*sys.argv[1:])
