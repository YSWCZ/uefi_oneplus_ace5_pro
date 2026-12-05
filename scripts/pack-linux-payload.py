#!/usr/bin/env python3
"""Pack a Linux test payload into the boot image LinuxBoot expects.

LinuxBoot takes its kernel, DTB and initrd from one contiguous payload blob
(HUMMER_LINUX_PAYLOAD_HEADER + Image + DTB + initrd). That blob belongs *inside*
the gzip stream, directly after the firmware volume: BootShim hands SEC the
address right past FD_SIZE, and SEC reads the payload header from there. The boot
image carries no ramdisk at all.

    kernel  = gzip(BootShim + HUMMER_UEFI.fd + payload) + hummer.dtb
    ramdisk = none

This mirrors pack_boot() in the linux_oneplus_ace5_pro build.py, which is the
only implementation that has actually booted on this phone.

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
    ap.add_argument('--dtb', type=pathlib.Path, required=True,
                    help='kernel device tree (sm8750-oneplus-hummer.dtb), NOT the firmware handoff DTB')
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
    if b'oneplus,hummer' not in dtb[:8192]:
        sys.exit('this DTB is not the OnePlus Ace 5 Pro kernel device tree '
                 '(expected oneplus,hummer); the firmware handoff DTB will not boot Linux')
    if len(fd) != 0x300000 or fd[40:44] != b'_FVH':
        sys.exit('firmware volume missing or the wrong size')

    # payload: header, then the three blobs on 4 KiB boundaries.
    image_offset = round_up(HEADER_SIZE)
    dtb_offset = round_up(image_offset + len(image))
    initrd_offset = round_up(dtb_offset + len(dtb))
    total = initrd_offset + len(initrd)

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
    # The DTB stays outside the gzip stream (BootShim takes it from there), and
    # no ramdisk is written: --ramdisk is simply not passed to mkbootimg.
    # BootShim needs *a* DTB right after the gzip stream (it hands that address to
    # SEC as the boot FDT), so the firmware DTB stays there; the payload carries
    # the kernel's own device tree for the kernel proper.
    handoff = (root / 'Resources/DTBs/hummer.dtb').read_bytes()
    kernel.write_bytes(gzip.compress(shim + fd + bytes(blob), compresslevel=9, mtime=0) + handoff)
    subprocess.run([
        sys.executable, str(root / 'Resources/Scripts/mkbootimg.py'),
        '--header_version', '4', '--kernel', str(kernel), '-o', str(args.output),
    ], check=True)

    print(f'payload: image={len(image)} dtb={len(dtb)} initrd={len(initrd)} total={total}')
    print(f'{args.output} {args.output.stat().st_size} bytes')


if __name__ == '__main__':
    main()
