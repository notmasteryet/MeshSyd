#!/usr/bin/env python3
"""Add glyphs to a font .c that tools/mkfont.py made, leaving its other glyphs byte for byte as they are.

    python tools/addglyph.py <font.ttf> <size_px> <ranges> <font.c>

Regenerating a whole font with newer Pillow / FreeType can move older glyphs by a pixel; this appends only the
new ones (bitmap, glyph descriptor, one cmap range each). LVGL searches the cmaps in turn, so their order doesn't
matter, and tools/mkfonts_hd.sh reads the ranges back from the file (sorted) for the 2x / 3x fonts.

The CYD icon fonts (ui/fonts/icons_14.c, icons_18.c) came from fa5.ttf: Font Awesome 5.15.4 Free Solid with the
Brands Bluetooth glyph (U+F294) merged in; a new icon is a Solid one, so fa-solid-900.ttf does.
"""
import os, re, subprocess, sys, tempfile

def main():
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    ttf, size, spec, path = sys.argv[1], int(sys.argv[2]), sys.argv[3], sys.argv[4]
    src = open(path).read()
    have = {int(a) + k for a, n in re.findall(r'range_start = (\d+), \.range_length = (\d+)', src) for k in range(int(n))}

    with tempfile.TemporaryDirectory() as d:
        tmp = os.path.join(d, 'new.c')
        subprocess.run([sys.executable, os.path.join(os.path.dirname(__file__), 'mkfont.py'), ttf, str(size), 'new', spec, tmp],
                       check=True, stdout=subprocess.DEVNULL)
        new = open(tmp).read()

    def block(s, name):   # the body of `name[] = { ... };`
        m = re.search(r'%s\[\] = \{\n(.*?)\n\};' % name, s, re.S)
        return m
    nb = block(new, 'glyph_bitmap')
    new_bytes = re.findall(r'0x[0-9a-f]{2}', nb.group(1)) if nb else []
    new_dsc = re.findall(r'\{\.bitmap_index = (\d+), (.*?)\},', block(new, 'glyph_dsc').group(1))[1:]   # skip id 0
    new_cmaps = re.findall(r'\{\.range_start = (\d+), \.range_length = (\d+), \.glyph_id_start = (\d+),(.*?)\},',
                           block(new, 'cmaps').group(1))

    ob = block(src, 'glyph_bitmap')
    base = len(re.findall(r'0x[0-9a-f]{2}', ob.group(1)))
    od = block(src, 'glyph_dsc')
    gid0 = len(re.findall(r'\{\.bitmap_index', od.group(1)))   # next glyph id (id 0 included in the count)

    # one cmap range per new codepoint, in the order mkfont emitted the glyphs
    cps = []
    for start, length, first, _ in new_cmaps:
        cps += [int(start) + k for k in range(int(length))]
    keep = [i for i, cp in enumerate(cps) if cp not in have]
    if not keep:
        print('%s: nothing to add' % path); return

    # bitmap: each kept glyph's bytes, from its index to the next glyph's
    starts = [int(i) for i, _ in new_dsc] + [len(new_bytes)]
    add_bytes, add_dsc, add_cmaps = [], [], []
    for n, i in enumerate(keep):
        a, b = starts[i], starts[i + 1]
        add_dsc.append('    {.bitmap_index = %d, %s},' % (base + len(add_bytes), new_dsc[i][1]))
        add_bytes += new_bytes[a:b]
        add_cmaps.append('    {.range_start = %d, .range_length = 1, .glyph_id_start = %d, .unicode_list = NULL, '
                         '.glyph_id_ofs_list = NULL, .list_length = 0, .type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY},'
                         % (cps[i], gid0 + n))

    lines = ['    ' + ', '.join(add_bytes[k:k + 24]) + ',' for k in range(0, len(add_bytes), 24)]
    out = src[:ob.end(1)] + ('\n' + '\n'.join(lines) if lines else '') + src[ob.end(1):]
    od = block(out, 'glyph_dsc')
    out = out[:od.end(1)] + '\n' + '\n'.join(add_dsc) + out[od.end(1):]
    oc = block(out, 'cmaps')
    out = out[:oc.end(1)] + '\n' + '\n'.join(add_cmaps) + out[oc.end(1):]
    out, n = re.subn(r'\.cmap_num = (\d+)', lambda m: '.cmap_num = %d' % (int(m.group(1)) + len(keep)), out)
    assert n == 1
    open(path, 'w').write(out)
    print('%s: added %s' % (path, ', '.join('U+%04X' % cps[i] for i in keep)))

if __name__ == '__main__':
    main()
