from pathlib import Path
import re
import string
import struct
import uuid

from PIL import Image, ImageDraw


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'Resources/Fonts/GoogleSansFlex'


def generate():
    declaration = (ROOT / 'Mu_Basecore/MdeModulePkg/MdeModulePkg.dec').read_text()
    definition = re.search(r'gConsoleFontProtocolGuid\s*=\s*\{(.*?)\}', declaration)[1]
    fields = [int(value, 16) for value in re.findall(r'0x([0-9a-fA-F]+)', definition)]
    guid = uuid.UUID(bytes_le=struct.pack('<IHH8B', *fields))
    resources = (ROOT / 'Platforms/OnePlus/hummerPkg/Include/RAW.inc').read_text().lower()
    if f'file freeform = {guid}' not in resources:
        raise ValueError('Bitmap font resource GUID does not match its protocol')
    header = (ROOT / 'Mu_Basecore/MdeModulePkg/Include/Library/ConsoleFont.h').read_text()
    width = int(re.search(r'#define CONSOLE_FONT_WIDTH\s+(\d+)', header)[1])
    height = int(re.search(r'#define CONSOLE_FONT_HEIGHT\s+(\d+)', header)[1])
    atlas = Image.open(SOURCE / 'ascii.png').convert('L')
    advances = list(map(int, (SOURCE / 'advance.txt').read_text().split()))
    if atlas.size != (95 * 20, height) or len(advances) != 95 or not all(0 < n <= 20 for n in advances):
        raise ValueError('Invalid console glyph atlas')
    menu = ROOT / 'Mu_Basecore/MdeModulePkg/Application/BootMenu'
    labels = re.findall(r'\{ L"([^"]+)"', (menu / 'BootMenu.c').read_text())
    labels += re.findall(r'#language\s+[\w-]+\s+"([^"]+)"', (menu / 'BootMenuStrings.uni').read_text())
    needed = set(''.join(labels) + 'Power Off ?._-():' + string.ascii_letters + string.digits)
    glyphs = {i + 32: atlas.crop((i * 20, 0, i * 20 + advance, height))
              for i, advance in enumerate(advances) if chr(i + 32) in needed}
    directions = {
        0x2500: 'lr', 0x2502: 'ud', 0x250c: 'dr', 0x2510: 'dl',
        0x2514: 'ur', 0x2518: 'ul', 0x251c: 'udr', 0x2524: 'udl',
    }
    symbols = [0x2588, 0x2591, 0x25b2, 0x25bc]
    x, y = width // 2, height // 2
    for code in sorted(set(directions) | set(symbols)):
        bitmap = Image.new('L', (width, height))
        draw = ImageDraw.Draw(bitmap)
        if code in directions:
            ends = {'u': (x, 0), 'd': (x, height - 1), 'l': (0, y), 'r': (width - 1, y)}
            for direction in directions[code]:
                draw.line((x, y, *ends[direction]), fill=255)
        elif code == 0x2588:
            draw.rectangle((0, 0, width - 1, height - 1), fill=255)
        elif code == 0x2591:
            for row in range(0, height, 2):
                for col in range((row // 2) % 2, width, 2):
                    bitmap.putpixel((col, row), 255)
        else:
            dy = 5 if code == 0x25b2 else -5
            draw.polygon(((x, y - dy), (x - 5, y + dy), (x + 5, y + dy)), fill=255)
        glyphs[code] = bitmap
    codes = sorted(glyphs)
    table, alpha = bytearray(), bytearray()
    for code in codes:
        glyph = glyphs[code]
        levels = glyph.point(lambda v: (v + 8) // 17)
        left, top, right, bottom = levels.getbbox() or (0, 0, 0, 0)
        table.extend(struct.pack('<HH6B', code, len(alpha), glyph.width, left, top, right-left, bottom-top, 0))
        values = levels.crop((left, top, right, bottom)).tobytes() if right else b''
        alpha.extend((a << 4) | b for a, b in zip(values[::2], values[1::2] + b'\0'))
    data = struct.pack('<8sHHHH', b'GSF30001', width, height, len(codes), 0) + table + alpha
    output = ROOT / 'Build/font-cache/GoogleSansFlex.bin'
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(data)
    print(f'Google Sans Flex 300: {len(codes)} glyphs, 4-bit alpha, {len(data)} bytes')


if __name__ == '__main__':
    generate()
