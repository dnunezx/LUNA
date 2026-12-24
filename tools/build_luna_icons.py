"""Build LUNA's button and brand atlas and its embedded PS2 UI copy."""

from pathlib import Path
import argparse
import re

from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parents[1]
ATLAS = ROOT / "nhddl/res/gfx/icons/icons.png"
HEADER = ROOT / "nhddl/include/ui/icons.h"
SIZE = 26
KENNEY = ROOT / "assets/kenney-input-prompts"
LUNA_PROMPTS = ROOT / "assets/luna-prompts"


def build_logo() -> None:
    # The original twelve strokes on a 1/16 px grid. Union them before
    # measuring coverage so the corners have the same weight as the stems.
    width, height, scale = 104, 16, 16
    inset, stroke = 2, 38
    right, bottom = 20 * scale - inset, height * scale - inset
    middle = (height * scale - stroke) // 2
    mask = [bytearray(width * scale) for _ in range(height * scale)]

    def bar(x: int, y: int, end_x: int, end_y: int) -> None:
        for row in mask[y:end_y]:
            row[x:end_x] = b"\x01" * (end_x - x)

    for i, letter in enumerate("LUNA"):
        left = i * 28 * scale  # 20 px letters with 8 px gaps
        x1, x2 = left + inset, left + right
        if letter in "LU":
            bar(x1, inset, x1 + stroke, bottom)
            bar(x1, bottom - stroke, x2, bottom)
            if letter == "U":
                bar(x2 - stroke, inset, x2, middle + stroke)
        else:
            bar(x1, inset, x2, inset + stroke)
            bar(x2 - stroke, inset, x2, bottom)
            bar(x1, middle, x1 + stroke, bottom)
            if letter == "A":
                bar(x1, middle, x2, middle + stroke)

    alpha = []
    area = scale * scale
    for y in range(0, height * scale, scale):
        for x in range(0, width * scale, scale):
            hits = sum(sum(row[x:x + scale]) for row in mask[y:y + scale])
            alpha.append((hits * 255 + area // 2) // area)
    rows = ["    " + ", ".join(f"{a:3d}" for a in alpha[i:i + 26]) + ","
            for i in range(0, len(alpha), 26)]
    header = ("#ifndef LUNA_WORDMARK_H\n#define LUNA_WORDMARK_H\n\n"
              "// Original LUNA strokes, aligned to the native header grid. Each byte is\n"
              "// linear coverage (0..255) in row-major order. Stroke weight is 2 3/8 px.\n"
              f"enum {{ LUNA_WORDMARK_WIDTH = {width}, LUNA_WORDMARK_HEIGHT = {height} }};\n"
              "static const unsigned char LUNA_WORDMARK_ALPHA[] = {\n" +
              "\n".join(rows) + "\n};\n\n#endif\n").encode()
    target = ROOT / "nhddl/include/ui/luna_wordmark.h"
    if not target.exists() or target.read_bytes() != header:
        target.write_bytes(header)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--logo-only", "--game-options-logo-only", action="store_true")
    args = parser.parse_args()
    build_logo()
    if args.logo_only:
        return
    atlas = Image.new("RGBA", (128, 128))
    for name, x in (("circle", 0), ("cross", 27), ("square", 54), ("triangle", 81)):
        icon = Image.open(ROOT / f"assets/playstation-buttons/{name}.png").convert("RGBA")
        atlas.paste(icon, (x, 0))
    for name, x, y in (
        ("playstation_trigger_l1_outline", 0, 28),
        ("playstation_trigger_r1_outline", 27, 28),
        ("playstation_trigger_l2_outline", 54, 28),
        ("playstation_trigger_r2_outline", 81, 28),
        ("playstation_dpad", 54, 56),
        ("playstation_button_l3_outline", 0, 84),
        ("playstation_button_r3_outline", 27, 84),
    ):
        icon = Image.open(KENNEY / f"{name}.png").convert("RGBA")
        atlas.paste(icon.resize((SIZE, SIZE), Image.Resampling.LANCZOS), (x, y))
    # The right sprite on the LUNA shoulder sheet is the rounded More prompt.
    # Pack its white ink as coverage, leaving the PS1 chord's trigger intact.
    with Image.open(LUNA_PROMPTS / "shoulder-buttons.png") as sheet:
        ink = sheet.crop((1000, 132, 1541, 733)).convert("L").point(lambda v: 255 if v >= 128 else 0)
    quick_r2 = Image.new("RGBA", (18, 20), "white")
    quick_r2.putalpha(ink.resize(quick_r2.size, Image.Resampling.LANCZOS))
    atlas.paste(quick_r2, (54 + (SIZE - quick_r2.width) // 2, 84 + (SIZE - quick_r2.height) // 2))
    # Original NHDDL Start and Select artwork, kept at its native 22 x 12 size.
    for name, x in (("select", 0), ("start", 27)):
        icon = Image.open(LUNA_PROMPTS / f"{name}.png").convert("RGBA")
        atlas.paste(icon, (x, 56))
    ImageDraw.Draw(atlas).ellipse((81, 56, 90, 65), fill=(0, 184, 209, 255))
    # The official wordmark fits below the controls without enlarging the atlas.
    logo = Image.open(ROOT / "nhddl/res/gfx/luna-logo-white.png").convert("RGBA")
    logo = logo.resize((112, 17), Image.Resampling.LANCZOS)
    # Keep transparent RGB white so filtering cannot darken the thin strokes.
    logo_white = Image.new("RGBA", logo.size, (255, 255, 255, 0))
    logo_white.putalpha(logo.getchannel("A"))
    atlas.paste(logo_white, (0, 111))
    atlas.save(ATLAS)

    data = ATLAS.read_bytes()
    original = HEADER.read_bytes()
    eol = b"\r\n" if b"\r\n" in original else b"\n"
    rows = [b"    " + b", ".join(b"0x%02x" % byte for byte in data[i:i + 16]) + b","
            for i in range(0, len(data), 16)]
    replacement = (b"unsigned int SIZE_ICONS_PNG = " + str(len(data)).encode() + b";" + eol +
                   b"unsigned char ICONS_PNG[] __attribute__((aligned(16))) = {" + eol +
                   eol.join(rows) + eol + b"};")
    pattern = (rb"unsigned int SIZE_ICONS_PNG = \d+;\r?\n"
               rb"unsigned char ICONS_PNG\[\] __attribute__\(\(aligned\(16\)\)\) = \{\r?\n"
               rb".*?\r?\n\};")
    updated, count = re.subn(pattern, lambda _: replacement, original, flags=re.S)
    if count != 1:
        raise RuntimeError("Could not find the embedded icon PNG in icons.h")
    HEADER.write_bytes(updated)


if __name__ == "__main__":
    main()
