"""Makes the README's QR codes for the two published web pages (see .github/workflows/pages.yml).

Run from the project folder. It needs segno, which uv fetches for this run only:
    uv run --no-project --with segno python -B -m tools.readme_qr

It writes qr-desktop.png and qr-phone.png to docs/images. Run it again only if the pages move.
"""
from pathlib import Path

import segno

ROOT = Path(__file__).resolve().parents[1]
SITE = "https://xtopher88.github.io/nerf_board/"
CODES = {
    "qr-desktop.png": SITE,                  # web/index.html: profile builder and simulator
    "qr-phone.png": SITE + "phone.html",     # web/phone.html
}


def main():
    for name, url in CODES.items():
        out = ROOT / "docs" / "images" / name
        # Error correction level M, and the standard 4-module quiet zone, so phone cameras read it from a screen or print
        segno.make_qr(url, error="m", boost_error=False).save(out, scale=10, border=4, dark="#000000", light="#ffffff")
        print(f"{out.relative_to(ROOT)}: {url}")


if __name__ == "__main__":
    main()
