#!/bin/sh
#
# Build the hummer (OnePlus Ace 5 Pro, PKR110) UEFI firmware and the Android
# boot image that `fastboot boot` accepts.
#
#   sh scripts/build-hummer.sh            # out/hummer.img
#   JOBS=8 sh scripts/build-hummer.sh
#
# The image is always boot header v4: the phone's ABL rejects anything else,
# which is the difference between "FASTBOOT MODE" and a working UniXNU menu.
#
# Everything is pinned: the UEFI tree is this checkout, the UniXNU menu and the
# DarwinBoot loader are fetched at the commits below and patched with
# patches/unixnu-zh-menu.patch (Chinese boot menu). Set SRC_EPOCH in the
# environment to override the build timestamp used for reproducible output.
set -eu
umask 022

UEFI=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-$UEFI/out}
WORK=${WORK:-$UEFI/.build}
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}
SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-$(git -C "$UEFI" log -1 --format=%ct)}
export SOURCE_DATE_EPOCH

UNIXNU_REPO=${UNIXNU_REPO:-https://github.com/UniXNU/UniXNU}
UNIXNU_REV=${UNIXNU_REV:-3471aa3e8fbab493c34d7aca233d4087ec774458}
DARWIN_REPO=${DARWIN_REPO:-https://github.com/UniXNU/DarwinBoot}
DARWIN_REV=${DARWIN_REV:-5243c68ec332a227fe3680cd5da6d5a0e127035c}
BASETOOLS_TAG=${BASETOOLS_TAG:-v2026080000.0.0-rc0}
# mu_basecore commit whose Conf templates the verified image was built with.
TEMPLATE_REV=${TEMPLATE_REV:-3c9c7b2e211e62d2a954ad760a36fe05adc43aa3}
BASETOOLS_URL=${BASETOOLS_URL:-https://github.com/microsoft/mu_basecore/releases/download/v2026080000.0.0-rc0/basetools-v2026080000.0.0-rc0.tar.gz}
BASETOOLS_SHA256=${BASETOOLS_SHA256:-aaf0654218f1705c25d2109de8e6040f8615b71bfdc0fcfb3ae27616f949a8a0}

log() { printf '\n== %s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }

command -v python3 >/dev/null || die "python3 is required"
command -v make >/dev/null || die "make is required"

# Host architecture selects the prebuilt BaseTools inside the release tarball.
case "$(uname -m)" in
  aarch64|arm64) HOST_DIR=Linux-ARM-64 ;;
  x86_64|amd64)  HOST_DIR=Linux-x86 ;;
  *) die "unsupported host $(uname -m)" ;;
esac

mkdir -p "$WORK" "$OUT"
log "SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH"

# --------------------------------------------------------------------------
# 1. Toolchain
# --------------------------------------------------------------------------
# EDK II expects unversioned clang/llvm-lib/lld-link/llvm-rc in one directory.
if [ -z "${CLANG_BIN:-}" ]; then
  CLANG_BIN=$WORK/clang-bin
  mkdir -p "$CLANG_BIN"
  for tool in clang llvm-lib lld-link llvm-rc llvm-objcopy; do
    for candidate in "$tool" "$tool"-19 "$tool"-20 "$tool"-21 "$tool"-18; do
      if command -v "$candidate" >/dev/null 2>&1; then
        ln -sf "$(command -v "$candidate")" "$CLANG_BIN/$tool"
        break
      fi
    done
  done
  for tool in clang llvm-lib lld-link llvm-rc; do
    [ -x "$CLANG_BIN/$tool" ] || die "$tool not found; install clang and lld (or set CLANG_BIN)"
  done
fi
export CLANG_BIN="${CLANG_BIN%/}/"
export PATH="$CLANG_BIN:$PATH"

# Prebuilt BaseTools (GenFw, GenFv, GenSec, VfrCompile, ...) for this host.
if [ -z "${EDK_TOOLS_BIN:-}" ]; then
  mkdir -p "$WORK/basetools"
  if [ ! -x "$WORK/basetools/basetools/$HOST_DIR/GenFw" ]; then
    log "downloading BaseTools"
    curl -fsSL "$BASETOOLS_URL" -o "$WORK/basetools.tar.gz.part"
    echo "$BASETOOLS_SHA256  $WORK/basetools.tar.gz.part" | sha256sum -c - >/dev/null
    tar xzf "$WORK/basetools.tar.gz.part" -C "$WORK/basetools"
  fi
  EDK_TOOLS_BIN=$WORK/basetools/basetools/$HOST_DIR
fi
export EDK_TOOLS_BIN

# --------------------------------------------------------------------------
# 2. UniXNU menu + DarwinBoot at the pinned revisions
# --------------------------------------------------------------------------
fetch() {
  repo=$1 rev=$2 dest=$3
  if [ ! -d "$dest" ]; then
    log "fetching $repo @ $rev"
    mkdir -p "$dest"
    curl -fsSL "$repo/archive/$rev.tar.gz" | tar xz -C "$dest" --strip-components=1
  fi
}
fetch "$UNIXNU_REPO" "$UNIXNU_REV" "$WORK/UniXNU"
fetch "$DARWIN_REPO" "$DARWIN_REV" "$WORK/DarwinBoot"

# GenFds resolves section inputs relative to the workspace, so the external
# packages have to live inside it rather than on PACKAGES_PATH.
for pkg in UniXNUPkg DarwinBootPkg; do
  src=$WORK/UniXNU/package/$pkg
  [ -d "$src" ] || src=$WORK/DarwinBoot/$pkg
  [ -d "$src" ] || die "$pkg not found in the fetched sources"
  rm -rf "$UEFI/$pkg"
  cp -a "$src" "$UEFI/$pkg"
done
git -C "$UEFI" apply -p1 "$UEFI/patches/unixnu-zh-menu.patch"

# --------------------------------------------------------------------------
# 3. EDK II environment
# --------------------------------------------------------------------------
export WORKSPACE=$UEFI
export EDK_TOOLS_PATH=$UEFI/Mu_Basecore/BaseTools
export CONF_PATH=$WORK/Conf
export PACKAGES_PATH=$UEFI/Platforms/OnePlus:$UEFI/Common/Mu:$UEFI/Common/Mu_OEM_Sample:$UEFI/Mu_Basecore:$UEFI/Silicon/Qualcomm:$UEFI/Silicon/Silicium
export PYTHON_COMMAND=${PYTHON_COMMAND:-python3}
export PATH="$EDK_TOOLS_BIN:$EDK_TOOLS_PATH/BinWrappers/PosixLike:$PATH"

# The repository ignores every Conf/ directory, so the BaseTools templates are
# not in the checkout: take them from the mu_basecore release the prebuilt
# BaseTools came from, then lay out our own CONF_PATH.
TEMPLATE_DIR=$EDK_TOOLS_PATH/Conf
mkdir -p "$TEMPLATE_DIR" "$CONF_PATH"
for f in target tools_def build_rule; do
  if [ ! -f "$TEMPLATE_DIR/$f.template" ]; then
    curl -fsSL "${MU_RAWCORE:-https://raw.githubusercontent.com/microsoft/mu_basecore}/$BASETOOLS_TAG/BaseTools/Conf/$f.template" \
      -o "$TEMPLATE_DIR/$f.template"
  fi
done
for f in target tools_def build_rule; do
  cp "$TEMPLATE_DIR/$f.template" "$CONF_PATH/$f.txt"
done

# BaseTools' build.py uses multiprocessing locks, which need /dev/shm.
if [ ! -d /dev/shm ]; then
  mkdir -m 0700 /dev/shm
  trap 'rmdir /dev/shm 2>/dev/null || true' EXIT INT TERM
fi

python3 "$UEFI/Resources/Scripts/build_font.py"

# --------------------------------------------------------------------------
# 4. Firmware volume
# --------------------------------------------------------------------------
log "building HUMMER_UEFI.fd"
# --no-genfds-multi-thread: the parallel GenFds path loses sections for
# packages under a path that is not a single directory name.
build --no-genfds-multi-thread \
  -p hummerPkg/hummer.dsc -a AARCH64 -b RELEASE -t CLANGPDB -n "$JOBS" \
  -D FD_BASE=0xA7100000 -D FD_SIZE=0x300000 -D FD_BLOCKS=0x300 \
  -D ENABLE_SECUREBOOT=0 -D DEVICE_MODEL=0

FV=$UEFI/Build/hummerPkg/RELEASE_CLANGPDB/FV
FD=$FV/HUMMER_UEFI.fd
[ "$(wc -c < "$FD")" -eq $((0x300000)) ] || die "$FD is not 0x300000 bytes"

# --------------------------------------------------------------------------
# 5. Boot image: BootShim + FD, gzipped, DTB appended, header v4
# --------------------------------------------------------------------------
log "building BootShim"
make -B -C "$UEFI/BootShim" REQUIRES_KERNEL_HEADER=1 FD_BASE=0xA7100000 FD_SIZE=0x300000

log "packing boot image"
IMAGE=$OUT/hummer.img
python3 - "$UEFI" "$FD" "$IMAGE" <<'PY'
import gzip, pathlib, subprocess, sys

uefi, fd_path, image = (pathlib.Path(a) for a in sys.argv[1:4])
kernel = image.with_name('hummer-kernel')
shim = (uefi / 'BootShim/BootShim.bin').read_bytes()
fd = fd_path.read_bytes()
dtb = (uefi / 'Resources/DTBs/hummer.dtb').read_bytes()
assert shim[56:60] == b'ARMd' and fd[40:44] == b'_FVH' and dtb[:4] == b'\xd0\x0d\xfe\xed'

# BootShim copies FD_SIZE bytes from _Payload (right after itself) to FD_BASE.
kernel.write_bytes(gzip.compress(shim + fd, compresslevel=9, mtime=0) + dtb)
subprocess.run([
    sys.executable, str(uefi / 'Resources/Scripts/mkbootimg.py'),
    '--header_version', '4',
    '--kernel', str(kernel),
    '--ramdisk', str(uefi / 'Resources/ramdisk'),
    '-o', str(image),
], check=True)
PY

cp "$FD" "$OUT/HUMMER_UEFI.fd"
python3 "$UEFI/scripts/verify-hummer.py" "$IMAGE" "$OUT/HUMMER_UEFI.fd" > "$OUT/hummer.img.sha256"
cat "$OUT/hummer.img.sha256"
log "done: $IMAGE"
