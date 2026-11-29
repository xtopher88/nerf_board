"""Makes the README picture: the connector side (the back), with each connector named outside its edge.

Run from the project folder with kicad_builder's Python (it has Pillow):
    C:\\Projects\\AI_Design\\kicad_builder\\.venv\\Scripts\\python.exe -B -m tools.readme_image [board.kicad_pcb]

It renders the real board unless told otherwise, and writes docs/images/board-connectors.png. It works on a
copy and never changes the board.

Label positions are measured. The same view is rendered without parts, so the edges of that picture are the edges of the
board. Connector positions come from the board file, so labels follow parts that move. A label whose part is missing, or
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
OUT = ROOT / "docs" / "images" / "board-connectors.png"
CLI = r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe"
FONTS = Path(r"C:\Windows\Fonts")

# KiCad has no model for these two packages. This one has the same 3 x 3 mm, 16-pin body. Picture only.
STAND_IN = "TQFN-16-1EP_3x3mm_P0.5mm_EP1.6x1.6mm.step"
NO_MODEL = ("VQFN-16-1EP_3x3mm_P0.5mm_EP1.6x1.6mm.step", "TQFN-16-1EP_3x3mm_P0.5mm_EP1.23x1.23mm.step")

# Value on the board: (label, what it is for). The side and height come from the board.
SIDE_LABELS = {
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
BOTTOM_LABELS = {
    "BOOT": ("BOOT", "button"),
    "TYPE-C-31-M-12": ("USB-C", "charge and data"),
    "RESET": ("RESET", "button"),
}
MODULE = "WROOM-1-N16R8"

SCALE = 20                                   # picture pixels per mm
SIDE, TOP, BOTTOM = 470, 60, 190             # space around the board and module, in pixels
LEADER = 64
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


def render(folder, name, text, project, quality):
    board = folder / f"{name}.kicad_pcb"
    board.write_text(text, encoding="utf-8", newline="")
    if project.exists():
        shutil.copy(project, folder / f"{name}.kicad_pro")
    png = folder / f"{name}.png"
    subprocess.run([CLI, "pcb", "render", "--side", "bottom", "-w", "2400", "-h", "2400", "--zoom", "0.8", "--quality", quality,
                    "--background", "transparent", "-o", str(png), str(board)], check=True, stdout=subprocess.DEVNULL)
    return Image.open(png).convert("RGBA")


def solid_box(image):
    return image.getchannel("A").point(lambda a: 255 if a > 128 else 0).getbbox()


def main(board=BOARD):
    board = Path(board)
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
        full = render(Path(tmp), "full", text, project, "high")
        x0, y0, x1, y1 = solid_box(render(Path(tmp), "bare", bare, project, "basic"))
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
        """Board file millimetres to picture pixels. The back is seen mirrored, so X counts from the right edge."""
        right, top = ox + width / 2, oy - height / 2
        return (SIDE + ((right - x) * px + x0 - bx0) * k, TOP + ((y - top) * py + y0 - by0) * k)

    draw = ImageDraw.Draw(page)
    big, small = font("segoeuib.ttf", 36), font("segoeui.ttf", 25)

    def dot(x, y):
        draw.ellipse((x - 6, y - 6, x + 6, y + 6), fill=LINE)

    def side_label(x, y, name, detail):
        """Label level with y, with its line starting at the outermost solid pixel of that row."""
        row = solid.crop((0, round(y) - TOP, cut.width, round(y) - TOP + 1)).point(lambda a: 255 if a > 128 else 0).getbbox()
        left = x < page.width / 2
        edge = SIDE + (row[0] if left else row[2])
        end = SIDE - LEADER if left else page.width - SIDE + LEADER
        draw.line((edge, y, end, y), fill=LINE, width=3)
        dot(edge, y)
        tx, side = (end - 14, "r") if left else (end + 14, "l")
        draw.text((tx, y + 2), name, font=big, fill=INK, anchor=side + "s")
        draw.text((tx, y + 8), detail, font=small, fill=MUTED, anchor=side + "a")

    def only(value):
        assert len(parts.get(value, [])) == 1, f"expected one part with the value {value!r}, found {parts.get(value)}"
        return parts[value][0]

    for value, (name, detail) in SIDE_LABELS.items():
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
        draw.text((cx, end + 50), f"{ref}: {detail}", font=small, fill=MUTED, anchor="ma")

    # The antenna is the part of the module past the top edge of the board
    ref, x, _ = only(MODULE)
    top_edge = to_page(x, oy - height / 2)[1]
    side_label(page.width - SIDE, (TOP + top_edge) / 2, "ANTENNA", f"{ref}: keep metal away")

    OUT.parent.mkdir(parents=True, exist_ok=True)
    page.convert("RGB").save(OUT, optimize=True)
    print(f"{OUT.relative_to(ROOT)}: {page.width} x {page.height}, {OUT.stat().st_size / 1e6:.2f} MB, "
          f"measured {px:.2f} x {py:.2f} px/mm, from {board.name}")


if __name__ == "__main__":
    main(*sys.argv[1:])
