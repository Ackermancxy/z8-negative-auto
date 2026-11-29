from pathlib import Path
from struct import pack
from sys import argv

from PIL import Image

kind = int(argv[2]) if len(argv) > 2 else 0
image = Image.new("RGB", (192, 128))
for y in range(image.height):
    for x in range(image.width):
        grain = (x * 137 + y * 47 + x * y * 19) % 7 - 3
        darkness = ((x * 23 + y * 11) // 300) % 14
        if x < 5 or x >= 187:
            rgb = (18, 18, 18)
        elif x < 27 or x >= 164:
            rgb = (231, 179, 125) if not kind else (218, 158, 99)
        elif 40 < x < 52 and 25 < y < 37:
            rgb = (255, 250, 240)
        else:
            rgb = (153 - 6 * darkness, 118 - 5 * darkness, (85 if not kind else 73) - 4 * darkness)
        image.putpixel((x, y), tuple(max(0, min(255, code + grain)) for code in rgb))

# A genuine baseline JPEG with a capture timestamp and no Exif IFD1 thumbnail.
ifd = pack("<2sHIH", b"II", 42, 8, 1)
ifd += pack("<HHII", 0x132, 2, 20, 26)
ifd += pack("<I", 0)
ifd += f"2026:11:29 11:00:{1 if kind else 2:02d}".encode() + b"\0"
width = int(argv[3]) if len(argv) > 3 else 192
if width != image.width:
    image = image.resize((width, width * 2 // 3))
path = Path(argv[1])
image.save(path, format="JPEG", quality=94, subsampling=2, exif=b"Exif\0\0" + ifd)
# Exercise complete skip/compaction of a 60 KiB APP2 split across reads.
data = path.read_bytes()
payload = bytes([0xad]) * 60000
path.write_bytes(data[:2] + b"\xff\xe2" + pack(">H", len(payload) + 2) + payload + data[2:])
