#!/usr/bin/env python3
"""Draw the Russian, Ukrainian and Belarusian chat letters into the small font and write their slot table.

Run from the repo root: uv run --no-project --with pillow python Tools/make_cyrillic_font.py [--sheet PATH]
It starts from the fonts at ORIGIN, so a re-run gives the same files. Rows from character 128 up are laid out
again with each new letter in a former placeholder slot as wide as the letter; every other slot keeps its pixels.
"""

import argparse
import io
import subprocess
from pathlib import Path

from PIL import Image

ORIGIN = "0dab996d4"  # last commit with the fonts before the Cyrillic letters
FONTS = ("Data/Base.rte/GUIs/Skins/FontSmall.png", "Data/Base.rte/GUIs/Skins/Menus/FontSmall.png")
HEADER = Path("Source/System/NetChatGlyphs.h")
FIRST_FREE = 128  # placeholder slots below this are left alone
INK = {"P": {"#": 254, "x": 124, "o": 180}, "RGBA": {"#": (255, 255, 255, 255), "x": (141, 145, 141, 255), "o": (28, 32, 40, 255)}}

LETTERS = [chr(c) for c in range(0x410, 0x450)] + list("ЁёІіЇїЄєҐґЎў")

# Cyrillic letters this font's Latin drawing already reads as.
LOOKALIKES = dict(zip("АВЕКМНОРСТХІаеорсухі", "ABEKMHOPCTXIaeopcyxi"))

# Each letter: its top cell row and its rows, '#' white, 'x' grey, '.' empty. The shadow is added at +1,+1.
# Cell rows: capitals and ascenders 2-6, lower case 3-6, descenders 7-8, marks over capitals row 1.
GLYPHS = {
    "Б": (2, "###/#../##x/#.#/##x"),
    "Г": (2, "###/#../#../#../#.."),
    "Д": (2, ".###/.#.#/.#.#/.#.#/####/#..#"),
    "Ж": (2, "#.#.#/#.#.#/x###x/#.#.#/#.#.#"),
    "З": (2, "##x/..#/.#./..#/##x"),
    "И": (2, "#..#/#..#/#.##/##.#/#..#"),
    "Й": (1, ".##./..../#..#/#.##/##.#/#..#"),
    "Л": (2, ".###/.#.#/.#.#/.#.#/#..#"),
    "П": (2, "###/#.#/#.#/#.#/#.#"),
    "У": (2, "#.#/#.#/x##/..#/##x"),
    "Ф": (2, "..#../x###x/#.#.#/x###x/..#.."),
    "Ц": (2, "#.#/#.#/#.#/#.#/###/..#"),
    "Ч": (2, "#.#/#.#/x##/..#/..#"),
    "Ш": (2, "#.#.#/#.#.#/#.#.#/#.#.#/#####"),
    "Щ": (2, "#.#.#/#.#.#/#.#.#/#.#.#/#####/....#"),
    "Ъ": (2, "##../.#../.##x/.#.#/.##x"),
    "Ы": (2, "#...#/#...#/##x.#/#.#.#/##x.#"),
    "Ь": (2, "#../#../##x/#.#/##x"),
    "Э": (2, "##x/..#/###/..#/##x"),
    "Ю": (2, "#.x#x/#.#.#/###.#/#.#.#/#.x#x"),
    "Я": (2, ".###/#..#/.###/.#.#/#..#"),
    "Ё": (1, "#.#/.../x##/##./#../###"),
    "Є": (2, "x#x/#../##./#../x#x"),
    "Ї": (1, "#.#/.../.#./.#./.#./.#."),
    "Ґ": (1, "..#/###/#../#../#../#.."),
    "Ў": (1, "x#x/.../#.#/x##/..#/##x"),
    "б": (2, ".##/#../##x/#.#/x#x"),
    "в": (3, "##x/##x/#.#/##x"),
    "г": (3, "###/#../#../#.."),
    "д": (3, ".###/.#.#/.#.#/####/#..#"),
    "ж": (3, "#.#.#/#.#.#/x###x/#.#.#"),
    "з": (3, "##x/.#./..#/##x"),
    "и": (3, "#..#/#.##/##.#/#..#"),
    "й": (2, ".##./..../#.##/##.#/#..#"),
    "к": (3, "#.#/##./#.#/#.#"),
    "л": (3, ".###/.#.#/.#.#/#..#"),
    "м": (3, "#...#/##x##/#.#.#/#...#"),
    "н": (3, "#.#/#.#/###/#.#"),
    "п": (3, "###/#.#/#.#/#.#"),
    "т": (3, "###/.#./.#./.#."),
    "ф": (2, "..#../x###x/#.#.#/#.#.#/x###x/..#../..#.."),
    "ц": (3, "#.#/#.#/#.#/###/..#"),
    "ч": (3, "#.#/#.#/x##/..#"),
    "ш": (3, "#.#.#/#.#.#/#.#.#/#####"),
    "щ": (3, "#.#.#/#.#.#/#.#.#/#####/....#"),
    "ъ": (3, "##../.##x/.#.#/.##x"),
    "ы": (3, "#...#/##x.#/#.#.#/##x.#"),
    "ь": (3, "#../##x/#.#/##x"),
    "э": (3, "##x/###/..#/##x"),
    "ю": (3, "#.x#x/###.#/#.#.#/#.x#x"),
    "я": (3, ".###/#..#/.###/#..#"),
    "ё": (1, "#.#/.../x#x/#.#/##./x##"),
    "є": (3, "x#x/##./#../x#x"),
    "ї": (2, "#.#/.../.#./.#./.#."),
    "ґ": (2, "..#/###/#../#../#.."),
    "ў": (2, "x#x/.../#.#/#.#/x##/..#/##x"),
}

SHEET_LINES = [
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
    "abcdefghijklmnopqrstuvwxyz",
    "",
    "Аа Бб Вв Гг Ґґ Дд Ее Ёё Єє Жж Зз Ии Іі Її Йй Кк Лл Мм Нн",
    "Оо Пп Рр Сс Тт Уу Ўў Фф Хх Цц Чч Шш Щщ Ъъ Ыы Ьь Ээ Юю Яя",
    "",
    "MW ЖШЩЫЮФ mw жшщыюфм",
    "",
    "Съешь же ещё этих мягких французских булок",
    "СЪЕШЬ ЖЕ ЕЩЁ ЭТИХ МЯГКИХ ФРАНЦУЗСКИХ БУЛОК",
    "Їжак і ґава",
    "У Ўладзіміра",
    "The quick brown fox",
]


def scan(im):
    """GUIFont::Load's slot scan: font height and {character: (x, y, w)}; a character draws w - 1 columns."""
    px, (width, height) = im.load(), im.size
    red = px[0, 0]
    font_height = next(y for y in range(1, height) if px[0, y] == red)
    slots, x, y = {}, 1, 0
    for chr_index in range(32, 256):
        w = 0
        while x + w < width and px[x + w, y] != red:
            w += 1
        slots[chr_index] = (x, y, w)
        x += w + 1
        if chr_index % 16 == 15:
            x, y = 1, y + font_height
            if y + font_height > height:
                break
    return font_height, slots


def cell(im, slot, font_height):
    x, y, w = slot
    return w, [im.getpixel((i, j)) for j in range(y, y + font_height) for i in range(x, x + w)]


def glyph_cell(top, rows, ink, background, font_height):
    """A new slot's pixels, w = letter width + shadow column + the column the font never draws."""
    rows = rows.split("/")
    assert len({len(r) for r in rows}) == 1 and top >= 1 and top + len(rows) < font_height, rows
    w = len(rows[0]) + 2
    pixels = [[background] * w for _ in range(font_height)]
    letter = {(i, top + j): ch for j, r in enumerate(rows) for i, ch in enumerate(r) if ch != "."}
    for i, j in letter:
        if (i + 1, j + 1) not in letter:
            pixels[j + 1][i + 1] = ink["o"]
    for (i, j), ch in letter.items():
        pixels[j][i] = ink[ch]
    return w, pixels


def rebuild(im, assignment, width):
    """Copy rows below FIRST_FREE, lay out the rows from FIRST_FREE up again with the new letters' slots."""
    font_height, slots = scan(im)
    mode = "P" if im.mode == "P" else "RGBA"
    red, background = im.getpixel((0, 0)), im.getpixel((im.width - 1, 0))
    out = Image.new(im.mode, (width, im.height), background)
    if mode == "P":
        out.putpalette(im.getpalette())
    first_row_y = slots[FIRST_FREE][1]
    out.paste(im.crop((0, 0, im.width, first_row_y)), (0, 0))
    out.paste(im.crop((0, slots[255][1] + font_height, im.width, im.height)), (0, slots[255][1] + font_height))
    for row_start in range(FIRST_FREE, 256, 16):
        y = slots[row_start][1]
        old_end = slots[row_start + 15][0] + slots[row_start + 15][2]
        # A last slot that runs to the edge has no marker after it; the rebuilt row gives it one at the same place.
        tail = [im.getpixel((i, j)) for i in range(old_end + 1, im.width) for j in range(y, y + font_height)]
        assert all(p == background for p in tail), f"pixels after the last slot of row {row_start}"
        out.putpixel((0, y), red)
        x = 1
        for c in range(row_start, row_start + 16):
            if c in assignment:
                w, pixels = glyph_cell(*GLYPHS[assignment[c]], INK[mode], background, font_height)
                for j, row in enumerate(pixels):
                    for i, p in enumerate(row):
                        out.putpixel((x + i, y + j), p)
            else:
                ox, oy, w = slots[c]
                out.paste(im.crop((ox, oy, ox + w, oy + font_height)), (x, y))
            out.putpixel((x + w, y), red)
            x += w + 1
    return out


def row_width(assignment, slots, row_start):
    widths = [len(GLYPHS[assignment[c]][1].split("/")[0]) + 2 if c in assignment else slots[c][2] for c in range(row_start, row_start + 16)]
    return 1 + sum(w + 1 for w in widths)


def render(im, table, lines, scale, background=(84, 92, 100)):
    """Draw text the way GUIFont::Draw does: each slot's w - 1 columns, pen advances w - 1, kerning 0."""
    font_height, slots = scan(im)
    rgba = im.convert("RGBA")
    key = rgba.getpixel((im.width - 1, 0))
    codes = [[ord(ch) if ord(ch) < 127 else table[ch] for ch in line] for line in lines]
    width = max(sum(slots[c][2] - 1 for c in line) for line in codes) + 8
    sheet = Image.new("RGBA", (width, font_height * len(lines) + 8), background)
    for n, line in enumerate(codes):
        pen = 4
        for c in line:
            x, y, w = slots[c]
            for j in range(font_height):
                for i in range(w - 1):
                    p = rgba.getpixel((x + i, y + j))
                    if p != key:
                        sheet.putpixel((pen + i, 4 + n * font_height + j), p)
            pen += w - 1
    return sheet.resize((sheet.width * scale, sheet.height * scale), Image.NEAREST)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--sheet", default="/tmp/cyrillic_sheet.png", help="where to write the enlarged review sheet")
    args = parser.parse_args()

    originals = [Image.open(io.BytesIO(subprocess.check_output(["git", "show", f"{ORIGIN}:{path}"]))) for path in FONTS]
    scans = [scan(im) for im in originals]
    placeholders = []
    for im, (font_height, slots) in zip(originals, scans):
        box = cell(im, slots[127], font_height)
        placeholders.append({c for c in range(FIRST_FREE, 256) if cell(im, slots[c], font_height) == box})
    free = sorted(set.intersection(*placeholders))

    assert set(LOOKALIKES) | set(GLYPHS) == set(LETTERS) and not set(LOOKALIKES) & set(GLYPHS) and len(LETTERS) == 76
    drawn = sorted(GLYPHS)
    assert len(drawn) <= len(free), "not enough placeholder slots"
    assignment = dict(zip(free, drawn))
    table = {letter: ord(latin) for letter, latin in LOOKALIKES.items()} | {letter: c for c, letter in assignment.items()}
    assert len(set(assignment)) == len(assignment) == len(drawn) and all(c in free for c in assignment)

    width = max(max(row_width(assignment, slots, r) for r in range(FIRST_FREE, 256, 16)) for _, slots in scans)
    width = max([width] + [im.width for im in originals])
    for path, im, (font_height, slots) in zip(FONTS, originals, scans):
        new = rebuild(im, assignment, width)
        new_height, new_slots = scan(new)
        assert new.height == im.height and new.mode == im.mode and new_height == font_height
        assert new.mode != "P" or new.getpalette() == im.getpalette()
        assert new.getpixel((new.width - 1, 0)) == im.getpixel((im.width - 1, 0)) and new.getpixel((0, 0)) == im.getpixel((0, 0))
        for c in range(32, 256):
            if c in assignment:
                assert new_slots[c][2] == len(GLYPHS[assignment[c]][1].split("/")[0]) + 2, (path, c)
            else:
                assert cell(new, new_slots[c], font_height) == cell(im, slots[c], font_height), (path, c)
        new.save(path, **{k: im.info[k] for k in ("icc_profile", "exif", "dpi") if k in im.info})
        reread = Image.open(path)
        assert reread.mode == im.mode and reread.tobytes() == new.tobytes()
        assert reread.mode != "P" or reread.getpalette() == im.getpalette()
        print(f"{path}: {im.width}x{im.height} -> {reread.width}x{reread.height} {reread.mode}, 76 letters, other 168 slots unchanged")

    entries = "\n".join(f"\t\t{{U'\\u{ord(letter):04X}', {table[letter]}}}," for letter in sorted(table))
    HEADER.write_text(
        "// Generated by Tools/make_cyrillic_font.py. Do not edit by hand.\n"
        "// The small font's character index for each chat letter outside ASCII; a lookalike uses its Latin letter.\n"
        "#pragma once\n\n#include <utility>\n\nnamespace RTE {\n"
        f"\tinline constexpr std::pair<char32_t, unsigned char> c_ChatGlyphSlots[{len(table)}] = {{\n{entries}\n\t}};\n}} // namespace RTE\n")

    render(Image.open(FONTS[0]), table, SHEET_LINES, 6).save(args.sheet)
    print(f"slots: {' '.join(f'{letter}{table[letter]}' for letter in LETTERS)}")
    print(f"sheet: {args.sheet}")


if __name__ == "__main__":
    main()
