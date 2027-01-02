#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/OemPlatformLib.h>
#include <Library/PcdLib.h>
#include <Library/PablI18n.h>
#include <Library/PrintLib.h>
#include <Protocol/SimpleTextIn.h>

STATIC BOOLEAN
ContainsAsciiMarker (
  IN CONST UINT8  *Buf,
  IN UINTN         BufSize,
  IN CONST CHAR8  *Marker,
  IN UINTN         MarkerLen
  )
{
  UINTN i;

  if ((Buf == NULL) || (Marker == NULL) || (MarkerLen == 0) ||
      (BufSize < MarkerLen)) {
    return FALSE;
  }

  for (i = 0; i <= BufSize - MarkerLen; i++) {
    if ((Buf[i] == (UINT8)Marker[0]) &&
        (CompareMem (Buf + i, Marker, MarkerLen) == 0)) {
      return TRUE;
    }
  }

  return FALSE;
}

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
  STATIC CONST CHAR8 MiProductMarker[] = "InjectMiProductMountEntries";
  UINTN Offset;
  UINT32 Hits = 0;

  if ((InitBuf == NULL) || (InitSize < 64)) {
    return 0;
  }

  /* Require AArch64 ELF binary */
  if ((InitBuf[0] != 0x7FU) || (InitBuf[1] != 'E') ||
      (InitBuf[2] != 'L')  || (InitBuf[3] != 'F')) {
    return 0;
  }

  /* Only patch HyperOS init binaries containing InjectMiProductMountEntries */
  if (!ContainsAsciiMarker (InitBuf, InitSize, MiProductMarker, sizeof (MiProductMarker) - 1)) {
    return 0;
  }

  for (Offset = 0; Offset + 4 <= InitSize; Offset += 4) {
    UINT32 Insn = 0;
    UINT32 Rd;
    UINTN Delta;

    CopyMem (&Insn, InitBuf + Offset, sizeof (Insn));
    if ((Insn & 0xFFFFFFE0U) == 0x529A8020U) {
      /* MOVZ Wd, #0xD401 followed by MOVK Wd, #0x4, LSL #16 -> clear AVB bit 14 (0x4000) */
      Rd = Insn & 0x1FU;
      for (Delta = 4; (Delta <= 64) && (Offset + Delta + 4 <= InitSize); Delta += 4) {
        UINT32 NextInsn = 0;
        CopyMem (&NextInsn, InitBuf + Offset + Delta, sizeof (NextInsn));
        if (NextInsn == (0x72A00080U | Rd)) {
          UINT32 PatchedInsn = 0x52928020U | Rd;
          CopyMem (InitBuf + Offset, &PatchedInsn, sizeof (PatchedInsn));
          DEBUG ((EFI_D_WARN,
                  "OemXiaomi: patched InjectMiProductMountEntries AVB flags @ 0x%lx (w%u, 0x0004D401 -> 0x00049401)\n",
                  (UINT64)Offset, Rd));
          Hits++;
          break;
        }
      }
    } else if ((Insn & 0xFFFFFFE0U) == 0x52A00080U) {
      /* MOVZ Wd, #0x4, LSL #16 followed by MOVK Wd, #0xD401 -> clear AVB bit 14 (0x4000) */
      Rd = Insn & 0x1FU;
      for (Delta = 4; (Delta <= 64) && (Offset + Delta + 4 <= InitSize); Delta += 4) {
        UINT32 NextInsn = 0;
        CopyMem (&NextInsn, InitBuf + Offset + Delta, sizeof (NextInsn));
        if (NextInsn == (0x729A8020U | Rd)) {
          UINT32 PatchedInsn = 0x72928020U | Rd;
          CopyMem (InitBuf + Offset + Delta, &PatchedInsn, sizeof (PatchedInsn));
          DEBUG ((EFI_D_WARN,
                  "OemXiaomi: patched InjectMiProductMountEntries AVB flags @ 0x%lx (w%u, 0x0004D401 -> 0x00049401)\n",
                  (UINT64)(Offset + Delta), Rd));
          Hits++;
          break;
        }
      }
    }
  }

  return Hits;
}

UINT32
OemPlatformGetFastbootHotkey (
  VOID
  )
{
  DEBUG ((EFI_D_WARN,
          "OemXiaomi: PABL fastboot hotkey = VolUp+VolDown (SCAN_ESC=0x%x)\n",
          SCAN_ESC));
  return SCAN_ESC;
}

BOOLEAN
OemPlatformShouldSkipSpssKeyMintShare (
  VOID
  )
{
  if (!FixedPcdGetBool (PcdOemXiaomiSkipSpssShare)) {
    return FALSE;
  }
  /* Some Xiaomi firmware does not expose a usable SPSS protocol
     function table. KeyMint RoT/BootState/VBH are provisioned before
     this optional share, so skip it when the device PCD enables this
     compatibility path. */
  DEBUG ((EFI_D_ERROR,
          "OemXiaomi: skipping unusable SPSS KeyMint share\n"));
  return TRUE;
}
