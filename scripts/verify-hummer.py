#!/usr/bin/env python3
"""Check that an Android boot image really carries the firmware this tree built.

    python3 scripts/verify-hummer.py out/hummer.img out/HUMMER_UEFI.fd

Header v4 is required: the hummer bootloader rejects anything else.
"""
import hashlib
import pathlib
import struct
import sys
import zlib

HEADER_V4_SIZE = 1584
SIGNATURE_SIZE = 4096
FULL_HEADER_SIZE = 4096


def check(ok, msg):
    if not ok:
        raise SystemExit('FAIL: ' + msg)


def sha(blob):
    return hashlib.sha256(blob).hexdigest()


def round_up(n, align):
    return (n + align - 1) // align * align


if len(sys.argv) != 3:
    raise SystemExit('usage: verify-hummer.py IMAGE FIRMWARE_VOLUME')

image, fd_path = (pathlib.Path(a) for a in sys.argv[1:])
root = pathlib.Path(__file__).resolve().parent.parent
boot = image.read_bytes()
fd = fd_path.read_bytes()

check(boot[:8] == b'ANDROID!' and len(boot) >= FULL_HEADER_SIZE, 'Android boot header')
kernel_size, ramdisk_size, os_version, header_size = struct.unpack_from('<4I', boot, 8)
version, = struct.unpack_from('<I', boot, 40)
signature_size, = struct.unpack_from('<I', boot, 1580)
check(version == 4, f'boot header v4, which the hummer bootloader requires (got v{version})')
check(header_size == HEADER_V4_SIZE and signature_size == SIGNATURE_SIZE, 'v4 header and signature sizes')
check(os_version == 0, 'os_version is zero, as GKI requires for v4')
check(kernel_size > 0 and ramdisk_size > 0, 'kernel and ramdisk present')

kernel_start = FULL_HEADER_SIZE
ramdisk_start = kernel_start + round_up(kernel_size, FULL_HEADER_SIZE)
signature_start = ramdisk_start + round_up(ramdisk_size, FULL_HEADER_SIZE)
check(signature_start + SIGNATURE_SIZE == len(boot), 'length is header + kernel + ramdisk + signature')
check(boot[ramdisk_start:ramdisk_start + ramdisk_size] == (root / 'Resources/ramdisk').read_bytes(),
      'ramdisk from this tree')

z = zlib.decompressobj(31)
payload = z.decompress(boot[kernel_start:kernel_start + kernel_size], 8 * 1024 * 1024)
check(z.eof and not z.unconsumed_tail, 'complete gzip stream with a valid CRC')
shim = (root / 'BootShim/BootShim.bin').read_bytes()
check(shim[56:60] == b'ARMd', 'BootShim carries an AArch64 image header')
check(payload[:len(shim)] == shim, 'BootShim from this tree')
check(payload[len(shim):] == fd, 'firmware volume from this build')
check(z.unused_data == (root / 'Resources/DTBs/hummer.dtb').read_bytes(), 'appended DTB from this tree')

check(len(fd) == 0x300000 and fd[40:44] == b'_FVH', 'firmware volume magic and size')
fv_length, = struct.unpack_from('<Q', fd, 32)
header_length, = struct.unpack_from('<H', fd, 48)
check(56 <= header_length <= fv_length <= len(fd) and header_length % 2 == 0, 'firmware volume bounds')
check(sum(struct.unpack_from(f'<{header_length // 2}H', fd)) % 65536 == 0, 'firmware volume checksum')

print(f'PASS header v4 kernel={kernel_size} ramdisk={ramdisk_size} bytes={len(boot)}')
print(f'PASS BootShim={len(shim)} FD={len(fd)}')
print(f'FD_SHA256={sha(fd)}')
print(f'IMG_SHA256={sha(boot)}')
