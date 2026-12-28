# Builds the icon font and its name table from assets/icons.json.
# uv run --with fonttools --with skia-pathops tools/icons.py assets/icons.json OUT.ttf OUT.blood
import json, re, sys
import xml.etree.ElementTree as ET
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.svgLib.path.shapes import PathBuilder
from fontTools.svgLib.path import parse_path
from pathops import Path, LineCap, LineJoin, union

source, font_file, table_file = sys.argv[1:]
icons = json.load(open(source))
EM = 2048
cap = {'round': LineCap.ROUND_CAP, 'square': LineCap.SQUARE_CAP}
join = {'round': LineJoin.ROUND_JOIN, 'bevel': LineJoin.BEVEL_JOIN}

def outline(svg):
    root = ET.fromstring(svg)
    size = float(root.get('viewBox').split()[2])
    shapes = []
    def walk(node, inherited):
        style = {**inherited, **{k: v for k, v in node.attrib.items() if k.startswith('stroke') or k in ('fill', 'fill-rule')}}
        tag = node.tag.split('}')[-1]
        if tag not in ('svg', 'g', 'title'):
            builder = PathBuilder()
            builder.add_path_from_element(node)
            for data in builder.paths:
                path = Path()
                parse_path(data, path.getPen(glyphSet=None))
                if style.get('fill', 'black') != 'none':
                    solid = Path(path)
                    solid.simplify(fix_winding=True)
                    shapes.append(solid)
                if style.get('stroke', 'none') != 'none':
                    path.stroke(float(style.get('stroke-width', 1)), cap.get(style.get('stroke-linecap'), LineCap.BUTT_CAP),
                                join.get(style.get('stroke-linejoin'), LineJoin.MITER_JOIN), 4)
                    path.convertConicsToQuads()
                    path.simplify(fix_winding=True)
                    shapes.append(path)
        for child in node: walk(child, style)
    walk(root, {})
    whole = Path()
    union(shapes, whole.getPen(glyphSet=None))
    return whole, size

glyphs = {'.notdef': TTGlyphPen(None).glyph()}
names, codes = ['.notdef'], {}
for at, name in enumerate(sorted(icons)):
    path, size = outline(icons[name])
    pen = TTGlyphPen(None)
    scale = EM / size
    path.draw(TransformPen(Cu2QuPen(pen, 1, reverse_direction=False), (scale, 0, 0, -scale, 0, EM)))
    glyph = 'i%d' % at
    glyphs[glyph] = pen.glyph()
    names.append(glyph)
    codes[0xe000 + at] = glyph
font = FontBuilder(EM, isTTF=True)
font.setupGlyphOrder(names)
font.setupCharacterMap(codes)
font.setupGlyf(glyphs)
# The side bearing must be the outline's own, or it is drawn from the left edge.
font.setupHorizontalMetrics({name: (EM, getattr(glyphs[name], 'xMin', 0) or 0) for name in names})
font.setupHorizontalHeader(ascent=EM, descent=0)
font.setupNameTable({'familyName': 'Bleeper Icons', 'styleName': 'Regular'})
font.setupOS2(sTypoAscender=EM, sTypoDescender=0, usWinAscent=EM, usWinDescent=0)
font.setupPost()
font.save(font_file)
with open(table_file, 'w') as out:
    out.write('// Made from assets/icons.json by tools/icons.py.\nnamespace bleeper\n\n/// The icon font\'s character for a name.\npriv fn icon_char(name: str) -> str {\n    match name {\n')
    for at, name in enumerate(sorted(icons)):
        out.write('        "%s" => "%s"\n' % (name, chr(0xe000 + at)))
    out.write('        _ => "%s"\n    }\n}\n' % chr(0xe000 + sorted(icons).index('message-circle')))
