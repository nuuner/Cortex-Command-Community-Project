"""Turns the game's small bitmap font into font.woff2 for the page. Run: uv run --no-project --with pillow --with fonttools --with brotli python Web/font.py"""
from pathlib import Path

from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
from PIL import Image

web = Path(__file__).parent
image = Image.open(web.parent / 'Data/Base.rte/GUIs/Skins/FontSmall.png').convert('RGB')
SEPARATOR, INK, SHADE = image.getpixel((0, 0)), (255, 255, 255), (141, 145, 141)
ROWS, PIXEL, BASELINE = 10, 100, 7  # Rows per line of text, font units per pixel, rows above the baseline.

glyphs, widths, names = {'.notdef': TTGlyphPen(None).glyph()}, {'.notdef': (500, 0)}, {}
for line in range(6):  # Same layout as in GUIFont::Load: 16 characters a line from the space on, with separators between them.
    x = 1
    for code in range(32 + line * 16, min(48 + line * 16, 127)):
        width = next(w for w in range(image.width) if image.getpixel((x + w, line * ROWS)) == SEPARATOR)
        pen = TTGlyphPen(None)
        for row in range(ROWS):
            for column in range(width):
                pixel = image.getpixel((x + column, line * ROWS + row))
                if pixel == INK or pixel == SHADE and code == ord('U'):  # Without its shaded corners it reads as a V.
                    left, top = column * PIXEL, (BASELINE - row) * PIXEL
                    pen.moveTo((left, top))
                    for point in ((left + PIXEL, top), (left + PIXEL, top - PIXEL), (left, top - PIXEL)):
                        pen.lineTo(point)
                    pen.closePath()
        names[code] = f'c{code}'
        glyphs[names[code]] = pen.glyph()
        widths[names[code]] = ((width - 1) * PIXEL, 0)
        x += width + 1

font = FontBuilder(ROWS * PIXEL, isTTF=True)
font.setupGlyphOrder(list(glyphs))
font.setupCharacterMap(names)
font.setupGlyf(glyphs)
font.setupHorizontalMetrics({name: (width, getattr(font.font['glyf'][name], 'xMin', 0)) for name, (width, _) in widths.items()})
# One row lower than the real line, so that capitals sit in the middle.
font.setupHorizontalHeader(ascent=8 * PIXEL, descent=-2 * PIXEL)
font.setupOS2(sTypoAscender=8 * PIXEL, sTypoDescender=-2 * PIXEL, sTypoLineGap=0, usWinAscent=8 * PIXEL, usWinDescent=2 * PIXEL)
font.setupNameTable({'familyName': 'Cortex Small', 'styleName': 'Regular'})
font.setupPost()
font.font.flavor = 'woff2'
font.save(web / 'font.woff2')
