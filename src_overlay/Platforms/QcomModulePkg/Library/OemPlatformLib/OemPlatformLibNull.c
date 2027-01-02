#include <Library/BaseLib.h>
#include <Library/OemPlatformLib.h>
#include <Library/PablI18n.h>
#include <Library/PrintLib.h>
#include <Protocol/SimpleTextIn.h>

EFI_STATUS
OemPlatformGetSerialNum (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *SerialBuf,
  IN  UINT32              BufLen
  )
{
  (VOID)Ops;
  if ((SerialBuf != NULL) && (BufLen > 0)) {
    SerialBuf[0] = '\0';
  }
  return EFI_UNSUPPORTED;
}

BOOLEAN
OemPlatformIsProtectedPartition (
  IN CONST CHAR16 *PartitionName
  )
{
  (VOID)PartitionName;
  return FALSE;
}

VOID
OemPlatformPublishFastbootVars (
  IN CONST OEM_FASTBOOT_OPS *Ops
  )
{
  (VOID)Ops;
}

VOID
OemPlatformRegisterFastbootCmds (
  IN CONST OEM_FASTBOOT_OPS *Ops
  )
{
  (VOID)Ops;
}

VOID
OemPlatformRefreshRpmbVars (
  IN CONST OEM_FASTBOOT_OPS *Ops
  )
{
  (VOID)Ops;
}

VOID
OemPlatformAppendRpmbInfo (
  IN CONST OEM_FASTBOOT_OPS *Ops
  )
{
  (VOID)Ops;
}

BOOLEAN
OemPlatformFormatBuildDisplayIdLine (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *Msg,
  IN  UINTN               MsgSize
  )
{
  (VOID)Ops;
  if ((Msg != NULL) && (MsgSize > 0)) {
    Msg[0] = '\0';
  }
  return FALSE;
}

VOID
OemPlatformFormatSerialLine (
  IN  CONST CHAR8 *SerialStr,
  OUT CHAR8       *Msg,
  IN  UINTN        MsgSize
  )
{
  if ((Msg == NULL) || (MsgSize == 0)) {
    return;
  }
  AsciiSPrint (Msg, MsgSize, PablStr (STR_OEM_SERIALNO_FMT),
               (SerialStr != NULL) ? SerialStr : "");
}

BOOLEAN
OemPlatformFormatSecondarySerialLine (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *Msg,
  IN  UINTN               MsgSize
  )
{
  (VOID)Ops;
  if ((Msg != NULL) && (MsgSize > 0)) {
    Msg[0] = '\0';
  }
  return FALSE;
}

BOOLEAN
OemPlatformFormatRegionLine (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *Msg,
  IN  UINTN               MsgSize,
  OUT OEM_UI_COLOR       *OutColor
  )
{
  (VOID)Ops;
  if ((Msg != NULL) && (MsgSize > 0)) {
    Msg[0] = '\0';
  }
  if (OutColor != NULL) {
    *OutColor = OEM_UI_COLOR_WHITE;
  }
  return FALSE;
}

BOOLEAN
OemPlatformSupportsRpmbRegionToggle (
  VOID
  )
{
  return FALSE;
}

EFI_STATUS
OemPlatformGetRpmbRegionTogglePlan (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *CurrentRegion,
  IN  UINT32              CurrentRegionLen,
  OUT CHAR8              *TargetRegion,
  IN  UINT32              TargetRegionLen
  )
{
  (VOID)Ops;
  if ((CurrentRegion != NULL) && (CurrentRegionLen > 0U)) {
    CurrentRegion[0] = '\0';
  }
  if ((TargetRegion != NULL) && (TargetRegionLen > 0U)) {
    TargetRegion[0] = '\0';
  }
  return EFI_UNSUPPORTED;
}

EFI_STATUS
OemPlatformToggleRpmbRegion (
  IN  CONST OEM_BOOT_OPS              *Ops,
  IN  OEM_WRITE_DEVINFO_OEM_PAYLOAD_FN WriteDevInfoOemPayload,
  OUT CHAR8                           *NewRegion OPTIONAL,
  IN  UINT32                           NewRegionLen
  )
{
  (VOID)Ops;
  (VOID)WriteDevInfoOemPayload;
  if ((NewRegion != NULL) && (NewRegionLen > 0U)) {
    NewRegion[0] = '\0';
  }
  return EFI_UNSUPPORTED;
}

VOID
OemPlatformAppendBootParams (
  IN CONST OEM_BOOT_OPS     *Ops,
  IN OEM_BOOT_PARAM_EMITTER  Emit,
  IN VOID                   *Ctx
  )
{
  (VOID)Ops;
  (VOID)Emit;
  (VOID)Ctx;
}

UINT32
OemPlatformPatchFirstStageInit (
  IN OUT UINT8  *InitBuf,
  IN     UINTN   InitSize
  )
{
  (VOID)InitBuf;
  (VOID)InitSize;
  return 0;
}

UINT32
OemPlatformGetFastbootHotkey (
  VOID
  )
{
  return SCAN_DOWN;
}

BOOLEAN
OemPlatformShouldSkipSpssKeyMintShare (
  VOID
  )
{
  return FALSE;
}
