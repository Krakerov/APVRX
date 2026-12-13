# Wrap the ESP32-C6 co-processor image for the P4's c6_fw partition.
#
# esptool refuses to write any file that starts with the ESP image magic
# (0xE9) if its chip id does not match the target (ESP32-P4), so the C6 image
# is stored behind a 16-byte header that backpack.c skips:
#   "C6FWIMG1" (8) | image length, u32 LE (4) | CRC32 of the image, u32 LE (4)
import struct
import sys
import zlib

src, dst = sys.argv[1], sys.argv[2]
with open(src, 'rb') as f:
    img = f.read()
hdr = b'C6FWIMG1' + struct.pack('<II', len(img), zlib.crc32(img) & 0xFFFFFFFF)
with open(dst, 'wb') as f:
    f.write(hdr + img)
