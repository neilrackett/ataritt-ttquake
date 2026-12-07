# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

"""sccensus.py PAK LOG...

What each level would ask of a SidecarT's flash, were the cartridge to draw
the 3D view: for the plan of the ROTT Accelerator's level packs, a part
that must be in flash before play, and the rest loaded from the SD card
into a ring of flash the first time it is drawn.

PAK is the game data (PAK0.PAK). Each LOG is a console log (QCONSOLE.LOG)
of a run that loaded one map, said "census MAP" and listed the models
(mcache): tools/census.sh makes them.

For each level, in KB:
- bsp: what every frame walks, so it has to be in flash before play: the
  map's planes, vertices, nodes, leaves, faces, texinfo, edges, surfedges,
  marksurfaces, visibility and submodels, with the brush models it loads
  (ammo boxes). Compact: vertices in three 16-bit eighths of a unit,
  surfedges in 16 bits, planes in 12 bytes, and 20 bytes more a face for
  what the renderer works out from it (extents, texture minimums, a box,
  flags).
- light: the lightmaps.
- tex: the textures without mip 0 (TTQUAKE's view is 160x120 at most,
  where d_mipcap 1 loses little).
- models: the alias models and sprites it loads, but player.mdl, which a
  single player game doesn't draw, with skins at half size.
- raw: all of these as the file has them, mip 0 and full skins included.

Budget: ROTT's packs have 896 KB of flash, of which at least 192 KB stays
a ring for what is loaded from the SD card when first drawn. "preload"
says whether the BSP, the light and the textures fit before play with that
ring left for the models; "ring" is what is left for the light, the
textures and the models if only the BSP is loaded before play.
"""
import re, struct, sys

PACK = 896 * 1024
RING = 192 * 1024

LUMPS = ['entities', 'planes', 'textures', 'vertexes', 'visibility', 'nodes',
         'texinfo', 'faces', 'lighting', 'clipnodes', 'leafs', 'marksurfaces',
         'edges', 'surfedges', 'models']


def read_pak(path):
    data = open(path, 'rb').read()
    ident, dofs, dlen = struct.unpack_from('<4sii', data, 0)
    if ident != b'PACK':
        sys.exit('%s: not a PAK' % path)
    files = {}
    for i in range(dlen // 64):
        name, ofs, ln = struct.unpack_from('<56sii', data, dofs + i * 64)
        files[name.split(b'\0')[0].decode().lower()] = (ofs, ln)
    return data, files


def bsp_sizes(data, ofs):
    """a BSP's render data without mip 0, raw and compact; its textures
    without mip 0; its light; and its mip 0"""
    lumps = [struct.unpack_from('<ii', data, ofs + 4 + 8 * i) for i in range(15)]
    size = {LUMPS[i]: lumps[i][1] for i in range(15)}
    # textures: the mips beyond 0, and the lump's own headers
    tofs = ofs + lumps[2][0]
    mip0 = 0
    if size['textures']:
        n = struct.unpack_from('<i', data, tofs)[0]
        for j in range(n):
            o = struct.unpack_from('<i', data, tofs + 4 + 4 * j)[0]
            if o < 0:
                continue
            w, h = struct.unpack_from('<II', data, tofs + o + 16)
            mip0 += w * h
    render = [k for k in LUMPS if k not in ('entities', 'clipnodes')]
    raw = sum(size[k] for k in render) - mip0
    faces = size['faces'] // 20
    compact = raw - size['vertexes'] // 2 - size['surfedges'] // 2 \
        - size['planes'] // 20 * 8 + faces * 20
    return raw, compact, size['textures'] - mip0, size['lighting'], mip0


def mdl_sizes(data, ofs, ln):
    """an alias model's bytes, and its skins' bytes"""
    h = struct.unpack_from('<4si3f3ff3fiiiiiiiif', data, ofs)
    numskins, sw, sh = h[12], h[13], h[14]
    pos = ofs + struct.calcsize('<4si3f3ff3fiiiiiiiif')
    skins = 0
    for _ in range(numskins):
        group = struct.unpack_from('<i', data, pos)[0]
        pos += 4
        if group == 0:
            skins += sw * sh
            pos += sw * sh
        else:
            n = struct.unpack_from('<i', data, pos)[0]
            pos += 4 + 4 * n + n * sw * sh
            skins += n * sw * sh
    return ln, skins


def census(log):
    """the map a census run loaded, and the models it listed"""
    text = open(log, 'rb').read().decode('latin-1')
    m = re.search(r'census (\S+)', text)
    if not m:
        sys.exit('%s: no "census MAP" line' % log)
    names = re.findall(r'^\s*\S+ : (\S+)', text[m.end():], re.M)
    return m.group(1).lower(), [n.lower() for n in names]


def kb(n):
    return '%5d' % ((n + 1023) // 1024)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    data, files = read_pak(sys.argv[1])
    print('level    bsp  light  tex  models    raw  preload  ring')
    for log in sys.argv[2:]:
        level, names = census(log)
        world = 'maps/%s.bsp' % level
        if world not in files:
            sys.exit('%s: no %s in %s' % (log, world, sys.argv[1]))
        bsp = light = tex = models = 0
        raw = 0
        for n in dict.fromkeys([world] + names):
            if n.startswith('*') or n == 'progs/player.mdl' or n not in files:
                continue
            ofs, ln = files[n]
            if n.endswith('.bsp'):
                r, c, t, l, m0 = bsp_sizes(data, ofs)
                bsp += c - t - l
                light += l
                tex += t
                raw += r + m0
            elif n.endswith('.mdl'):
                ln, skins = mdl_sizes(data, ofs, ln)
                models += ln - skins + skins // 4
                raw += ln
            else:
                models += ln
                raw += ln
        preload = bsp + light + tex <= PACK - RING
        print('%-6s %s  %s %s  %s  %s  %-7s %s' % (
            level, kb(bsp), kb(light), kb(tex), kb(models), kb(raw),
            'yes' if preload else 'no', kb(PACK - bsp)))

main()
