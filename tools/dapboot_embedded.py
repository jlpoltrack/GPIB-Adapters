# Find the dapboot copy embedded in USBGPIB-STM32 app images (vector table: SP in SRAM, reset in 0x08000000-0x08002000)
# and compare them; the first hit per image is the real copy. usage: python3 tools/dapboot_embedded.py dapboot.bin app1.bin [app2.bin ...]
import sys, struct, zlib, hashlib
ref = open(sys.argv[1], 'rb').read()
print('reference dapboot', len(ref), 'crc %08x' % zlib.crc32(ref))
for p in sys.argv[2:]:
    d = open(p, 'rb').read()
    hits = []
    for off in range(0, len(d) - 8, 4):
        sp, rst = struct.unpack_from('<II', d, off)
        if 0x20000000 < sp <= 0x20005000 and 0x08000000 < rst < 0x08002000 and rst & 1:
            hits.append(off)
    for off in hits:
        img = d[off:off + len(ref)]
        same = img == ref
        print(p.rsplit('/', 1)[-1], 'embedded at app+0x%x' % off, 'crc(len ref) %08x' % zlib.crc32(img),
              'IDENTICAL to reference' if same else 'differs from reference',
              'sha', hashlib.sha256(d[off:off + 8192]).hexdigest()[:16])
