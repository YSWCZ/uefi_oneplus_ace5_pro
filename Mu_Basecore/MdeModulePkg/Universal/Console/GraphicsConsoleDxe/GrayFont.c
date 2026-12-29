#include <PiDxe.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/ConsoleFont.h>
#include <Library/DxeServicesLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>

typedef struct {
  CHAR8 Magic[8];
  UINT16 Width;
  UINT16 Height;
  UINT16 Count;
  UINT16 Reserved;
} GRAY_FONT_HEADER;

STATIC GRAY_FONT_HEADER *mFont;
typedef struct {
  UINT16 Code;
  UINT16 Offset;
  UINT8 Advance;
  UINT8 Left;
  UINT8 Top;
  UINT8 Width;
  UINT8 Height;
  UINT8 Reserved;
} GLYPH;

STATIC GLYPH *mGlyphs;
STATIC UINT8 *mAlpha;

STATIC UINTN
FindGlyph (IN CHAR16 Character)
{
  UINTN Index;

  for (Index = 0; Index < mFont->Count; Index++) {
    if (mGlyphs[Index].Code == Character) {
      break;
    }
  }
  return Index;
}

STATIC BOOLEAN EFIAPI
HasGlyph (IN CHAR16 Character)
{
  return FindGlyph (Character) < mFont->Count;
}

STATIC UINTN EFIAPI
MeasureText (IN CONST CHAR16 *String, IN UINTN Count)
{
  UINTN Index, Offset, Width;

  Width = 0;
  for (Index = 0; Index < Count; Index++) {
    Offset = FindGlyph (String[Index]);
    if (Offset == mFont->Count) {
      Offset = FindGlyph (L'?');
    }
    Width += mGlyphs[Offset].Advance;
  }
  return Width;
}

STATIC EFI_STATUS EFIAPI
DrawText (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL *Gop,
  IN CONST CHAR16 *String,
  IN UINTN Count,
  IN UINTN X,
  IN UINTN Y,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Foreground,
  IN EFI_GRAPHICS_OUTPUT_BLT_PIXEL Background,
  IN BOOLEAN Proportional,
  IN UINTN CenterWidth
  )
{
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Buffer;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL *Pixel;
  EFI_STATUS Status;
  UINTN Index;
  UINTN Pen;
  UINTN Advance;
  UINTN Offset;
  UINTN Source;
  GLYPH *Glyph;
  UINTN Row;
  UINTN Column;
  UINTN Width;
  UINTN Height;
  UINTN Alpha;

  if (Gop == NULL || String == NULL || X >= Gop->Mode->Info->HorizontalResolution ||
      Y >= Gop->Mode->Info->VerticalResolution) {
    return EFI_INVALID_PARAMETER;
  }
  Count = MIN (Count, (Gop->Mode->Info->HorizontalResolution - X) / CONSOLE_FONT_WIDTH);
  Width = Proportional ? MeasureText (String, Count) : Count * CONSOLE_FONT_WIDTH;
  if (CenterWidth > Width) {
    X += (CenterWidth - Width) / 2;
  }
  if (X + Width > Gop->Mode->Info->HorizontalResolution) {
    return EFI_INVALID_PARAMETER;
  }
  Height = MIN (CONSOLE_FONT_HEIGHT, Gop->Mode->Info->VerticalResolution - Y);
  if (Width == 0) {
    return EFI_SUCCESS;
  }
  Buffer = AllocatePool (Width * Height * sizeof (*Buffer));
  if (Buffer == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  SetMem32 (Buffer, Width * Height * sizeof (*Buffer), ReadUnaligned32 ((UINT32 *)&Background));
  Pen = 0;
  for (Index = 0; Index < Count; Index++) {
    Offset = FindGlyph (String[Index]);
    Glyph = &mGlyphs[Offset == mFont->Count ? FindGlyph (L'?') : Offset];
    Advance = Proportional ? Glyph->Advance : CONSOLE_FONT_WIDTH;
    for (Row = 0; Row < Glyph->Height && Row + Glyph->Top < Height; Row++) {
      for (Column = 0; Column < Advance; Column++) {
        if (Advance >= Glyph->Advance) {
          Source = Column - (Advance - Glyph->Advance) / 2;
        } else {
          Source = Column * Glyph->Advance / Advance;
        }
        if (Source < Glyph->Left || Source >= Glyph->Left + Glyph->Width) {
          continue;
        }
        Offset = Row * Glyph->Width + Source - Glyph->Left;
        Alpha = mAlpha[Glyph->Offset + Offset / 2];
        Alpha = ((Offset & 1) ? (Alpha & 15) : (Alpha >> 4)) * 17;
        Pixel = &Buffer[(Row + Glyph->Top) * Width + Pen + Column];
        Pixel->Blue = (UINT8)((Alpha * Foreground.Blue + (255 - Alpha) * Background.Blue + 127) / 255);
        Pixel->Green = (UINT8)((Alpha * Foreground.Green + (255 - Alpha) * Background.Green + 127) / 255);
        Pixel->Red = (UINT8)((Alpha * Foreground.Red + (255 - Alpha) * Background.Red + 127) / 255);
        Pixel->Reserved = 0;
      }
    }
    Pen += Advance;
  }
  Status = Gop->Blt (Gop, Buffer, EfiBltBufferToVideo, 0, 0, X, Y, Width, Height, 0);
  FreePool (Buffer);
  return Status;
}

STATIC CONSOLE_FONT_PROTOCOL mProtocol = {HasGlyph, DrawText, MeasureText};
CONSOLE_FONT_PROTOCOL *mConsoleFont = &mProtocol;

EFI_STATUS
InitializeBitmapFont (IN EFI_HANDLE ImageHandle)
{
  EFI_STATUS Status;
  UINTN Size;
  UINTN Index;

  Status = GetSectionFromFv (&gConsoleFontProtocolGuid, EFI_SECTION_RAW, 0, (VOID **)&mFont, &Size);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Size < sizeof (*mFont) || CompareMem (mFont->Magic, "GSF30001", 8) != 0 ||
      mFont->Width != CONSOLE_FONT_WIDTH || mFont->Height != CONSOLE_FONT_HEIGHT ||
      mFont->Count == 0 || mFont->Reserved != 0 ||
      Size < sizeof (*mFont) + mFont->Count * sizeof (*mGlyphs)) {
    Status = EFI_COMPROMISED_DATA;
    goto Error;
  }
  mGlyphs = (GLYPH *)(mFont + 1);
  mAlpha = (UINT8 *)(mGlyphs + mFont->Count);
  Size -= sizeof (*mFont) + mFont->Count * sizeof (*mGlyphs);
  for (Index = 0; Index < mFont->Count; Index++) {
    GLYPH *Glyph = &mGlyphs[Index];
    if ((Index != 0 && mGlyphs[Index - 1].Code >= Glyph->Code) ||
        Glyph->Advance == 0 || Glyph->Advance > 20 ||
        Glyph->Left + Glyph->Width > Glyph->Advance ||
        Glyph->Top + Glyph->Height > CONSOLE_FONT_HEIGHT ||
        Glyph->Offset + (Glyph->Width * Glyph->Height + 1U) / 2 > Size) {
      Status = EFI_COMPROMISED_DATA;
      goto Error;
    }
  }
  if (!HasGlyph (L'?')) {
    Status = EFI_COMPROMISED_DATA;
    goto Error;
  }
  Status = gBS->InstallProtocolInterface (&ImageHandle, &gConsoleFontProtocolGuid, EFI_NATIVE_INTERFACE, &mProtocol);
  if (!EFI_ERROR (Status)) {
    return Status;
  }
Error:
  FreePool (mFont);
  mFont = NULL;
  return Status;
}
