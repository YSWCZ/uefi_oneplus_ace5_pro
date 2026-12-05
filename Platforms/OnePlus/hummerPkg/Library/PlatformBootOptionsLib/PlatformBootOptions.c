#include <Uefi.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/PlatformBootOptionsLib.h>
#include <BootOptions.h>

STATIC EFI_GUID mInternalStorageMenuGuid = HUMMER_INTERNAL_MENU_FILE_GUID;
STATIC EFI_GUID mHummerLinuxBootGuid = HUMMER_LINUX_BOOT_FILE_GUID;

STATIC EFI_GUID mUniXNUGuid = {
  0x9B665204, 0xA133, 0x47A2, { 0x93, 0x96, 0x9E, 0x2B, 0x37, 0x0A, 0x4E, 0x25 }
};

VOID
GetPlatformBootOptions (
  OUT EFI_PLATFORM_BOOT_OPTION **BootOption,
  OUT UINT8 *BootOptionCount)
{
  *BootOptionCount = 0;
  *BootOption = AllocateZeroPool (sizeof (**BootOption) * 4);
  if (*BootOption == NULL) {
    return;
  }
  (*BootOption)[0].AppName = L"UniXNU";
  (*BootOption)[0].AppGuid = &mUniXNUGuid;
  (*BootOption)[0].LoadAttribute = LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP;
  (*BootOption)[1].AppName = L"Internal";
  (*BootOption)[1].AppGuid = &mInternalStorageMenuGuid;
  (*BootOption)[1].LoadAttribute = LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP;
  (*BootOption)[2].AppName = L"Linux";
  (*BootOption)[2].AppGuid = &mHummerLinuxBootGuid;
  (*BootOption)[2].LoadAttribute = LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP;
  (*BootOption)[3].AppName = L"Mass Storage";
  (*BootOption)[3].AppGuid = FixedPcdGetPtr (PcdMassStorageFile);
  (*BootOption)[3].LoadAttribute = LOAD_OPTION_ACTIVE | LOAD_OPTION_CATEGORY_APP;
  *BootOptionCount = 4;
}
