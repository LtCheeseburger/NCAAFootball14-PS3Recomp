"""The picture on our Mods tile: game/menus/mods.png as the game wants it, in game/menus/picture.inc, which is compiled into the
program. Run it after the picture changes: python tools\\menu_picture.py (needs Pillow 11.2 or newer). docs/menus.md says what happens to it."""
import io, os, struct, zlib
from PIL import Image

HERE = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'game', 'menus')
SIDE, MARGIN = 256, 3                                            # what most of EA's menu pictures have


def dds(picture):
    """DXT5 with the same head as EA's."""
    b = io.BytesIO(); picture.save(b, 'DDS', pixel_format='DXT5'); blocks = b.getvalue()[128:]
    assert len(blocks) == SIDE * SIDE
    return struct.pack('<4s7I44x2I4s20x5I', b'DDS ', 124, 0x81007, SIDE, SIDE, SIDE * SIDE, 0, 0, 32, 4, b'DXT5', 0x1000, 0, 0, 0, 0) + blocks


def main():
    p = Image.open(os.path.join(HERE, 'mods.png')).convert('RGBA')
    p = p.crop(p.getbbox()); p.thumbnail((SIDE - 2 * MARGIN,) * 2, Image.LANCZOS)
    full = Image.new('RGBA', (SIDE, SIDE)); full.paste(p, ((SIDE - p.width) // 2, (SIDE - p.height) // 2))
    d = dds(full); z = zlib.compress(d, 9)
    with open(os.path.join(HERE, 'picture.inc'), 'w', newline='\n') as f:
        f.write('/* Made by tools/menu_picture.py from mods.png. A DXT5 picture of %d x %d, packed. */\n' % (SIDE, SIDE))
        f.write('enum { menus_picture_bytes = %d };\nstatic const unsigned char menus_picture[%d] = {\n' % (len(d), len(z)))
        for i in range(0, len(z), 40): f.write(','.join(map(str, z[i:i + 40])) + ',\n')
        f.write('};\n')
    print('picture.inc: %d bytes, packed %d' % (len(d), len(z)))


if __name__ == '__main__': main()
