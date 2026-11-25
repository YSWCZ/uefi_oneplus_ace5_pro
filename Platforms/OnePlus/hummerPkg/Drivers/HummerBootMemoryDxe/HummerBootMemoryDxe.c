/** @file
  Publish the boot image ramdisk as a read-only block device.

  UniXNU's payload -- the FAT volume holding EFI/UniXNU/unixnu.toml and
  Payloads/kernel.macho -- is the boot image's ramdisk. The stock hummer
  firmware only understands its own Linux payload (an LPAY header, consumed by
  HummerLinuxBoot) and never publishes a plain FAT volume, so UniXNU finds no
  configuration and shows only the firmware actions.

  This driver does what ShengBootMemoryDxe does on sheng: take the ramdisk the
  boot loader placed in memory and install a BlockIo device for it, so it shows
  up as a normal volume.

  Where the device tree comes from, in order of preference:
    1. the Silicium SEC's own entry-argument HOB (gSiliciumEntryArgHobGuid,
       built unconditionally by SecMain from x0, the DT a Linux-style boot
       loader hands over);
    2. the HUMMER_FDT_HOB_GUID HOB added by the Sec.c patch in
       apply_ramdisk_driver.sh (same value, different GUID).

  Where the ramdisk lives, in order of preference:
    1. /chosen linux,initrd-start/-end of that device tree;
    2. /chosen initrd-start/-end (unprefixed spelling);
    3. /chosen linux,initrd (inline copy inside the tree);
    4. a scan of the DXE memory map for the FAT32 volume itself, identified
       by the "unixnu.toml" long-name entry in its first 2 MiB.

  The scan is clamped to the DDR ranges the kernel reports as "System RAM"
  in /proc/iomem. That mattered on this device: the region
  just past 0xBD92FFFF -- where the DXE heap sits at 0xBD930000 -- aborts on
  access, and the first scan-enabled build (v3) read it and killed the DXE
  dispatcher before BDS, so the UniXNU menu never appeared at all. Memory
  descriptors are additionally filtered to mapped-RAM types; MMIO, reserved
  and unusable descriptors are never touched.

  Diagnostics go to both the debug port and ConOut, and a timer replays the
  whole log every 3 seconds. UniXNU's menu clears the screen when it starts,
  so a one-shot DXE print would be invisible by the time anyone looks. Every
  risky feature sits behind a switch at the top of this file, so a bad build
  can be bisected in minutes instead of another analysis round.

  v9 changes (after v8's map dump still produced no visible output):
    * the root cause of the invisible log is now known: this driver's FV
      slot (0x325D88) precedes ConSplitterDxe (0x39A370) and
      GraphicsConsoleDxe (0x3A37B0), so gST->ConOut is not live yet when the
      entry point runs -- every ConOut print from v3 through v8 went into the
      void. The replay timer therefore waits for a live console (QueryMode
      probe) before printing anything, and the first live pass performs a
      DIAGNOSTIC PAUSE: clear screen, full log, 120 s countdown. The pause
      runs from a TPL_APPLICATION notify, which freezes the boot before
      UniXNU starts, so the evidence cannot be painted over;
    * FAT32 candidates that pass the BPB checks but fail the marker are
      logged (bounded), so "boot sector found, marker missed" is visible;
    * the scan reports the highest address it reached, which together with
      the map dump answers whether the ramdisk sits above 4 GiB (the DTS
      declares RAM at 0x880000000+, but the range table taken from
      /proc/iomem -- tops out at 0xFF7FFFFF; the map shows whether the
      firmware even maps those high descriptors);
    * the log buffer doubles to 16 KiB so the map dump cannot truncate.

  v10 changes (after v9 still showed no menu entries on the device):
    * HIGH RAM: ShengBootMemoryDxe maps extra DRAM with ADD_BELOW = 4 GiB
      "stay inside what the MMU setup maps", so anything above 4 GiB may
      simply not be mapped into the DXE page tables. The DTS for this board
      declares RAM at 0x880000000+ (34 GiB window), and a 4 GiB-bootimg
      ramdisk can land there. v10 adds a HighMem mapper that mirrors sheng's
      AddMemory (DT memory banks minus /reserved-memory) but raises the
      ceiling to 64 GiB and adds each bank through gDS->AddMemorySpace /
      SetMemorySpaceAttributes before any scan touches it, so high-address
      descriptors become readable and enter the scan;
    * COARSE-THEN-FINE scan: the per-512-byte scan of every DDR byte is
      slow. v10 first walks a volume only at 64 KiB stride looking for the
      0xEB/0xE9 boot-jump, then on a hit performs the marker check inside
      the 2 MiB window. Same result, far less time;
    * PAUSE FIRST: the diagnostic pause no longer waits for the entry point
      to finish. The first replay tick that sees a live console freezes the
      screen for PAUSE_SECONDS and reprints the log every pause step, so the
      evidence survives UniXNU's own screen clears;
    * the scan still clamps to the verified DDR ranges (mRamRanges) as a
      safety floor, but now ALSO covers every scannable descriptor below
      HIGH_MAP_LIMIT that the DT bank map made readable, which is where a
      4 GiB+ ramdisk lives.

  v11 changes (after v10 still showed no menu entries on the device):
    * THE ALLOW-LIST WAS THE BUG. v3..v10 clamped the scan to mRamRanges, a
      list of "System RAM" spans copied from a running Android kernel's
      /proc/iomem. That list starts at 0x81960000 and has holes -- so a
      ramdisk placed by ABL at, say, 0x81000000 or inside one of those holes
      could never be seen, and every build reported "not found" for a volume
      that was sitting in RAM the whole time. The clamp is gone; the scan now
      walks every scannable descriptor and excludes exactly one window (the
      DXE heap, the only place a read has been observed to abort);
    * the coarse 64 KiB stride is gone too. It only worked if the volume base
      happened to be 64 KiB aligned relative to the range start; a ramdisk
      placed on a 4 KiB boundary was skipped. Back to every 512-byte block,
      which is affordable now that reserved/MMIO descriptors are skipped;
    * two passes, safest first: pass 1 visits conventional / boot-services /
      loader memory only (free DRAM, where ABL's ramdisk must be), pass 2
      widens to every scannable type;
    * SELF TEST: after installing the BlockIo the driver calls
      ConnectController itself (the FAT driver is a DriverBinding, so it only
      attaches when someone connects it) and then re-opens
      \EFI\UniXNU\unixnu.toml through SimpleFileSystem. PASS/FAIL is printed,
      which separates "volume is on the bus but UniXNU cannot read it" from
      "volume was never published";
    * the pause screen is one screen again: a short summary block first
      (verdict, self test, scan top, candidates), and the memory map cut to
      its scannable lines so a single photograph captures everything.

  v12 changes (after the reference port for OnePlus 13T, SM8750):

    * THE PAYLOAD WAS NEVER IN MEMORY. On this generation of Qualcomm ABL,
      "fastboot boot boot.img" still takes the generic ramdisk from the
      init_boot partition, so the 192 MiB ramdisk inside our own boot image
      is transferred and then ignored. Every scan from v3 to v11 was looking
      for a volume that had never been loaded, and the honest "not found"
      result read like a driver bug. The reference port solved it by moving
      the payload into the kernel field, and so does this build:
      kernel = gzip(BootShim + FD + LPAY header + FAT payload), ramdisk empty;
    * BootShim now leaves the payload where the bootloader decompressed it
      (right after the firmware volume, because it only copies FD_SIZE bytes)
      and passes its address to SEC in x1, with the device tree still in x0;
    * SEC's CaptureLinuxPayload() already validated that handoff and built
      HUMMER_LINUX_PAYLOAD_HOB_GUID -- but ModuleEntryPoint.S never set x20
      from x1, so the argument arrived as garbage. That one missing
      instruction is fixed in AArch64/ModuleEntryPoint.S;
    * this driver now takes the volume straight from that HOB: no scan, no
      guessing, no dependency on where the bootloader decided to put things.
      The FDT /chosen and RAM scan paths stay as fallbacks.
**/

#include <Uefi.h>
#include <Guid/FileInfo.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DxeServicesTableLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/SimpleFileSystem.h>

#define RAM_BLOCK_SIZE  512
#define MARKER_WINDOW   0x200000  // 2 MiB of a volume: enough for the root dir
#define MIN_VOLUME_SIZE 0x1000000 // 16 MiB: our payload is 192 MiB
#define MAX_VOLUME_SIZE 0x80000000 // 2 GiB sanity cap on a BPB-reported size

//
// v10: high-RAM mapping ceiling. Sheng stops at 4 GiB; this board's DT puts
// DRAM at 0x880000000 and the ramdisk can land above 4 GiB, so map up to
// 64 GiB of DT-declared RAM before scanning. Only banks the DT lists are
// ever added; the clamp is a cap, not a claim that RAM exists there.
//
#define HIGH_MAP_LIMIT   0x1000000000ULL   // 64 GiB
#define HIGH_MAP_MIN     SIZE_16MB
#define HIGH_MAP_MAX     64               // banks / holes / pieces bookkeeping
#define SCAN_STRIDE      512              // v11: every block, aligned like a boot sector
#define MAX_MAP_LINES    24               // v11: scannable descriptors shown in the dump

//
// v11: the one window this driver must not touch. It is the firmware's own
// DXE heap; reading from EL1 there aborts (el=1/far=0xbd93003c on every
// boot). It is the ONLY exclusion left -- see the v11 notes at the top.
//
#define SKIP_LO          0xBD930000ULL
#define SKIP_HI          0xBE360000ULL

//
// The device tree HOB Sec.c builds (BuildGuidDataHob, data = UINTN fdt addr).
// Must stay in sync with HUMMER_FDT_HOB_GUID in hummerPkg/Include/LinuxPayload.h.
// Defined here so this module does not depend on hummerPkg/Include being on
// the include path (it is not for hummerPkg/Drivers modules).
//
#define HUMMER_FDT_HOB_GUID \
  { 0x7C4E9A31, 0x62B5, 0x4D08, { 0x8E, 0x44, 0x5A, 0x17, 0xC3, 0x90, 0xF2, 0x6B } }

//
// v12: the handoff SEC builds from the payload BootShim points at (x1). The
// layout must match HUMMER_LINUX_PAYLOAD_HOB in
// hummerPkg/Include/LinuxPayload.h; the GUID is that file's
// HUMMER_LINUX_PAYLOAD_HOB_GUID. Copied instead of included because
// hummerPkg/Include is not on this module's include path.
//
#define HUMMER_PAYLOAD_HOB_GUID \
  { 0x4A89A5D0, 0x4B10, 0x4A3B, { 0xA1, 0x5B, 0x29, 0xA1, 0xD3, 0x5B, 0x7C, 0x11 } }

#define HUMMER_PAYLOAD_BUILD_ID_SIZE  64

#pragma pack(1)
typedef struct {
  UINT64  SourceStart;    // EFI_PHYSICAL_ADDRESS
  UINT64  SourceSize;
  UINT32  ImageOffset;
  UINT32  ImageSize;
  UINT32  DtbOffset;
  UINT32  DtbSize;
  UINT32  InitrdOffset;   // the FAT volume lives here
  UINT32  InitrdSize;
  CHAR8   BuildId[HUMMER_PAYLOAD_BUILD_ID_SIZE];
} HUMMER_PAYLOAD_HOB;
#pragma pack()

//
// The stock Silicium SEC builds this HOB unconditionally in SecMain with the
// same payload (x0 of the previous stage). GUID from SiliciumPkg.dec. This
// is what ShengBootMemoryDxe uses, so it is tried first: it exists even without
// the Sec.c patch.
//
#define SILICIUM_ENTRY_ARG_HOB_GUID \
  { 0xDAEE82E6, 0x8090, 0x4E72, { 0xBF, 0xB9, 0x78, 0xC1, 0x3C, 0xD4, 0xE3, 0x59 } }

//
// Build switches. Flip one to 0, rebuild (~35 s), repack, flash -- that is a
// complete bisect step if a build misbehaves.
//
#define HUMMER_ENABLE_SCREEN_LOG  1   // ConOut diagnostics (v3-style)
#define HUMMER_ENABLE_SCAN        1   // clamped RAM scan fallback
#define HUMMER_ENABLE_REPLAY      1   // periodic log replay timer
#define HUMMER_ENABLE_PAUSE       1   // v9: diagnostic pause on first live pass
#define HUMMER_ENABLE_HIGHMEM     1   // v10: map DT RAM above 4 GiB before the scan

//
// v11: mRamRanges is gone. It was a copy of one Android kernel's "System RAM"
// view, and it silently decided what the scan could see. Anything ABL placed
// outside those spans -- below 0x81960000, or inside one of the holes -- was
// reported as "payload not in memory" forever. The only exclusion now is the
// DXE heap window in SKIP_LO..SKIP_HI.
//

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH  Vendor;
  EFI_DEVICE_PATH     End;
} RAM_BLOCK_DEVICE_PATH;
#pragma pack()

STATIC EFI_GUID               mSiliciumEntryArgHobGuid = SILICIUM_ENTRY_ARG_HOB_GUID;
STATIC EFI_GUID               mHummerFdtHobGuid        = HUMMER_FDT_HOB_GUID;
STATIC EFI_GUID               mSimpleFileSystemGuid    = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
STATIC EFI_GUID               mPayloadHobGuid          = HUMMER_PAYLOAD_HOB_GUID;

//
// Everything this driver prints is also kept here, so a timer can replay the
// whole log later. UniXNU's menu clears the screen when it starts, and this
// device has no exposed UART, so a single print during DXE would be lost.
// 16 KiB: the v8 map dump plus the v9 candidate lines must not truncate.
//
STATIC CHAR8     mLog[16384];
STATIC UINTN     mLogLen;
STATIC BOOLEAN   mReplaying;
STATIC RAM_BLOCK_DEVICE_PATH  mDevicePath = {
  {
    {
      HARDWARE_DEVICE_PATH,
      HW_VENDOR_DP,
      {
        (UINT8)sizeof (VENDOR_DEVICE_PATH),
        (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8)
      }
    },
    { 0x2E6AB1C4, 0x7D3A, 0x4F51, { 0x9C, 0x2B, 0x48, 0x6E, 0x51, 0x2F, 0x9A, 0x07 } }
  },
  {
    END_DEVICE_PATH_TYPE,
    END_ENTIRE_DEVICE_PATH_SUBTYPE,
    { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 }
  }
};

STATIC UINT8                *mRamBase;
STATIC EFI_BLOCK_IO_MEDIA   mMedia;

//
// v8: the outcome of the payload hunt, kept for the replay's verdict block.
// 0 means "not found"; the install flag separates "scan worked" from
// "volume is on the bus".
//
STATIC UINT64               mPayloadBase;
STATIC UINT64               mPayloadSize;
STATIC BOOLEAN              mVolumeInstalled;

//
// v9: the entry point has finished (scan included), and the one-shot
// diagnostic pause has run. The pause only fires from the replay timer's
// notify, and only once the console is live and the scan is complete.
//
STATIC BOOLEAN              mEntryDone;
STATIC BOOLEAN              mPauseDone;
STATIC BOOLEAN              mInPause;

//
// v11: the self test's one-line answer, kept for the pause summary.
//
STATIC BOOLEAN              mSelfTestDone;
STATIC BOOLEAN              mSelfTestPass;
STATIC UINTN                mSelfTestVolumes;
STATIC UINT64               mSelfTestBytes;
STATIC UINT64               mSweptBytes;
STATIC UINTN                mScanPass;

//
// v12: where the volume came from, for the one-screen summary.
//
STATIC BOOLEAN              mPayloadFromHob;

//
// Screen output. ASCII only, bounded buffers, no formatting library needed.
// Every string also lands in mLog so the replay timer can show it again.
//
STATIC
VOID
LogAppend (
  IN CONST CHAR8  *Str
  )
{
  UINTN  i;

  if (mReplaying || (Str == NULL)) {
    return;
  }

  for (i = 0; (Str[i] != '\0') && (mLogLen + 1 < sizeof (mLog)); i++) {
    mLog[mLogLen++] = Str[i];
  }
  mLog[mLogLen] = '\0';
}

STATIC
VOID
PutAscii (
  IN CONST CHAR8  *Str
  )
{
  CHAR16  Buf[192];
  UINTN   i;

  LogAppend (Str);

  if (Str == NULL) {
    return;
  }

  for (i = 0; (i < 191) && (Str[i] != '\0'); i++) {
    Buf[i] = (CHAR16)(UINT8)Str[i];
  }
  Buf[i] = (CHAR16)0;

#if HUMMER_ENABLE_SCREEN_LOG
  if (gST->ConOut != NULL) {
    gST->ConOut->OutputString (gST->ConOut, Buf);
  }
#endif
}

STATIC
VOID
PutHex64 (
  IN UINT64  Val
  )
{
  CHAR8  Buf[19];
  UINTN  i;

  Buf[0] = '0';
  Buf[1] = 'x';
  for (i = 0; i < 16; i++) {
    UINT8  Nib = (UINT8)((Val >> (60 - 4 * i)) & 0xF);
    Buf[2 + i] = (CHAR8)(Nib < 10 ? '0' + Nib : 'a' + (Nib - 10));
  }
  Buf[18] = '\0';
  PutAscii (Buf);
}

STATIC
VOID
PutDec (
  IN UINTN  Val
  )
{
  CHAR8  Buf[24];
  UINTN  i;

  if (Val == 0) {
    PutAscii ("0");
    return;
  }

  i = sizeof (Buf) - 1;
  Buf[i] = '\0';
  while ((Val > 0) && (i > 0)) {
    Buf[--i] = (CHAR8)('0' + Val % 10);
    Val /= 10;
  }
  PutAscii (&Buf[i]);
}

STATIC
VOID
PutHex8 (
  IN UINT8  Val
  )
{
  CHAR8  Buf[3];

  Buf[0] = (CHAR8)(((Val >> 4) < 10) ? ('0' + (Val >> 4)) : ('a' + (Val >> 4) - 10));
  Buf[1] = (CHAR8)(((Val & 0xF) < 10) ? ('0' + (Val & 0xF)) : 'a' + (Val & 0xF) - 10);
  Buf[2] = '\0';
  PutAscii (Buf);
}

/** One diagnostic line: screen first, debug port second. */
STATIC
VOID
Line (
  IN CONST CHAR8  *Text
  )
{
  PutAscii (Text);
  PutAscii ("\r\n");
  DEBUG ((DEBUG_ERROR, "%a\r\n", Text));
}

STATIC
VOID
LineHex (
  IN CONST CHAR8  *Text,
  IN UINT64       Val
  )
{
  PutAscii (Text);
  PutAscii (" ");
  PutHex64 (Val);
  PutAscii ("\r\n");
  DEBUG ((DEBUG_ERROR, "%a 0x%lx\r\n", Text, Val));
}

STATIC
UINT64
ReadCells (
  IN CONST VOID  *Data,
  IN UINT32      Cells
  )
{
  if (Cells == 2) {
    return Fdt64ToCpu (ReadUnaligned64 (Data));
  }

  return Fdt32ToCpu (ReadUnaligned32 (Data));
}

STATIC
EFI_STATUS
EFIAPI
RamBlockReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockRead (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (MediaId != mMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }

  if ((BufferSize % RAM_BLOCK_SIZE) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  if ((Lba > mMedia.LastBlock) ||
      ((BufferSize / RAM_BLOCK_SIZE) > (mMedia.LastBlock + 1 - Lba)))
  {
    return EFI_INVALID_PARAMETER;
  }

  CopyMem (Buffer, mRamBase + (UINTN)(Lba * RAM_BLOCK_SIZE), BufferSize);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockWrite (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  return EFI_WRITE_PROTECTED;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockFlush (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL  mBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION,
  &mMedia,
  RamBlockReset,
  RamBlockRead,
  RamBlockWrite,
  RamBlockFlush
};

/** Size of the FAT32 volume at Base from its own BPB, or 0 when not FAT32. */
STATIC
UINT64
Fat32VolumeSize (
  IN CONST UINT8  *Base
  )
{
  UINT16  BytesPerSector;
  UINT32  TotalSectors;

  if ((Base[0] != 0xEB) && (Base[0] != 0xE9)) {
    return 0;
  }

  if (CompareMem (&Base[0x52], "FAT32", 5) != 0) {
    return 0;
  }

  CopyMem (&BytesPerSector, &Base[0x0B], sizeof (BytesPerSector));
  CopyMem (&TotalSectors, &Base[0x20], sizeof (TotalSectors));

  if ((BytesPerSector == 0) || ((BytesPerSector % RAM_BLOCK_SIZE) != 0)) {
    return 0;
  }

  return (UINT64)TotalSectors * BytesPerSector;
}

/** Does the first Window bytes hold the "unixnu.toml" long file name? */
STATIC
BOOLEAN
HasUnixnuMarker (
  IN CONST UINT8  *Base,
  IN UINT64       Window
  )
{
  // v10: the config lives at \EFI\UniXNU\unixnu.toml, so the "unixnu.toml"
  // LFN entries sit in the EFI\UniXNU subdirectory's cluster, not the root
  // directory. A 2 MiB window from the volume start covers the FAT, the root
  // and the first directory clusters, which is where mtools places them on a
  // freshly written volume. The match is the same LFN layout as v9: "unixn"
  // (5 characters, 10 bytes), the 0x0F long-name attribute, then "u.toml".
  // The 8.3 alias UNIXNU~1TOM is accepted as well, for volumes written
  // without a long name.
  STATIC CONST UINT8  Chunk1[10] = {
    0x75, 0x00, 0x6E, 0x00, 0x69, 0x00, 0x78, 0x00, 0x6E, 0x00   // "unixn"
  };
  STATIC CONST UINT8  Chunk2[12] = {
    0x75, 0x00, 0x2E, 0x00, 0x74, 0x00, 0x6F, 0x00, 0x6D, 0x00,
    0x6C, 0x00                                                  // "u.toml"
  };
  STATIC CONST CHAR8  ShortName[12] = "UNIXNU~1TOM";
  UINT64              Index;

  if (Window < 32) {
    return FALSE;
  }

  for (Index = 0; Index + 32 <= Window; Index++) {
    if ((Base[Index] == 0x75) &&
        (CompareMem (&Base[Index], Chunk1, sizeof (Chunk1)) == 0) &&
        (Base[Index + 10] == 0x0F) &&
        (CompareMem (&Base[Index + 13], Chunk2, sizeof (Chunk2)) == 0))
    {
      return TRUE;
    }

    if ((Base[Index] == 'U') &&
        (CompareMem (&Base[Index], ShortName, sizeof (ShortName) - 1) == 0))
    {
      return TRUE;
    }
  }

  return FALSE;
}

/**
  v10: make the DT-declared DRAM readable before the scan runs.

  ShengBootMemoryDxe does exactly this on sheng (AddMemory in that driver)
  but stops at ADD_BELOW = SIZE_4GB, "stay inside what the MMU setup maps".
  On this board the DT puts DRAM at 0x880000000 and the boot image ramdisk
  can land above 4 GiB, so anything there is invisible to a scan that only
  used to trust a hand-copied /proc/iomem range table (v11 removed it).

  This is the same algorithm with a higher ceiling: collect the /memory
  banks and /reserved-memory nodes, find GCD holes inside the banks, subtract
  the reserved ranges, and AddMemorySpace + SetMemorySpaceAttributes each
  remaining piece. After that the high descriptors show up in GetMemoryMap
  as readable system memory and the normal scan can visit them.
**/

typedef struct {
  UINT64  Base;
  UINT64  End;       // exclusive
} HMEM_RANGE;

STATIC
UINT64
HMemReadCells (
  IN CONST VOID  *Data,
  IN UINT32      Cells
  )
{
  if (Cells == 2) {
    return Fdt64ToCpu (ReadUnaligned64 (Data));
  }

  return Fdt32ToCpu (ReadUnaligned32 (Data));
}

STATIC
UINT32
HMemGetCells (
  IN CONST VOID  *Fdt,
  IN INT32       Node,
  IN CONST CHAR8 *Name,
  IN UINT32      Default
  )
{
  CONST VOID  *Prop;
  INT32       Length;

  Prop = FdtGetProp (Fdt, Node, Name, &Length);
  if ((Prop == NULL) || (Length != sizeof (UINT32))) {
    return Default;
  }

  return Fdt32ToCpu (ReadUnaligned32 (Prop));
}

STATIC
UINTN
HMemCollectReg (
  IN     CONST VOID  *Fdt,
  IN     INT32       Node,
  IN     UINT32      AddressCells,
  IN     UINT32      SizeCells,
  IN OUT HMEM_RANGE  *Ranges,
  IN     UINTN       Count
  )
{
  CONST UINT8  *Reg;
  INT32        Length;
  UINT32       Entry;
  INT32        Offset;
  UINT64       Base;
  UINT64       Size;

  Reg = FdtGetProp (Fdt, Node, "reg", &Length);
  if (Reg == NULL) {
    return Count;
  }

  Entry = (AddressCells + SizeCells) * sizeof (UINT32);
  for (Offset = 0; (Offset + (INT32)Entry <= Length) && (Count < HIGH_MAP_MAX); Offset += Entry) {
    Base = HMemReadCells (Reg + Offset, AddressCells);
    Size = HMemReadCells (Reg + Offset + AddressCells * sizeof (UINT32), SizeCells);
    if ((Size != 0) && (Base + Size > Base)) {
      Ranges[Count].Base = Base;
      Ranges[Count].End  = Base + Size;
      Count++;
    }
  }

  return Count;
}

/** Remove every part of Pieces[] that lies inside Cut. */
STATIC
UINTN
HMemSubtract (
  IN OUT HMEM_RANGE *Pieces,
  IN     UINTN      Count,
  IN     HMEM_RANGE Cut
  )
{
  UINTN       Index;
  UINTN       Result;
  HMEM_RANGE  Out[HIGH_MAP_MAX];

  Result = 0;
  for (Index = 0; Index < Count; Index++) {
    if ((Cut.End <= Pieces[Index].Base) || (Cut.Base >= Pieces[Index].End)) {
      if (Result < HIGH_MAP_MAX) {
        Out[Result++] = Pieces[Index];
      }
      continue;
    }

    if ((Cut.Base > Pieces[Index].Base) && (Result < HIGH_MAP_MAX)) {
      Out[Result].Base = Pieces[Index].Base;
      Out[Result].End  = Cut.Base;
      Result++;
    }

    if ((Cut.End < Pieces[Index].End) && (Result < HIGH_MAP_MAX)) {
      Out[Result].Base = Cut.End;
      Out[Result].End  = Pieces[Index].End;
      Result++;
    }
  }

  CopyMem (Pieces, Out, Result * sizeof (HMEM_RANGE));
  return Result;
}

STATIC
VOID
MapHighMemory (
  IN CONST VOID  *Fdt
  )
{
  EFI_STATUS                       Status;
  EFI_GCD_MEMORY_SPACE_DESCRIPTOR  *Map;
  UINTN                            MapCount;
  INT32                            Root;
  INT32                            Node;
  INT32                            Reserved;
  INT32                            Length;
  CONST UINT8                      *Type;
  UINT32                           AddressCells;
  UINT32                           SizeCells;
  HMEM_RANGE                       Banks[HIGH_MAP_MAX];
  HMEM_RANGE                       Holes[HIGH_MAP_MAX];
  HMEM_RANGE                       Pieces[HIGH_MAP_MAX];
  HMEM_RANGE                       ReservedRanges[HIGH_MAP_MAX];
  UINTN                            BankCount;
  UINTN                            HoleCount;
  UINTN                            PieceCount;
  UINTN                            ReservedCount;
  UINTN                            Index;
  UINTN                            Other;
  UINT64                           Added;
  UINT64                           Base;
  UINT64                           End;

  Root         = FdtPathOffset (Fdt, "/");
  AddressCells = HMemGetCells (Fdt, Root, "#address-cells", 2);
  SizeCells    = HMemGetCells (Fdt, Root, "#size-cells", 2);

  BankCount = 0;
  for (Node = FdtFirstSubnode (Fdt, Root); Node >= 0; Node = FdtNextSubnode (Fdt, Node)) {
    Type = FdtGetProp (Fdt, Node, "device_type", &Length);
    if ((Type != NULL) && (AsciiStrCmp ((CONST CHAR8 *)Type, "memory") == 0)) {
      BankCount = HMemCollectReg (Fdt, Node, AddressCells, SizeCells, Banks, BankCount);
    }
  }

  ReservedCount = 0;
  Reserved      = FdtPathOffset (Fdt, "/reserved-memory");
  if (Reserved >= 0) {
    UINT32  ResAddress = HMemGetCells (Fdt, Reserved, "#address-cells", AddressCells);
    UINT32  ResSize    = HMemGetCells (Fdt, Reserved, "#size-cells", SizeCells);

    for (Node = FdtFirstSubnode (Fdt, Reserved); Node >= 0; Node = FdtNextSubnode (Fdt, Node)) {
      ReservedCount = HMemCollectReg (Fdt, Node, ResAddress, ResSize, ReservedRanges, ReservedCount);
    }
  }

  Line ("HUMMERMEM: highmem: DT banks and reserved ranges collected");
  if (BankCount == 0) {
    Line ("HUMMERMEM: highmem: no /memory banks in DT");
    return;
  }

  Status = gDS->GetMemorySpaceMap (&MapCount, &Map);
  if (EFI_ERROR (Status)) {
    Line ("HUMMERMEM: highmem: GCD map query failed");
    return;
  }

  //
  // Holes: DRAM the GCD does not know yet.
  //
  HoleCount = 0;
  for (Index = 0; Index < BankCount; Index++) {
    for (Other = 0; Other < MapCount; Other++) {
      if (Map[Other].GcdMemoryType != EfiGcdMemoryTypeNonExistent) {
        continue;
      }

      Base = MAX (Banks[Index].Base, Map[Other].BaseAddress);
      End  = MIN (Banks[Index].End, Map[Other].BaseAddress + Map[Other].Length);
      if ((Base < End) && (HoleCount < HIGH_MAP_MAX)) {
        Holes[HoleCount].Base = Base;
        Holes[HoleCount].End  = End;
        HoleCount++;
      }
    }
  }

  FreePool (Map);

  //
  // Minus everything the DT reserves; what is left is added and mapped.
  //
  Added = 0;
  for (Index = 0; Index < HoleCount; Index++) {
    Pieces[0]  = Holes[Index];
    PieceCount = 1;
    for (Other = 0; Other < ReservedCount; Other++) {
      PieceCount = HMemSubtract (Pieces, PieceCount, ReservedRanges[Other]);
    }

    for (Other = 0; Other < PieceCount; Other++) {
      Base = ALIGN_VALUE (Pieces[Other].Base, SIZE_2MB);
      End  = Pieces[Other].End & ~((UINT64)SIZE_2MB - 1);
      if ((End <= Base) || (End - Base < HIGH_MAP_MIN) || (Base >= HIGH_MAP_LIMIT)) {
        continue;
      }

      if (End > HIGH_MAP_LIMIT) {
        End = HIGH_MAP_LIMIT;
      }

      Status = gDS->AddMemorySpace (
                      EfiGcdMemoryTypeSystemMemory,
                      Base,
                      End - Base,
                      EFI_MEMORY_UC | EFI_MEMORY_WC | EFI_MEMORY_WT | EFI_MEMORY_WB
                      );
      if (!EFI_ERROR (Status)) {
        Status = gDS->SetMemorySpaceAttributes (Base, End - Base, EFI_MEMORY_WB);
        if (EFI_ERROR (Status)) {
          gDS->RemoveMemorySpace (Base, End - Base);
        } else {
          Added += End - Base;
          LineHex ("HUMMERMEM: highmem: mapped", Base);
        }
      }
    }
  }

  LineHex ("HUMMERMEM: highmem: bytes mapped", Added);
}

#if HUMMER_ENABLE_SCAN
/**
  v11 pass 1: descriptors that are unambiguously free DDR. A ramdisk the boot
  loader dropped in memory before the firmware built its map shows up here.
**/
STATIC
BOOLEAN
IsSafeScanType (
  IN UINT32  Type
  )
{
  switch (Type) {
    case EfiConventionalMemory:
    case EfiBootServicesCode:
    case EfiBootServicesData:
    case EfiLoaderCode:
    case EfiLoaderData:
      return TRUE;
    default:
      return FALSE;
  }
}

/** Descriptor types that are mapped RAM: eligible for the clamped scan. */
STATIC
BOOLEAN
IsScannableMemory (
  IN UINT32  Type
  )
{
  switch (Type) {
    case EfiConventionalMemory:
    case EfiBootServicesCode:
    case EfiBootServicesData:
    case EfiLoaderCode:
    case EfiLoaderData:
    case EfiRuntimeServicesCode:
    case EfiRuntimeServicesData:
    case EfiACPIReclaimMemory:
    case EfiReservedMemoryType:
      return TRUE;
    default:
      // MMIO, unusable, NVS and pal-code are left alone: reading them is
      // either pointless or not guaranteed to be safe.
      return FALSE;
  }
}

/** One character per EFI_MEMORY_TYPE, for the compact map dump. */
STATIC
CHAR8
TypeChar (
  IN UINT32  Type
  )
{
  switch (Type) {
    case EfiReservedMemoryType:       return 'V';
    case EfiLoaderCode:               return 'L';
    case EfiLoaderData:               return 'D';
    case EfiBootServicesCode:         return 'C';
    case EfiBootServicesData:         return 'B';
    case EfiRuntimeServicesCode:      return 'R';
    case EfiRuntimeServicesData:      return 'T';
    case EfiConventionalMemory:       return 'F';
    case EfiUnusableMemory:           return 'U';
    case EfiACPIReclaimMemory:        return 'A';
    case EfiACPIMemoryNVS:            return 'N';
    case EfiMemoryMappedIO:           return 'M';
    case EfiMemoryMappedIOPortSpace:  return 'P';
    case EfiPalCode:                  return 'X';
    default:                          return '?';
  }
}

/**
  Dump the whole DXE memory map to the log: one compact line per descriptor.

  This is v8's primary diagnostic. If the scan still misses the payload, the
  map shows exactly which descriptor holds the ramdisk and why the type or
  range filters skipped it -- a descriptor that is scannable but lies outside
  an excluded descriptor type, is visible at
  a glance. 'S' marks descriptors the scan will visit.
**/
STATIC
VOID
DumpMemoryMap (
  VOID
  )
{
  UINTN                 MapSize;
  UINTN                 MapKey;
  UINTN                 DescriptorSize;
  UINT32                DescriptorVersion;
  EFI_MEMORY_DESCRIPTOR *Map;
  EFI_STATUS            Status;
  UINTN                 Index;
  UINTN                 Count;
  UINTN                 Printed;
  UINTN                 Skipped;

  MapSize = 0;
  Status  = gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescriptorSize, &DescriptorVersion);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    Line ("HUMMERMEM: map query failed");
    return;
  }

  Map = NULL;
  Status = gBS->AllocatePool (EfiBootServicesData, MapSize, (VOID **)&Map);
  if (EFI_ERROR (Status) || (Map == NULL)) {
    Line ("HUMMERMEM: map allocation failed");
    return;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescriptorSize, &DescriptorVersion);
  if (EFI_ERROR (Status)) {
    gBS->FreePool (Map);
    Line ("HUMMERMEM: map read failed");
    return;
  }

  Count = MapSize / DescriptorSize;

  //
  // v11: only the RAM descriptors, and only the first MAX_MAP_LINES of them.
  // The full map was 100+ lines and pushed the verdict off the photograph.
  //
  Printed = 0;
  Skipped = 0;
  for (Index = 0; Index < Count; Index++) {
    EFI_MEMORY_DESCRIPTOR  *Desc;
    CHAR8                  TBuf[2];

    Desc = (EFI_MEMORY_DESCRIPTOR *)((UINTN)Map + Index * DescriptorSize);
    if (!IsScannableMemory (Desc->Type)) {
      continue;
    }

    if (Printed >= MAX_MAP_LINES) {
      Skipped++;
      continue;
    }

    Printed++;

    TBuf[0] = TypeChar (Desc->Type);
    TBuf[1] = '\0';

    PutAscii ("MAP t=");
    PutAscii (TBuf);
    PutAscii (" s=");
    PutHex64 (Desc->PhysicalStart);
    PutAscii (" e=");
    PutHex64 (Desc->PhysicalStart + Desc->NumberOfPages * EFI_PAGE_SIZE);
    PutAscii ("\r\n");
  }

  PutAscii ("HUMMERMEM: memory map: ");
  PutDec (Count);
  PutAscii (" descriptors, ");
  PutDec (Printed);
  PutAscii (" RAM lines shown, ");
  PutDec (Skipped);
  PutAscii (" more\r\n");

  gBS->FreePool (Map);
}

/**
  Walk the DXE memory map looking for the payload volume.

  Two filters keep every read safe:
    * only mapped-RAM descriptor types are visited (IsScannableMemory);
    * each descriptor is clamped to the /proc/iomem "System RAM" ranges
      (SKIP_LO..SKIP_HI), so the DXE heap gap is never touched --
      reading it aborts and killed the dispatcher in the v3 build.
  The scan is a fallback for boot loaders that do not fill in /chosen with
  the ramdisk location.

  v8: the "volume must fit inside the clamped range" check is gone. The
  ranges are a Linux-logical view of DDR and a 192 MiB payload routinely
  spans several of them; requiring containment made the scan reject the real
  volume even after it had found the boot sector.

  v9: boot sectors that look like a sane FAT32 volume but fail the marker are
  logged (bounded), and the highest address reached is reported at the end --
  together with the map dump that is enough to tell whether the ramdisk sits
  above 4 GiB, outside every range the old table listed.
**/
#define MAX_CANDIDATES  8

STATIC UINT64  mScanTop;

/**
  Walk one pass of the memory map looking for the payload volume.

  Pass 1 visits only conventional / boot-services / loader memory: free DDR,
  which is where ABL drops a ramdisk. Pass 2 widens the net to every
  scannable type (reserved included) in case the firmware typed the window
  differently. Both passes skip exactly one window, the DXE heap, which is
  the only address a read has ever aborted on.

  There is no allow-list any more. v3..v10 intersected each descriptor with a
  hand-copied /proc/iomem range table, so a ramdisk outside those spans was
  invisible -- and the log then said "not found", which reads exactly like
  "the boot loader never loaded it". That false negative cost ten builds.
**/
STATIC
UINT64
ScanPass (
  IN  EFI_MEMORY_DESCRIPTOR  *Map,
  IN  UINTN                  Count,
  IN  UINTN                  DescriptorSize,
  IN  UINTN                  CandidatesSoFar
  )
{
  UINTN   Index;
  UINT64  Found;
  UINTN   Candidates;

  Found      = 0;
  Candidates = CandidatesSoFar;

  for (Index = 0; Index < Count; Index++) {
    EFI_MEMORY_DESCRIPTOR  *Desc;
    UINT64                 Start;
    UINT64                 End;
    UINT64                 Offset;

    Desc = (EFI_MEMORY_DESCRIPTOR *)((UINTN)Map + Index * DescriptorSize);
    if (!IsScannableMemory (Desc->Type)) {
      continue;
    }

    //
    // Pass 1 is selected by a global switch so both calls read the same code.
    //
    if ((mScanPass == 1) && !IsSafeScanType (Desc->Type)) {
      continue;
    }

    if ((mScanPass == 2) && IsSafeScanType (Desc->Type)) {
      continue;   // already done in pass 1
    }

    Start = Desc->PhysicalStart;
    End   = Desc->PhysicalStart + Desc->NumberOfPages * EFI_PAGE_SIZE;

    if ((Start >= SKIP_LO) && (Start < SKIP_HI)) {
      if (End <= SKIP_HI) {
        continue;
      }

      Start = SKIP_HI;
    }

    if ((End > SKIP_LO) && (Start < SKIP_LO)) {
      End = SKIP_LO;
    }

    if ((End <= Start) || ((End - Start) < RAM_BLOCK_SIZE)) {
      continue;
    }

    mSweptBytes += End - Start;

    for (Offset = Start; (Offset + RAM_BLOCK_SIZE <= End) && (Found == 0);
         Offset += SCAN_STRIDE) {
      CONST UINT8  *Base = (CONST UINT8 *)(UINTN)Offset;
      UINT64       Size;
      UINT64       Window;

      if (Offset > mScanTop) {
        mScanTop = Offset;
      }

      if ((Base[0] != 0xEB) && (Base[0] != 0xE9)) {
        continue;
      }

      Size = Fat32VolumeSize (Base);
      if ((Size < MIN_VOLUME_SIZE) || (Size > MAX_VOLUME_SIZE)) {
        continue;
      }

      Window = (End - Offset) < MARKER_WINDOW ? (End - Offset) : MARKER_WINDOW;
      if (!HasUnixnuMarker (Base, Window)) {
        if (Candidates < MAX_CANDIDATES) {
          Candidates++;
          LineHex ("HUMMERMEM: FAT32 candidate, marker miss, at", Offset);
          LineHex ("HUMMERMEM:   candidate volume size", Size);
          LineHex ("HUMMERMEM:   marker window available", Window);
        }

        continue;
      }

      Found = Offset;
    }

    if (Found != 0) {
      return Found;
    }
  }

  return 0;
}

STATIC
UINT64
ScanForPayload (
  VOID
  )
{
  UINTN                    MapSize;
  UINTN                    MapKey;
  UINTN                    DescriptorSize;
  UINT32                   DescriptorVersion;
  EFI_MEMORY_DESCRIPTOR    *Map;
  EFI_STATUS               Status;
  UINTN                    Count;
  UINT64                   Found;

  MapSize = 0;
  Status  = gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescriptorSize, &DescriptorVersion);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    Line ("HUMMERMEM: memory map query failed");
    return 0;
  }

  Map = NULL;
  Status = gBS->AllocatePool (EfiBootServicesData, MapSize, (VOID **)&Map);
  if (EFI_ERROR (Status) || (Map == NULL)) {
    Line ("HUMMERMEM: memory map allocation failed");
    return 0;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescriptorSize, &DescriptorVersion);
  if (EFI_ERROR (Status)) {
    gBS->FreePool (Map);
    Line ("HUMMERMEM: memory map read failed");
    return 0;
  }

  Count       = MapSize / DescriptorSize;
  mScanTop    = 0;
  mSweptBytes = 0;

  PutAscii ("HUMMERMEM: descriptors ");
  PutDec (Count);
  PutAscii ("\r\n");

  mScanPass = 1;
  Found     = ScanPass (Map, Count, DescriptorSize, 0);
  LineHex ("HUMMERMEM: pass 1 (free DDR) top", mScanTop);

  if (Found == 0) {
    mScanPass = 2;
    Found     = ScanPass (Map, Count, DescriptorSize, MAX_CANDIDATES);
    LineHex ("HUMMERMEM: pass 2 (all types) top", mScanTop);
  }

  LineHex ("HUMMERMEM: bytes swept", mSweptBytes);
  LineHex ("HUMMERMEM: scan reached up to", mScanTop);
  gBS->FreePool (Map);
  return Found;
}
#endif // HUMMER_ENABLE_SCAN

/** Print every property we might need from /chosen, so a log tells the story. */
STATIC
VOID
DumpChosenProps (
  IN CONST VOID  *Fdt,
  IN INT32       Chosen
  )
{
  STATIC CONST CHAR8  *Names[] = {
    "linux,initrd-start",
    "linux,initrd-end",
    "linux,initrd",
    "initrd-start",
    "initrd-end",
    "bootargs"
  };
  UINTN  Index;

  for (Index = 0; Index < (sizeof (Names) / sizeof (Names[0])); Index++) {
    INT32       Length;
    CONST VOID  *Prop;
    CONST UINT8 *Bytes;
    BOOLEAN     Printable;
    INT32       i;

    PutAscii ("HUMMERMEM:   ");
    PutAscii (Names[Index]);
    PutAscii (" = ");

    Prop = FdtGetProp (Fdt, Chosen, Names[Index], &Length);
    if (Prop == NULL) {
      PutAscii ("<absent>");
    } else if (Length <= 0) {
      PutAscii ("<empty>");
    } else {
      Bytes      = (CONST UINT8 *)Prop;
      Printable  = TRUE;
      // Only the first 64 bytes are inspected: a malformed tree could claim a
      // length far past the blob, and printing is capped at 95 bytes anyway.
      for (i = 0; i < ((Length < 64) ? Length : 64); i++) {
        if ((Bytes[i] < 0x20) || (Bytes[i] > 0x7E)) {
          Printable = FALSE;
          break;
        }
      }

      if (Printable) {
        CHAR8  Buf[96];
        INT32  n = (Length < 95) ? Length : 95;

        CopyMem (Buf, Bytes, (UINTN)n);
        Buf[n] = '\0';
        PutAscii ("\"");
        PutAscii (Buf);
        PutAscii ("\"");
      } else {
        INT32  n = (Length < 8) ? Length : 8;

        PutAscii ("[");
        for (i = 0; i < n; i++) {
          PutHex8 (Bytes[i]);
          if (i + 1 < n) {
            PutAscii (" ");
          }
        }
        PutAscii ("]");
      }
    }

    PutAscii ("\r\n");
    DEBUG ((DEBUG_ERROR, "HUMMERMEM: prop %a dumped\r\n", Names[Index]));
  }
}

/** Install the read-only BlockIo device for the volume at Base. */
STATIC
VOID
InstallPayloadVolume (
  IN  CONST UINT8  *Base,
  IN  UINT64       Size,
  OUT EFI_HANDLE   *Installed OPTIONAL
  )
{
  EFI_HANDLE  Handle;
  EFI_STATUS  Status;

  if (Installed != NULL) {
    *Installed = NULL;
  }

  mRamBase                = (UINT8 *)(UINTN)Base;
  mMedia.MediaId          = 1;
  mMedia.RemovableMedia   = FALSE;
  mMedia.MediaPresent     = TRUE;
  mMedia.LogicalPartition = FALSE;
  mMedia.ReadOnly         = TRUE;
  mMedia.WriteCaching     = FALSE;
  mMedia.BlockSize        = RAM_BLOCK_SIZE;
  mMedia.IoAlign          = 1;
  mMedia.LastBlock        = (EFI_LBA)(Size / RAM_BLOCK_SIZE - 1);

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mDevicePath,
                  &gEfiBlockIoProtocolGuid,
                  &mBlockIo,
                  NULL
                  );
  LineHex ("HUMMERMEM: payload block device at", (UINT64)(UINTN)Base);
  LineHex ("HUMMERMEM: payload volume size", Size);
  DEBUG ((DEBUG_ERROR, "HUMMERMEM: install %r\r\n", Status));

  mPayloadBase     = (UINT64)(UINTN)Base;
  mPayloadSize     = Size;
  mVolumeInstalled = !EFI_ERROR (Status);
  if ((Installed != NULL) && mVolumeInstalled) {
    *Installed = Handle;
  }
}

/**
  v11: prove the volume is reachable the same way UniXNU reaches it.

  A BlockIo with no driver attached is a device nobody can open. The FAT
  driver is a DriverBinding -- it does not subscribe to protocol-install
  notifications, so a handle that appears after DXE dispatch stays unbound
  until somebody calls ConnectController. Whether BDS did that before UniXNU
  ran is not knowable from here, so this does it explicitly and then opens
  \EFI\UniXNU\unixnu.toml through EFI_SIMPLE_FILE_SYSTEM_PROTOCOL. If the
  open succeeds, UniXNU's own config loader will succeed too.

  Without this, "no boot entry" cannot be separated from "no volume".
**/
STATIC
VOID
VolumeSelfTest (
  IN EFI_HANDLE  Handle
  )
{
  EFI_STATUS                       Status;
  EFI_HANDLE                       *Handles;
  UINTN                            Count;
  UINTN                            Index;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL  *Fs;
  EFI_FILE_PROTOCOL                *Root;
  EFI_FILE_PROTOCOL                *File;
  EFI_FILE_INFO                    *Info;
  UINTN                            InfoSize;

  mSelfTestDone    = TRUE;
  mSelfTestPass    = FALSE;
  mSelfTestVolumes = 0;
  mSelfTestBytes   = 0;

  if (Handle != NULL) {
    Status = gBS->ConnectController (Handle, NULL, NULL, TRUE);
    DEBUG ((DEBUG_ERROR, "HUMMERMEM: ConnectController %r\r\n", Status));
  }

  Handles = NULL;
  Count   = 0;
  Status  = gBS->LocateHandleBuffer (ByProtocol, &mSimpleFileSystemGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status) || (Count == 0)) {
    Line ("HUMMERMEM: selftest: NO SimpleFileSystem volume exists");
    if (Handles != NULL) {
      gBS->FreePool (Handles);
    }

    return;
  }

  mSelfTestVolumes = Count;
  PutAscii ("HUMMERMEM: selftest: ");
  PutDec (Count);
  PutAscii (" volume(s) visible\r\n");

  for (Index = 0; Index < Count; Index++) {
    Status = gBS->HandleProtocol (Handles[Index], &mSimpleFileSystemGuid, (VOID **)&Fs);
    if (EFI_ERROR (Status) || (Fs == NULL)) {
      continue;
    }

    Root = NULL;
    if (EFI_ERROR (Fs->OpenVolume (Fs, &Root)) || (Root == NULL)) {
      continue;
    }

    File = NULL;
    if (EFI_ERROR (Root->Open (Root, &File, L"\\EFI\\UniXNU\\unixnu.toml", EFI_FILE_MODE_READ, 0))) {
      Root->Close (Root);
      continue;
    }

    mSelfTestPass = TRUE;

    Info     = NULL;
    InfoSize = 0;
    Status   = File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, NULL);
    if (Status == EFI_BUFFER_TOO_SMALL) {
      Info = AllocatePool (InfoSize);
      if ((Info != NULL) &&
          !EFI_ERROR (File->GetInfo (File, &gEfiFileInfoGuid, &InfoSize, Info)))
      {
        mSelfTestBytes = (UINT64)Info->FileSize;
      }

      if (Info != NULL) {
        FreePool (Info);
      }
    }

    PutAscii ("HUMMERMEM: selftest: PASS -- unixnu.toml opens, ");
    PutDec ((UINTN)mSelfTestBytes);
    PutAscii (" bytes, on volume ");
    PutDec (Index);
    PutAscii ("\r\n");

    File->Close (File);
    Root->Close (Root);
    break;
  }

  if (!mSelfTestPass) {
    Line ("HUMMERMEM: selftest: FAIL -- no volume holds unixnu.toml");
  }

  gBS->FreePool (Handles);
}

//
// v9: is the text console usable yet? This driver dispatches at FV slot
// 0x325D88, ahead of ConSplitterDxe (0x39A370) and GraphicsConsoleDxe
// (0x3A37B0), so at entry-point time ConOut is typically not live and every
// print goes nowhere. QueryMode on the current mode only succeeds once a real
// console (the splitter with the graphics console attached) is in place,
// which makes it a cheap liveness probe.
//
STATIC
BOOLEAN
ConsoleLive (
  VOID
  )
{
  UINTN  Cols;
  UINTN  Rows;

  if ((gST == NULL) || (gST->ConOut == NULL) || (gST->ConOut->Mode == NULL)) {
    return FALSE;
  }

  return !EFI_ERROR (gST->ConOut->QueryMode (
                        gST->ConOut,
                        gST->ConOut->Mode->Mode,
                        &Cols,
                        &Rows
                        ));
}

//
// v9: the diagnostic pause. Called from the replay timer's notify once the
// console is live and the entry point has finished. It clears the screen,
// prints the verdict line and the entire log, then counts down so the boot
// stays frozen for PAUSE_SECONDS. The notify runs at TPL_APPLICATION, which
// freezes the boot flow (BDS/UniXNU run at the same TPL) -- nothing can paint
// over the evidence while it is on screen.
//
#define PAUSE_SECONDS  120
#define PAUSE_STEP_S   10

/**
  v11: everything that matters, in one screen. The full log follows below it,
  but the answer has to survive a single photograph.
**/
STATIC
VOID
PauseSummary (
  IN UINTN  RemainingSeconds
  )
{
  PutAscii ("==== HUMMERMEM v12 ==== PHOTOGRAPH THIS SCREEN ====\r\n");

  if (mPayloadBase != 0) {
    PutAscii ("PAYLOAD: at ");
    PutHex64 (mPayloadBase);
    PutAscii (" size ");
    PutHex64 (mPayloadSize);
    PutAscii ("\r\n");
    PutAscii (mVolumeInstalled ?
              "BLOOKIO: installed\r\n" :
              "BLOOKIO: INSTALL FAILED\r\n");
  } else {
    PutAscii ("PAYLOAD: NOT FOUND by scan\r\n");
  }

  PutAscii ("SOURCE: ");
  PutAscii (mPayloadFromHob ? "embedded LPAY HOB\r\n" : "FDT initrd or RAM scan\r\n");

  if (mSelfTestDone) {
    PutAscii (mSelfTestPass ?
              "SELFTEST: PASS (volume + unixnu.toml readable)\r\n" :
              "SELFTEST: FAIL\r\n");
    PutAscii ("FS VOLUMES: ");
    PutDec (mSelfTestVolumes);
    PutAscii ("\r\n");
  } else {
    PutAscii ("SELFTEST: not reached\r\n");
  }

  PutAscii ("SWEPT: ");
  PutHex64 (mSweptBytes);
  PutAscii (" top ");
  PutHex64 (mScanTop);
  PutAscii ("\r\n");

  if (RemainingSeconds != 0) {
    PutAscii ("Resuming in ");
    PutDec (RemainingSeconds);
    PutAscii ("s -- safe to photograph\r\n");
  }

  PutAscii ("====================================================\r\n");
}

STATIC
VOID
DiagnosticPause (
  VOID
  )
{
  UINTN  Step;

  mInPause = TRUE;

  //
  // Keep the firmware watchdog from resetting us mid-pause.
  //
  gBS->SetWatchdogTimer (0, 0, 0, NULL);

  if ((gST->ConOut != NULL) && (gST->ConOut->Mode != NULL)) {
    gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
    gST->ConOut->ClearScreen (gST->ConOut);
    gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
  }

  PauseSummary (PAUSE_SECONDS);

  PutAscii ("==== full log below ====\r\n");
  PutAscii (mLog);
  PutAscii ("==== end of log ====\r\n");

  for (Step = PAUSE_SECONDS / PAUSE_STEP_S; Step > 0; Step--) {
    //
    // v10: reprint the whole log every step. UniXNU and later BDS activity
    // clear the screen; a single print at the top of the pause would be gone
    // before anyone photographs it.
    //
    if ((gST->ConOut != NULL) && (gST->ConOut->Mode != NULL)) {
      gST->ConOut->SetAttribute (gST->ConOut, EFI_TEXT_ATTR (EFI_LIGHTGRAY, EFI_BLACK));
      gST->ConOut->ClearScreen (gST->ConOut);
      gST->ConOut->SetCursorPosition (gST->ConOut, 0, 0);
    }
    PauseSummary (Step * PAUSE_STEP_S);
    PutAscii (mLog);
    gBS->Stall (PAUSE_STEP_S * 1000000);
  }

  mInPause = FALSE;
}

/**
  Re-show the whole log. UniXNU clears the screen when its menu starts, so
  without this the DXE-time print would be gone by the time anyone looks.

  v8: the period is 3 s (was 10 s) -- at 10 s the menu's own redraws wiped
  each pass before anyone could read it. The verdict block and the live
  SimpleFileSystem count come first, so the answer is on screen before the
  map scrolls past. Bounded to REPLAY_LIMIT passes so it eventually stops
  talking over whatever is booted later.

  v9: the first pass with a live console performs the diagnostic pause
  instead of a plain replay -- see DiagnosticPause for why (the console does
  not exist yet when this driver's entry point runs, so every earlier print
  went nowhere).
**/
#define REPLAY_LIMIT  60   // 60 x 3 s = 3 minutes of replays

STATIC UINTN mReplayCount;

STATIC
VOID
EFIAPI
ReplayLog (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_HANDLE  *FsHandles;
  UINTN       FsCount;
  EFI_STATUS  Status;

  if (mReplayCount >= REPLAY_LIMIT) {
    gBS->CloseEvent (Event);
    return;
  }
  mReplayCount++;

  //
  // v9: never talk over a pause in progress, and never print before the
  // console exists (the entry point runs before the console drivers).
  //
  if (mInPause) {
    return;
  }

  if (!ConsoleLive ()) {
    return;
  }

#if HUMMER_ENABLE_PAUSE
  //
  // v10: do not wait for the entry point. The first pass with a live console
  // freezes the boot and reprints the log every PAUSE_STEP_S, so nothing can
  // paint over the evidence -- including UniXNU's own screen clears.
  //
  if (!mPauseDone) {
    mPauseDone = TRUE;
    DiagnosticPause ();
    return;
  }
#endif

  mReplaying = TRUE;
  PutAscii ("---- HUMMERMEM v12 replay ----\r\n");

  //
  // Verdict block: the answer first, evidence after.
  //
  if (mPayloadBase != 0) {
    PutAscii ("VERDICT: payload found at ");
    PutHex64 (mPayloadBase);
    PutAscii (" size ");
    PutHex64 (mPayloadSize);
    PutAscii ("\r\n");
    PutAscii (mVolumeInstalled ?
              "VERDICT: block device installed\r\n" :
              "VERDICT: block device INSTALL FAILED\r\n");
  } else {
    PutAscii ("VERDICT: payload NOT found by scan\r\n");
  }

  if (mSelfTestDone) {
    PutAscii (mSelfTestPass ?
              "VERDICT: selftest PASS (unixnu.toml readable)\r\n" :
              "VERDICT: selftest FAIL (no readable unixnu.toml)\r\n");
  }

  //
  // Live view of what UniXNU's LocateHandleBuffer(SimpleFileSystem) would
  // see right now: the ESP plus, once the FAT driver binds, our payload.
  //
  FsHandles = NULL;
  FsCount   = 0;
  Status = gBS->LocateHandleBuffer (
                  ByProtocol,
                  &mSimpleFileSystemGuid,
                  NULL,
                  &FsCount,
                  &FsHandles
                  );
  if (EFI_ERROR (Status) || (FsCount == 0)) {
    PutAscii ("FS: no file system volumes visible\r\n");
  } else {
    PutAscii ("FS: ");
    PutDec (FsCount);
    PutAscii (" file system volume(s) visible");
    if ((mPayloadBase != 0) && mVolumeInstalled && (FsCount < 2)) {
      PutAscii (" -- payload volume NOT connected");
    }
    PutAscii ("\r\n");
  }
  if (FsHandles != NULL) {
    gBS->FreePool (FsHandles);
  }

  PutAscii (mLog);
  PutAscii ("---- end of replay ----\r\n");
  mReplaying = FALSE;
}

/**
  The device tree address from whichever HOB the SEC built. 0 when neither
  exists. Both carry the same value (x0 of the previous stage); the stock
  Silicium HOB is preferred because it needs no Sec.c patch.
**/
STATIC
UINT64
FindDeviceTree (
  VOID
  )
{
  EFI_HOB_GUID_TYPE  *Hob;

  Hob = GetFirstGuidHob (&mSiliciumEntryArgHobGuid);
  if (Hob != NULL) {
    Line ("HUMMERMEM: fdt from silicium entry-arg hob");
    return *(UINT64 *)GET_GUID_HOB_DATA (Hob);
  }

  Hob = GetFirstGuidHob (&mHummerFdtHobGuid);
  if (Hob != NULL) {
    Line ("HUMMERMEM: fdt from hummer patched hob");
    return *(UINT64 *)GET_GUID_HOB_DATA (Hob);
  }

  Line ("HUMMERMEM: no fdt hob at all");
  return 0;
}

/**
  Try the /chosen initrd properties. Returns the volume base and fills Size,
  or returns NULL when /chosen does not describe a usable FAT32 volume.
**/
STATIC
CONST UINT8 *
InitrdFromChosen (
  IN  CONST VOID  *Fdt,
  IN  INT32       Chosen,
  OUT UINT64      *Size
  )
{
  STATIC CONST CHAR8  *StartNames[] = { "linux,initrd-start", "initrd-start" };
  STATIC CONST CHAR8  *EndNames[]   = { "linux,initrd-end",   "initrd-end" };
  UINTN               Index;

  *Size = 0;

  for (Index = 0; Index < 2; Index++) {
    INT32       StartLength;
    INT32       EndLength;
    CONST VOID  *StartProp;
    CONST VOID  *EndProp;
    UINT64      Start;
    UINT64      End;

    StartProp = FdtGetProp (Fdt, Chosen, StartNames[Index], &StartLength);
    EndProp   = FdtGetProp (Fdt, Chosen, EndNames[Index], &EndLength);
    if ((StartProp == NULL) || (EndProp == NULL) ||
        ((StartLength != 4) && (StartLength != 8)) ||
        ((EndLength != 4) && (EndLength != 8)))
    {
      continue;
    }

    Start = ReadCells (StartProp, StartLength / 4);
    End   = ReadCells (EndProp, EndLength / 4);
    LineHex ("HUMMERMEM: initrd start", Start);
    LineHex ("HUMMERMEM: initrd end", End);

    if (End <= Start) {
      Line ("HUMMERMEM: empty initrd range");
      return NULL;
    }

    *Size = Fat32VolumeSize ((CONST UINT8 *)(UINTN)Start);
    if (*Size < RAM_BLOCK_SIZE) {
      LineHex ("HUMMERMEM: initrd is not a FAT32 volume at", Start);
      *Size = 0;
      return NULL;
    }

    return (CONST UINT8 *)(UINTN)Start;
  }

  return NULL;
}

/**
  Some boot loaders embed the initrd in the tree itself (linux,initrd). The
  property data is inside the DT blob, so it is safe to publish in place.
**/
STATIC
CONST UINT8 *
InitrdInlineFromChosen (
  IN  CONST VOID  *Fdt,
  IN  INT32       Chosen,
  OUT UINT64      *Size
  )
{
  INT32       Length;
  CONST VOID  *Prop;
  UINT64      VolSize;

  *Size = 0;

  Prop = FdtGetProp (Fdt, Chosen, "linux,initrd", &Length);
  if ((Prop == NULL) || (Length <= 0)) {
    return NULL;
  }

  VolSize = Fat32VolumeSize ((CONST UINT8 *)Prop);
  if (VolSize < MIN_VOLUME_SIZE) {
    Line ("HUMMERMEM: inline linux,initrd is not a FAT32 volume");
    return NULL;
  }

  *Size = VolSize;
  return (CONST UINT8 *)Prop;
}

/**
  v12: take the payload from the handoff SEC built, no scanning involved.

  BootShim points SEC at the bytes the bootloader decompressed right after the
  firmware volume; SEC validates the LPAY container, reserves the range and
  publishes HUMMER_LINUX_PAYLOAD_HOB_GUID with the container's offsets. The
  FAT volume is the container's initrd slot. The BPB is still checked here so
  a mismatched header cannot hand this driver a bogus block count.
**/
STATIC
CONST UINT8 *
PayloadFromHob (
  OUT UINT64  *Size
  )
{
  EFI_HOB_GUID_TYPE   *Hob;
  HUMMER_PAYLOAD_HOB  *Payload;
  CONST UINT8         *Base;
  UINT64              VolSize;

  *Size = 0;

  Hob = GetFirstGuidHob (&mPayloadHobGuid);
  if (Hob == NULL) {
    Line ("HUMMERMEM: no embedded payload HOB");
    return NULL;
  }

  Payload = (HUMMER_PAYLOAD_HOB *)GET_GUID_HOB_DATA (Hob);

  PutAscii ("HUMMERMEM: payload HOB start ");
  PutHex64 (Payload->SourceStart);
  PutAscii (" size ");
  PutHex64 (Payload->SourceSize);
  PutAscii (" initrd ");
  PutHex64 ((UINT64)Payload->InitrdOffset);
  PutAscii ("+");
  PutHex64 ((UINT64)Payload->InitrdSize);
  PutAscii ("\r\n");

  if ((Payload->InitrdSize == 0) ||
      ((UINT64)Payload->InitrdOffset + Payload->InitrdSize > Payload->SourceSize))
  {
    Line ("HUMMERMEM: payload HOB has no usable initrd slot");
    return NULL;
  }

  Base = (CONST UINT8 *)(UINTN)(Payload->SourceStart + Payload->InitrdOffset);

  VolSize = Fat32VolumeSize (Base);
  if ((VolSize < MIN_VOLUME_SIZE) || (VolSize > MAX_VOLUME_SIZE)) {
    Line ("HUMMERMEM: payload HOB slot is not a FAT32 volume");
    return NULL;
  }

  if (VolSize > Payload->InitrdSize) {
    Line ("HUMMERMEM: payload HOB slot is shorter than its own BPB claims");
    return NULL;
  }

  LineHex ("HUMMERMEM: payload volume from HOB at", (UINT64)(UINTN)Base);
  LineHex ("HUMMERMEM: payload volume size", VolSize);

  mPayloadFromHob = TRUE;
  *Size = VolSize;
  return Base;
}

EFI_STATUS
EFIAPI
HummerBootMemoryDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  UINT64        Dtb;
  CONST VOID    *Fdt;
  INT32         Chosen;
  CONST UINT8   *Base;
  UINT64        Size;
#if HUMMER_ENABLE_SCAN
  UINT64        Found;
#endif
  EFI_HANDLE    Installed;
  EFI_EVENT     ReplayEvent;

  Line ("HUMMERMEM: v12 driver running");

  //
  // Arm the replay timer first, so every later line -- including the failure
  // paths below -- stays visible after UniXNU's menu clears the screen.
  // 3 seconds in 100 ns units; EFI_TIMER_PERIOD_SECONDS() lives in
  // UefiLib.h, which this module does not include, so spell the value out.
  //
  // v9: the first pass with a live console pauses the boot with the full log
  // on screen (DiagnosticPause), because this entry point runs before the
  // console drivers exist and cannot print anything itself.
  //
#if HUMMER_ENABLE_REPLAY
  if (!EFI_ERROR (gBS->CreateEvent (
                      EVT_TIMER | EVT_NOTIFY_SIGNAL,
                      TPL_APPLICATION,
                      ReplayLog,
                      NULL,
                      &ReplayEvent
                      )))
  {
    if (!EFI_ERROR (gBS->SetTimer (ReplayEvent, TimerPeriodic, 30000000))) {
      Line ("HUMMERMEM: log replays on screen every 3s");
    }
  }
#endif

  //
  // v8: dump the whole memory map before anything else. Whatever the scan
  // concludes, the map is the evidence for the next step.
  //
  DumpMemoryMap ();

  Base = NULL;
  Size = 0;

  //
  // v12: the embedded payload is authoritative. FDT and scanning only run
  // when the bootloader did not hand one over.
  //
  Base = PayloadFromHob (&Size);

  Dtb = FindDeviceTree ();
  if ((Dtb == 0) || ((Dtb & 3) != 0) || (FdtCheckHeader ((CONST VOID *)(UINTN)Dtb) != 0)) {
    if (Dtb != 0) {
      LineHex ("HUMMERMEM: x0 is not a device tree", Dtb);
    }
  } else {
    Fdt = (CONST VOID *)(UINTN)Dtb;
    LineHex ("HUMMERMEM: device tree size", (UINT64)FdtTotalSize (Fdt));

    Chosen = FdtPathOffset (Fdt, "/chosen");
    if (Chosen < 0) {
      Line ("HUMMERMEM: no /chosen node");
    } else {
      DumpChosenProps (Fdt, Chosen);

      if (Base == NULL) {
        Base = InitrdFromChosen (Fdt, Chosen, &Size);
        if (Base == NULL) {
          Base = InitrdInlineFromChosen (Fdt, Chosen, &Size);
        }
      }
    }

#if HUMMER_ENABLE_HIGHMEM
    //
    // v10: make the DT-declared DRAM readable before anything tries to use
    // it. Needed when the ramdisk lands above the 4 GiB ceiling sheng uses.
    //
    MapHighMemory (Fdt);
#endif
  }

#if HUMMER_ENABLE_SCAN
  if (Base == NULL) {
    Line ("HUMMERMEM: scanning memory for the payload");
    Found = ScanForPayload ();
    if (Found == 0) {
      Line ("HUMMERMEM: payload not found anywhere");
      mEntryDone = TRUE;
      return EFI_SUCCESS;
    }

    LineHex ("HUMMERMEM: payload found by scan at", Found);
    Base = (CONST UINT8 *)(UINTN)Found;
    Size = Fat32VolumeSize (Base);
    if ((Size < MIN_VOLUME_SIZE) || (Size > MAX_VOLUME_SIZE)) {
      Line ("HUMMERMEM: scanned candidate is not a sane FAT32 volume");
      mEntryDone = TRUE;
      return EFI_SUCCESS;
    }
  }
#else
  if (Base == NULL) {
    Line ("HUMMERMEM: payload not found (scan disabled at build time)");
    mEntryDone = TRUE;
    return EFI_SUCCESS;
  }
#endif

  Installed = NULL;
  InstallPayloadVolume (Base, Size, &Installed);
  VolumeSelfTest (Installed);
  mEntryDone = TRUE;
  return EFI_SUCCESS;
}
