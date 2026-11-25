#include <Uefi.h>
#include <Library/DeviceBootManagerLib.h>
#include <Library/RfsProtectionLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Protocol/FirmwareVolume2.h>

STATIC EFI_GUID mUniXNUGuid = {
  0x9B665204, 0xA133, 0x47A2, { 0x93, 0x96, 0x9E, 0x2B, 0x37, 0x0A, 0x4E, 0x25 }
};

STATIC VOID EFIAPI
DummyNotify (IN EFI_EVENT Event, IN VOID *Context)
{
}

//
// 定位固件卷里的 UniXNU.efi 并直接启动它，作为 boot 管理器。
// 绕过 Boot#### / BootOrder 变量注册（依赖 Variable 服务），
// 因为 hummer 的 RAM-backed Variable 服务无法可靠持久化 boot 选项。
//
STATIC
EFI_STATUS
LaunchUniXNU (VOID)
{
  EFI_STATUS                        Status;
  EFI_HANDLE                        *FvHandles;
  UINTN                             FvCount;
  EFI_FIRMWARE_VOLUME2_PROTOCOL     *Fv;
  EFI_FV_FILETYPE                   Type;
  EFI_FV_FILE_ATTRIBUTES            Attributes;
  UINTN                             Size;
  UINT32                            AuthStatus;
  MEDIA_FW_VOL_FILEPATH_DEVICE_PATH FileNode;
  EFI_DEVICE_PATH_PROTOCOL          *DevicePath;
  EFI_HANDLE                        ImageHandle;
  UINTN                             Index;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiFirmwareVolume2ProtocolGuid, NULL, &FvCount, &FvHandles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Index = 0; Index < FvCount; Index++) {
    Status = gBS->HandleProtocol (FvHandles[Index], &gEfiFirmwareVolume2ProtocolGuid, (VOID **)&Fv);
    if (EFI_ERROR (Status)) {
      continue;
    }

    Status = Fv->ReadFile (Fv, &mUniXNUGuid, NULL, &Size, &Type, &Attributes, &AuthStatus);
    if (!EFI_ERROR (Status)) {
      break;
    }
  }

  if (Index >= FvCount) {
    FreePool (FvHandles);
    return EFI_NOT_FOUND;
  }

  EfiInitializeFwVolDevicepathNode (&FileNode, &mUniXNUGuid);
  DevicePath = AppendDevicePathNode (DevicePathFromHandle (FvHandles[Index]), (EFI_DEVICE_PATH_PROTOCOL *)&FileNode);
  FreePool (FvHandles);

  if (DevicePath == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  ImageHandle = NULL;
  Status = gBS->LoadImage (FALSE, gImageHandle, DevicePath, NULL, 0, &ImageHandle);
  if (!EFI_ERROR (Status)) {
    Status = gBS->StartImage (ImageHandle, NULL, NULL);
  }

  FreePool (DevicePath);
  return Status;
}

EFI_HANDLE EFIAPI
DeviceBootManagerBeforeConsole (
  OUT EFI_DEVICE_PATH_PROTOCOL **DevicePath,
  OUT BDS_CONSOLE_CONNECT_ENTRY **PlatformConsoles)
{
  return NULL;
}

EFI_DEVICE_PATH_PROTOCOL ** EFIAPI
DeviceBootManagerAfterConsole (VOID)
{
  EFI_STATUS Status;
  EFI_EVENT InitEvent;

  //
  // 直接启动 UniXNU 作为 boot 管理器。
  // UniXNU 返回后（用户退出菜单）继续走标准 BDS 流程进 Mu 菜单。
  //
  // Connect everything FIRST: BdsEntry calls PlatformBootManagerAfterConsole
  // before its own EfiBootManagerConnectAll (BdsEntry.c: AfterConsole at
  // line 971, ConnectAll in the later load-option processing). Without this,
  // HummerBootMemoryDxe's freshly installed BlockIo never gets DiskIo/FAT
  // layered on top, UniXNU's LocateHandleBuffer(SimpleFileSystem) finds
  // nothing, and the menu shows only the built-in configuration.
  // (TRUE = recursive match, connect all child handles too.)
  //
  gBS->ConnectController (NULL, NULL, NULL, TRUE);

  LaunchUniXNU ();

  Status = gBS->CreateEventEx (
    EVT_NOTIFY_SIGNAL, TPL_CALLBACK, DummyNotify, NULL,
    &gSdCardInitGuid, &InitEvent);
  if (!EFI_ERROR (Status)) {
    gBS->SignalEvent (InitEvent);
    gBS->CloseEvent (InitEvent);
  }

  gBS->SetWatchdogTimer (0, 0, 0, NULL);
  return NULL;
}

EFI_DEVICE_PATH_PROTOCOL ** EFIAPI
DeviceBootManagerOnDemandConInConnect (VOID)
{
  EFI_STATUS Status;
  EFI_EVENT InitEvent;

  Status = gBS->CreateEventEx (
    EVT_NOTIFY_SIGNAL, TPL_CALLBACK, DummyNotify, NULL,
    &gUsbControllerInitGuid, &InitEvent);
  if (!EFI_ERROR (Status)) {
    gBS->SignalEvent (InitEvent);
    gBS->CloseEvent (InitEvent);
  }
  return NULL;
}

VOID EFIAPI
DeviceBootManagerProcessBootCompletion (
  OUT EFI_BOOT_MANAGER_LOAD_OPTION *BootOption)
{
}

EFI_STATUS EFIAPI
DeviceBootManagerPriorityBoot (
  IN OUT EFI_BOOT_MANAGER_LOAD_OPTION *BootOption)
{
  return EFI_SUCCESS;
}

VOID EFIAPI
DeviceBootManagerUnableToBoot (VOID)
{
}

VOID EFIAPI
DeviceBootManagerBdsEntry (VOID)
{
  ProtectRfsSharedArea ();
}
