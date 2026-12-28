# Static Inter weights for a text engine that does not read variable axes.
# uv run --with fonttools tools/fonts.py assets
import sys
from fontTools.subset import Options, Subsetter
from fontTools.ttLib import TTFont
from fontTools.varLib.instancer import instantiateVariableFont

folder = sys.argv[1]
for source, name, weight in [('InterVariable', 'Regular', 400), ('InterVariable', 'Medium', 500), ('InterVariable', 'SemiBold', 600),
                             ('InterVariable', 'Bold', 700), ('InterVariable-Italic', 'Italic', 400), ('InterVariable-Italic', 'BoldItalic', 700)]:
    font = TTFont(f'{folder}/{source}.ttf')
    font = instantiateVariableFont(font, {'wght': weight, 'opsz': 14})
    options = Options()
    options.layout_features = ['kern', 'mark', 'mkmk', 'ccmp', 'calt', 'locl', 'tnum']
    subset = Subsetter(options)
    subset.populate(unicodes=[*range(0x20, 0x600), *range(0x1d00, 0x2c00)])
    subset.subset(font)
    font.save(f'{folder}/Inter-{name}.ttf')
