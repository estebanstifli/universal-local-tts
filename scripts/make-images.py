#!/usr/bin/env python3
"""Makes the pictures of the project from the drawing of its mascot. Needs Pillow and, for the
banner, Chrome. What it writes is committed: run it only after changing the drawing or the banner.

    python scripts/make-images.py [--mascot <new drawing.png>] [--chrome <chrome.exe>]

--mascot replaces apps/desktop/assets/mascot.png with a drawing on a transparent background.
"""
import argparse
import pathlib
import subprocess
import tempfile

from PIL import Image, ImageDraw

REPO = pathlib.Path(__file__).resolve().parent.parent
ASSETS = REPO / "apps/desktop/assets"
IMAGES = REPO / "docs/images"


def squared(picture, size):
    """The drawing without its empty margins, centered in a square."""
    picture = picture.crop(picture.getchannel("A").point(lambda a: 255 if a > 8 else 0).getbbox())
    picture.thumbnail((size, size), Image.LANCZOS)
    square = Image.new("RGBA", (size, size))
    square.paste(picture, ((size - picture.width) // 2, (size - picture.height) // 2))
    return square


def small_icon(size):
    """The plain bubble of apps/desktop/src/ui/icons.cpp, for sizes where a face is a blur."""
    unit = 32  # drawn on 16 units, large, and reduced
    picture = Image.new("RGBA", (16 * unit, 16 * unit))
    draw = ImageDraw.Draw(picture)
    blue = (0x1F, 0x6F, 0xEB, 255)
    draw.rounded_rectangle([1 * unit, 1.5 * unit, 15 * unit, 12 * unit], 3 * unit, fill=blue)
    draw.polygon([(4 * unit, 11.5 * unit), (3.5 * unit, 15 * unit), (8 * unit, 11.5 * unit)], fill=blue)
    for i, height in enumerate((3.5, 6.5, 4.5)):
        x = 4.4 + i * 2.8
        box = [x * unit, (6.75 - height / 2) * unit, (x + 1.7) * unit, (6.75 + height / 2) * unit]
        draw.rounded_rectangle(box, 0.85 * unit, fill="white")
    return picture.resize((size, size), Image.LANCZOS)


def banner(chrome, dark, output):
    html = (IMAGES / "banner.html").read_text(encoding="utf-8")
    html = html.replace("../../apps/desktop/assets/", ASSETS.as_uri() + "/")
    if dark:
        html = html.replace('<html lang="en">', '<html lang="en" class="dark">')
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        folder = pathlib.Path(folder)
        (folder / "banner.html").write_text(html, encoding="utf-8")
        shot = folder / "shot.png"
        subprocess.run([chrome, "--headless=new", f"--user-data-dir={folder / 'profile'}", "--no-first-run",
                        "--hide-scrollbars", "--force-device-scale-factor=2", "--window-size=1280,640",
                        f"--screenshot={shot}", (folder / "banner.html").as_uri()],
                       check=True, timeout=60, capture_output=True)
        Image.open(shot).convert("RGB").resize((1280, 640), Image.LANCZOS).save(output, optimize=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--mascot")
    parser.add_argument("--chrome", default="C:/Program Files/Google/Chrome/Application/chrome.exe")
    arguments = parser.parse_args()

    if arguments.mascot:
        squared(Image.open(arguments.mascot).convert("RGBA"), 512).save(ASSETS / "mascot.png", optimize=True)
    mascot = Image.open(ASSETS / "mascot.png").convert("RGBA")

    sizes = (16, 20, 24, 32, 40, 48, 64, 128, 256)
    pictures = [small_icon(size) if size < 32 else squared(mascot, size) for size in sizes]
    pictures[-1].save(ASSETS / "utts-reader.ico", sizes=[(size, size) for size in sizes], append_images=pictures[:-1])

    banner(arguments.chrome, False, IMAGES / "banner-light.png")
    banner(arguments.chrome, True, IMAGES / "banner-dark.png")


if __name__ == "__main__":
    main()
