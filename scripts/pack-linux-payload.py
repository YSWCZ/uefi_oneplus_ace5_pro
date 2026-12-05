#!/usr/bin/env python3
"""Pack a Linux test payload into the boot image LinuxBoot expects.

LinuxBoot takes its kernel, DTB and initrd from one contiguous payload blob
(HUMMER_LINUX_PAYLOAD_HEADER + Image + DTB + initrd). SEC finds that blob
through /chosen linux,initrd-start/-end, which the bootloader fills in for the
boot image ramdisk, so the payload has to *be* the ramdisk:

    kernel  = gzip(BootShim + HUMMER_UEFI.fd) + hummer.dtb
    ramdisk = payload blob

    python3 scripts/pack-linux-payload.py \
        --image Image --initrd initramfs.cpio.gz -o out/hummer-linux.img
"""
import argparse
import gzip
import pathlib
import struct
import subprocess
import sys

MAGIC = 0x5941504C  # 'LPAY'
VERSION = 1
HEADER_SIZE = 128
BUILD_ID_SIZE = 64
ALIGN = 4096


def round_up(n):
    return (n + ALIGN - 1) // ALIGN * ALIGN


def main():
    root = pathlib.Path(__file__).resolve().parent.parent
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', required=True, type=pathlib.Path, help='arm64 Image with an EFI stub')
    ap.add_argument('--dtb', type=pathlib.Path, default=root / 'Resources/DTBs/hummer.dtb')
    ap.add_argument('--initrd', required=True, type=pathlib.Path)
    ap.add_argument('--firmware', type=pathlib.Path,
                    default=root / 'Build/hummerPkg/RELEASE_CLANGPDB/FV/HUMMER_UEFI.fd')
    ap.add_argument('--build-id', default='linux-test')
    ap.add_argument('-o', '--output', required=True, type=pathlib.Path)
    args = ap.parse_args()

    image = args.image.read_bytes()
    dtb = args.dtb.read_bytes()
    initrd = args.initrd.read_bytes()
    fd = args.firmware.read_bytes()
    shim = (root / 'BootShim/BootShim.bin').read_bytes()

    if image[:2] != b'MZ':
        sys.exit('kernel Image has no EFI stub (no MZ header); LinuxBoot could not start it')
    if dtb[:4] != b'\xd0\x0d\xfe\xed':
        sys.exit('not a device tree blob')
    if len(fd) != 0x300000 or fd[40:44] != b'_FVH':
        sys.exit('firmware volume missing or the wrong size')

    # payload: header, then the three blobs on 4 KiB boundaries.
    image_offset = HEADER_SIZE
    dtb_offset = round_up(image_offset + len(image))
    initrd_offset = round_up(dtb_offset + len(dtb))
    total = round_up(initrd_offset + len(initrd))

    blob = bytearray(total)
    blob[image_offset:image_offset + len(image)] = image
    blob[dtb_offset:dtb_offset + len(dtb)] = dtb
    blob[initrd_offset:initrd_offset + len(initrd)] = initrd
    struct.pack_into(
        '<10I64s6I', blob, 0,
        MAGIC, VERSION, HEADER_SIZE, total,
        image_offset, len(image), dtb_offset, len(dtb), initrd_offset, len(initrd),
        args.build_id.encode()[:BUILD_ID_SIZE - 1].ljust(BUILD_ID_SIZE, b'\0'),
        *([0] * 6),
    )
    assert struct.calcsize('<10I64s6I') == HEADER_SIZE

    args.output.parent.mkdir(parents=True, exist_ok=True)
    kernel = args.output.with_suffix('.kernel')
    ramdisk = args.output.with_suffix('.payload')
    kernel.write_bytes(gzip.compress(shim + fd, compresslevel=9, mtime=0) + dtb)
    ramdisk.write_bytes(bytes(blob))
    subprocess.run([
        sys.executable, str(root / 'Resources/Scripts/mkbootimg.py'),
        '--header_version', '4', '--kernel', str(kernel),
        '--ramdisk', str(ramdisk), '-o', str(args.output),
    ], check=True)

    print(f'payload: image={len(image)} dtb={len(dtb)} initrd={len(initrd)} total={total}')
    print(f'{args.output} {args.output.stat().st_size} bytes')


if __name__ == '__main__':
    main()
