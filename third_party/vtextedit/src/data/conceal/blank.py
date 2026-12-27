"""Regenerate the zero-advance font used for source-preserving inline layout with fontTools."""
from pathlib import Path
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen
font = FontBuilder(1000, isTTF=True)
names = [".notdef", "blank"]
font.setupGlyphOrder(names)
font.setupCharacterMap({i:"blank" for i in range(32,127)})
font.setupGlyf({g:TTGlyphPen(None).glyph() for g in names})
font.setupHorizontalMetrics({g:(0,0) for g in names})
font.setupHorizontalHeader(ascent=700, descent=-200)
font.setupNameTable(dict(familyName="QS Blank",styleName="Regular",psName="QSBlank"))
font.setupOS2(sTypoAscender=700,sTypoDescender=-200,usWinAscent=700,usWinDescent=200)
font.setupPost()
font.font.recalcTimestamp = False
font.font["head"].created = font.font["head"].modified = 3600000000
font.save(Path(__file__).with_name("blank.ttf"))
