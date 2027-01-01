/*
 * Copyright (c) 2026 PABL-FB Contributors. All rights reserved.
 * SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
 *
 * UI-agnostic data model: device info collection, formatting, dirty checks,
 * menu page builders, keypad probing, and UI profile resolution.
 */

#include "AutoGen.h"
#include "FastbootVersionInfo.h"
#ifndef PABL_FB_VERSION_STR
#define PABL_FB_VERSION_STR __DATE__
#endif
#ifndef PABL_FB_VERSION_NAME
#define PABL_FB_VERSION_NAME "v0.0.0-dev"
#endif

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BootLinux.h>
#include <Library/Debug.h>
#include <Library/DebugLib.h>
#include <Library/DeviceInfo.h>
#include <Library/DrawUI.h>
#include <Library/FastbootMenu.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/OemPlatformLib.h>
#include <Library/PablCanvas.h>
#include <Library/PablI18n.h>
#include <Library/PablLogReader.h>
#include <Library/PablUiModel.h>
#include <Library/PartitionTableUpdate.h>
#include <Library/PrintLib.h>
#include <Library/SuperPartition.h>
#include <Library/TrailingBoot.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include "PablBatteryCheck.h"
#include <Library/YupeiVoltage.h>
#include <Protocol/EFIVerifiedBoot.h>
#include <Uefi.h>

PABL_UI_DIRTY_STATE gPablUiDirtyState;

VOID
PablUiFormatBatteryInfo (
  OUT CHAR8   *Msg,
  IN  UINTN    MsgSize,
  OUT UINT32  *FgColor,
  OUT BOOLEAN *OutIsLowWarn OPTIONAL
  )
{
  EFI_STATUS                Status;
  EFI_CHARGER_EX_PROTOCOL  *ChgDetectProtocol = NULL;
  EFI_CHARGER_EX_FLASH_INFO FlashInfo = {0};
  UINT32                    BattVoltage = 0U;

  if (OutIsLowWarn != NULL) {
    *OutIsLowWarn = FALSE;
  }
  AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_BATT_UNAVAIL));
  *FgColor = BGR_YELLOW;

  if (FixedPcdGet32 (PcdPablBatteryFallbackMv) != 0U) {
    PABL_BATTERY_RESULT Result = PablCheckBattery (&FlashInfo);
#ifdef YUPEI_VADC
    if (Result == PablBatteryUnknown || Result == PablBatteryUnverified) {
      CONST CHAR8 *Source = "vadc";
      BattVoltage = YupeiReadAdcMv ();
      if (BattVoltage == 0U) {
        BattVoltage = YupeiDisplayMv (FALSE, &Source);
      }
      if (BattVoltage != 0) {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_BATT_MV_FMT), BattVoltage);
        AsciiStrCatS (Msg, MsgSize, "  ");
        AsciiStrCatS (Msg, MsgSize, Source);
        return;
      }
    }
#endif
    if (Result == PablBatteryUnknown) {
      // A voltage-only sample is for display, never a decision to allow flashing.
      BOOLEAN Present = FALSE;
      Status = gBS->LocateProtocol (&gChargerExProtocolGuid, NULL,
                                    (VOID **)&ChgDetectProtocol);
      if (Status == EFI_SUCCESS && ChgDetectProtocol != NULL &&
          ChgDetectProtocol->Revision >= CHARGER_EX_REVISION &&
          ChgDetectProtocol->GetBatteryPresence != NULL &&
          ChgDetectProtocol->GetBatteryVoltage != NULL &&
          ChgDetectProtocol->GetBatteryPresence (&Present) == EFI_SUCCESS &&
          Present == TRUE &&
          ChgDetectProtocol->GetBatteryVoltage (&BattVoltage) == EFI_SUCCESS &&
          PablBatteryMvInRange (BattVoltage) &&
          BattVoltage != FixedPcdGet32 (PcdPablBatteryFallbackMv)) {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_BATT_MV_FMT), BattVoltage);
        return;
      }
    }
    if (Result == PablBatteryUnknown || Result == PablBatteryUnverified) {
#ifdef YUPEI_VADC
      BattVoltage = YupeiBootMv ();
      if (BattVoltage != 0U) {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_BATT_BOOT_MV_FMT), BattVoltage);
      }
#endif
      return;
    }
    AsciiSPrint (
        Msg, MsgSize, PablStr (STR_BATT_FLASH_FMT),
        FlashInfo.BattCurrVoltage, FlashInfo.BattRequiredVoltage,
        Result == PablBatteryOk ? PablStr (STR_BATT_OK) :
        Result == PablBatteryLow ? PablStr (STR_BATT_LOW_WARN) :
                                   PablStr (STR_OEM_VAL_UNAVAIL));
    *FgColor = Result == PablBatteryOk ? BGR_GREEN : BGR_RED;
    if (OutIsLowWarn != NULL) {
      *OutIsLowWarn = (Result == PablBatteryLow);
    }
    return;
  }

  Status = gBS->LocateProtocol (&gChargerExProtocolGuid, NULL,
                                (VOID **)&ChgDetectProtocol);
  if (EFI_ERROR (Status) || (ChgDetectProtocol == NULL)) {
    return;
  }

  if (ChgDetectProtocol->Revision >= CHARGER_EX_REVISION) {
    Status = ChgDetectProtocol->IsPowerOk (
        EFI_CHARGER_EX_POWER_FLASH_BATTERY_VOLTAGE_TYPE, &FlashInfo);
    if (!EFI_ERROR (Status)) {
      BOOLEAN IsOk = FlashInfo.bCanFlash &&
                     (FlashInfo.BattCurrVoltage >= FlashInfo.BattRequiredVoltage);
      AsciiSPrint (
          Msg, MsgSize,
          PablStr (STR_BATT_FLASH_FMT),
          FlashInfo.BattCurrVoltage,
          FlashInfo.BattRequiredVoltage,
          IsOk ? PablStr (STR_BATT_OK) : PablStr (STR_BATT_LOW_WARN));
      *FgColor = IsOk ? BGR_GREEN : BGR_RED;
      if (OutIsLowWarn != NULL) {
        *OutIsLowWarn = !IsOk;
      }
      return;
    }
  }

  Status = ChgDetectProtocol->GetBatteryVoltage (&BattVoltage);
  if (!EFI_ERROR (Status)) {
    AsciiSPrint (Msg, MsgSize, PablStr (STR_BATT_MV_FMT), BattVoltage);
    *FgColor = BGR_WHITE;
  }
}

BOOLEAN
PablUiFormatLateNightTip (
  OUT CHAR8 *Msg,
  IN  UINTN  MsgSize
  )
{
  UINT32 LocalHour = 0U;
  UINT32 LocalMin = 0U;

  if ((Msg == NULL) || (MsgSize == 0U)) {
    return FALSE;
  }
  Msg[0] = '\0';

  if (!PablQueryRtcLocalTime (&LocalHour, &LocalMin)) {
    return FALSE;
  }
  if (LocalHour >= 6U) {
    return FALSE;
  }

  AsciiSPrint (Msg, MsgSize, PablStr (STR_LATE_NIGHT_TIP_FMT),
               LocalHour, LocalMin);
  return TRUE;
}

VOID
PablUiFormatTrailingBootInfo (
  OUT CHAR8  *Msg,
  IN  UINTN   MsgSize,
  OUT UINT32 *FgColor
  )
{
  typedef enum {
    TB_STATE_PRESENT = 0,
    TB_STATE_ABSENT,
    TB_STATE_CORRUPT,
    TB_STATE_UNAVAILABLE
  } TB_UI_STATE;

  EFI_STATUS              Status;
  EFI_STATUS              RotStatus;
  CHAR16                  BootPartName[MAX_GPT_NAME_SIZE];
  PABL_TRAILING_BOOT_META Meta;
  NO_AVB_OEM_ROT_INFO     RotInfo;
  TB_UI_STATE             TbState = TB_STATE_UNAVAILABLE;
  CHAR8                   SizeStr[32] = "";
  CONST CHAR8            *OemSrc = "unknown";
  BOOLEAN                 OemKeyOk = FALSE;

  ZeroMem (BootPartName, sizeof (BootPartName));
  ZeroMem (&Meta, sizeof (Meta));
  ZeroMem (&RotInfo, sizeof (RotInfo));

  Status = ResolveBootPartitionForSlot (NULL, BootPartName,
                                        ARRAY_SIZE (BootPartName));
  if (!EFI_ERROR (Status)) {
    Status = ReadTrailingBootMeta (BootPartName, &Meta);
    if (!EFI_ERROR (Status)) {
      TbState = TB_STATE_PRESENT;
      if (Meta.PayloadSize >= (1024ULL * 1024ULL)) {
        UINT64 MiB = Meta.PayloadSize / (1024ULL * 1024ULL);
        UINT64 Tenths = ((Meta.PayloadSize % (1024ULL * 1024ULL)) * 10ULL) /
                        (1024ULL * 1024ULL);
        AsciiSPrint (SizeStr, sizeof (SizeStr), "%lu.%lu MiB, v%u",
                     MiB, Tenths, Meta.HeaderVersion);
      } else {
        UINT64 KiB = (Meta.PayloadSize + 1023ULL) / 1024ULL;
        AsciiSPrint (SizeStr, sizeof (SizeStr), "%lu KiB, v%u",
                     KiB, Meta.HeaderVersion);
      }
    } else if (Status == EFI_NOT_FOUND) {
      TbState = TB_STATE_ABSENT;
    } else {
      TbState = TB_STATE_CORRUPT;
    }
  } else {
    TbState = TB_STATE_UNAVAILABLE;
  }

  if (IsAvb2ModeDetected ()) {
    BOOLEAN PtOn = IsAvb2PassthroughEnabled ();
    switch (TbState) {
    case TB_STATE_PRESENT:
      AsciiSPrint (Msg, MsgSize,
                   PablStr (PtOn ? STR_TB_AVB2_PT_PRESENT_FMT
                                 : STR_TB_AVB2_BLK_PRESENT_FMT),
                   SizeStr);
      *FgColor = PtOn ? BGR_GREEN : BGR_YELLOW;
      break;
    case TB_STATE_ABSENT:
      AsciiSPrint (Msg, MsgSize, "%a",
                   PablStr (PtOn ? STR_TB_AVB2_PT_ABSENT
                                 : STR_TB_AVB2_BLK_ABSENT));
      *FgColor = BGR_YELLOW;
      break;
    case TB_STATE_CORRUPT:
      AsciiSPrint (Msg, MsgSize, "%a",
                   PablStr (PtOn ? STR_TB_AVB2_PT_CORRUPT
                                 : STR_TB_AVB2_BLK_CORRUPT));
      *FgColor = BGR_RED;
      break;
    case TB_STATE_UNAVAILABLE:
    default:
      AsciiSPrint (Msg, MsgSize, "%a",
                   PablStr (PtOn ? STR_TB_AVB2_PT_UNAVAIL
                                 : STR_TB_AVB2_BLK_UNAVAIL));
      *FgColor = BGR_YELLOW;
      break;
    }
    return;
  }

  if (IsNoAvbRealOrangeActive ()) {
    switch (TbState) {
    case TB_STATE_PRESENT:
      AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_ORANGE_PRESENT_FMT), SizeStr);
      *FgColor = BGR_ORANGE;
      break;
    case TB_STATE_ABSENT:
      AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_ORANGE_ABSENT));
      *FgColor = BGR_YELLOW;
      break;
    case TB_STATE_CORRUPT:
      AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_ORANGE_CORRUPT));
      *FgColor = BGR_RED;
      break;
    case TB_STATE_UNAVAILABLE:
    default:
      AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_ORANGE_UNAVAIL));
      *FgColor = BGR_YELLOW;
      break;
    }
    return;
  }

  RotStatus = InspectNoAvbOemRot (NULL, 0, &RotInfo);
  if (RotInfo.SourceName[0] != '\0') {
    OemSrc = RotInfo.SourceName;
  }
  OemKeyOk = (!EFI_ERROR (RotStatus) &&
              RotInfo.HasPublicKey &&
              RotInfo.FromOemPartition);

  switch (TbState) {
  case TB_STATE_PRESENT:
    if (!OemKeyOk) {
      if (EFI_ERROR (RotStatus) || !RotInfo.HasPublicKey) {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_PRESENT_ERR_FMT), SizeStr);
      } else {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_PRESENT_FALLBACK_FMT),
                     SizeStr, OemSrc);
      }
      *FgColor = BGR_RED;
    } else if (RotInfo.TrailingBootPkMatchesOem) {
      AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_PRESENT_MATCH_FMT),
                   SizeStr, OemSrc);
      *FgColor = BGR_GREEN;
    } else if (RotInfo.HasTrailingBootAvb && (RotInfo.TrailingBootPkLen > 0)) {
      AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_PRESENT_MISMATCH_FMT),
                   SizeStr, OemSrc);
      *FgColor = BGR_RED;
    } else {
      AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_PRESENT_NOAVB_FMT),
                   SizeStr, OemSrc);
      *FgColor = BGR_RED;
    }
    break;
  case TB_STATE_ABSENT:
    if (!OemKeyOk) {
      if (EFI_ERROR (RotStatus) || !RotInfo.HasPublicKey) {
        AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_ABSENT_ERR));
      } else {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_ABSENT_FALLBACK_FMT), OemSrc);
      }
      *FgColor = BGR_RED;
    } else {
      AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_ABSENT_READY_FMT), OemSrc);
      *FgColor = BGR_YELLOW;
    }
    break;
  case TB_STATE_CORRUPT:
    if (!OemKeyOk) {
      if (EFI_ERROR (RotStatus) || !RotInfo.HasPublicKey) {
        AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_CORRUPT_ERR));
      } else {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_CORRUPT_FALLBACK_FMT), OemSrc);
      }
    } else {
      AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_CORRUPT_READY_FMT), OemSrc);
    }
    *FgColor = BGR_RED;
    break;
  case TB_STATE_UNAVAILABLE:
  default:
    if (!OemKeyOk) {
      if (EFI_ERROR (RotStatus) || !RotInfo.HasPublicKey) {
        AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_UNAVAIL_ERR));
      } else {
        AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_UNAVAIL_FALLBACK_FMT), OemSrc);
      }
      *FgColor = BGR_RED;
    } else {
      AsciiSPrint (Msg, MsgSize, PablStr (STR_TB_UNAVAIL_READY_FMT), OemSrc);
      *FgColor = BGR_YELLOW;
    }
    break;
  }
}

STATIC UINT32
MapOemUiColor (IN OEM_UI_COLOR Color)
{
  switch (Color) {
  case OEM_UI_COLOR_YELLOW:
    return BGR_YELLOW;
  case OEM_UI_COLOR_RED:
    return BGR_RED;
  case OEM_UI_COLOR_GREEN:
    return BGR_GREEN;
  case OEM_UI_COLOR_CYAN:
    return BGR_CYAN;
  case OEM_UI_COLOR_WHITE:
  default:
    return BGR_WHITE;
  }
}

VOID
PablUiFormatSuperInfo (
  OUT CHAR8  *Msg,
  IN  UINTN   MsgSize,
  OUT UINT32 *FgColor,
  IN  BOOLEAN ForceRefresh
  )
{
  EFI_STATUS                  Status;
  CONST SUPER_PARTITION_STATE *State = NULL;
  CONST CHAR8                 *SlotStr;
  CHAR8                       ShortReason[48];

  AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_SUPER_UNAVAIL));
  *FgColor = BGR_YELLOW;

  Status = InspectSuperPartitionState (ForceRefresh, &State);
  if (EFI_ERROR (Status) || (State == NULL)) {
    return;
  }

  SlotStr = (State->ActiveSlotSuffix[0] != '\0')
                ? State->ActiveSlotSuffix
                : PablStr (STR_INFO_NON_AB);

  if (State->Healthy) {
    if (State->VabUnmergedCount > 0U) {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_SUPER_HEALTHY_VAB_FMT),
                   SlotStr, State->PartitionCount,
                   SuperSnapshotStatusToString (State->SnapshotMergeStatus));
      *FgColor = BGR_YELLOW;
    } else {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_SUPER_HEALTHY_FMT),
                   SlotStr, State->PartitionCount);
      *FgColor = BGR_GREEN;
    }
    return;
  }

  AsciiStrnCpyS (ShortReason, sizeof (ShortReason),
                 (State->SummaryReason[0] != '\0')
                     ? State->SummaryReason
                     : "unhealthy",
                 sizeof (ShortReason) - 1U);
  if (AsciiStrLen (State->SummaryReason) >= sizeof (ShortReason)) {
    AsciiStrCpyS (ShortReason + sizeof (ShortReason) - 4U, 4U, "...");
  }

  AsciiSPrint (Msg, MsgSize, PablStr (STR_SUPER_UNHEALTHY_FMT), ShortReason);
  *FgColor = BGR_RED;
}

STATIC VOID
AppendFormattedDevInfoRow (
  OUT    PABL_DEVINFO_ROW *Rows,
  IN OUT UINT32           *InOutCount,
  IN     CONST CHAR8      *RawLine,
  IN     UINT32            LegacyColor
  )
{
  PABL_DEVINFO_ROW *Dst;
  CONST CHAR8      *Sep;

  if ((Rows == NULL) || (InOutCount == NULL) ||
      (*InOutCount >= PABL_MAX_DEVINFO_ROWS) ||
      (RawLine == NULL) || (RawLine[0] == '\0')) {
    return;
  }

  Dst = &Rows[*InOutCount];
  ZeroMem (Dst, sizeof (*Dst));
  Dst->LegacyColor = LegacyColor;

  Sep = AsciiStrStr (RawLine, " - ");
  if (Sep != NULL) {
    UINTN KeyLen = (UINTN)(Sep - RawLine);
    if (KeyLen >= sizeof (Dst->Key)) {
      KeyLen = sizeof (Dst->Key) - 1U;
    }
    AsciiStrnCpyS (Dst->Key, sizeof (Dst->Key), RawLine, KeyLen);
    AsciiStrnCpyS (Dst->Value, sizeof (Dst->Value), Sep + 3,
                   sizeof (Dst->Value) - 1U);
  } else {
    AsciiStrnCpyS (Dst->Key, sizeof (Dst->Key), PablStr (STR_INFO_TITLE),
                   sizeof (Dst->Key) - 1U);
    AsciiStrnCpyS (Dst->Value, sizeof (Dst->Value), RawLine,
                   sizeof (Dst->Value) - 1U);
  }

  (*InOutCount)++;
}

VOID
PablUiUpdateBatteryCache (
  IN OUT PABL_UI_DIRTY_STATE *State,
  IN     CONST CHAR8         *RawMsg,
  IN     UINT32               FgColor,
  IN     BOOLEAN              IsLowWarn,
  IN     UINT64               NowMs
  )
{
  if (State == NULL) {
    return;
  }
  AsciiStrnCpyS (State->LastBatteryRawMsg, sizeof (State->LastBatteryRawMsg),
                 (RawMsg != NULL) ? RawMsg : "",
                 sizeof (State->LastBatteryRawMsg) - 1U);
  State->LastBatteryFgColor = FgColor;
  State->LastBatteryLowWarn = IsLowWarn;
  State->LastBatteryRefreshMs = NowMs;
  State->BatteryRefreshInitialized = TRUE;
}

VOID
PablUiCollectDeviceInfoRows (
  OUT PABL_DEVINFO_ROW *Rows,
  OUT UINT32           *OutCount,
  IN  BOOLEAN           ForceSuperRefresh
  )
{
  UINT32       Count = 0U;
  CHAR8        LineBuf[MAX_MSG_SIZE];
  CHAR8        StrTemp[MAX_RSP_SIZE];
  CHAR8        StrTemp1[MAX_RSP_SIZE];
  CHAR8        SlotSuffix[MAX_GPT_NAME_SIZE];
  UINT32       FgColor;
  OEM_UI_COLOR OemColor;
  BOOLEAN      IsLowBatt = FALSE;

  if (OutCount != NULL) {
    *OutCount = 0U;
  }
  if (Rows == NULL) {
    return;
  }

  /* Product Name */
  AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_PRODUCT_FMT),
               (CONST CHAR8 *)FixedPcdGetPtr (PcdABLProduct));
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);

  /* Variant */
  ZeroMem (StrTemp, sizeof (StrTemp));
  ZeroMem (StrTemp1, sizeof (StrTemp1));
  BoardHwPlatformName (StrTemp, sizeof (StrTemp));
  GetRootDeviceType (StrTemp1, sizeof (StrTemp1));
  AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_VARIANT_FMT),
               StrTemp, StrTemp1);
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);

  /* PABL-FB Version */
  {
    CHAR8  UpdVerName[32] = "";
    UINT32 UpdVerCode = 0U;
    if (IsPostAblUpdateAvailable (UpdVerName, sizeof (UpdVerName), &UpdVerCode)) {
      AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_VERSION_UPD_FMT),
                   PABL_FB_VERSION_STR, UpdVerName, UpdVerCode);
      AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_YELLOW);
    } else {
      AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_VERSION_FMT),
                   PABL_FB_VERSION_STR);
      AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);
    }
  }

  /* Optional OEM Build Display ID */
  if (OemPlatformFormatBuildDisplayIdLine (GetOemBootOps (),
                                           LineBuf, sizeof (LineBuf))) {
    AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);
  }

  /* Primary Serial / GSN */
  ZeroMem (StrTemp, sizeof (StrTemp));
  BoardSerialNum (StrTemp, MAX_RSP_SIZE);
  OemPlatformFormatSerialLine (StrTemp, LineBuf, sizeof (LineBuf));
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);

  /* Optional Secondary Serial / PSN */
  if (OemPlatformFormatSecondarySerialLine (GetOemBootOps (),
                                            LineBuf, sizeof (LineBuf))) {
    AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);
  }

  /* Secure Boot & Device State (gated on PcdPablNoAvbSupported) */
  if (FixedPcdGetBool (PcdPablNoAvbSupported)) {
    AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_SECURE_BOOT_FMT),
                 IsSecureBootEnabled () ? PablStr (STR_INFO_YES)
                                        : PablStr (STR_INFO_NO));
    AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);

    AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_DEVICE_STATE_FMT),
                 IsUnlocked () ? PablStr (STR_INFO_UNLOCKED)
                               : PablStr (STR_INFO_LOCKED));
    AppendFormattedDevInfoRow (Rows, &Count, LineBuf,
                               IsUnlocked () ? BGR_RED : BGR_GREEN);
  }

  /* Current Slot */
  ZeroMem (SlotSuffix, sizeof (SlotSuffix));
  UnicodeStrToAsciiStrS (GetCurrentSlotSuffix ().Suffix,
                         SlotSuffix, sizeof (SlotSuffix));
  AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_CURRENT_SLOT_FMT),
               (SlotSuffix[0] != '\0') ? SlotSuffix : PablStr (STR_INFO_NON_AB));
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_WHITE);

  /* Primary Boot OS */
  AsciiSPrint (LineBuf, sizeof (LineBuf), PablStr (STR_INFO_PRIMARY_OS_FMT),
               GetPrimaryBootTargetDisplayName (GetPrimaryBootTarget ()));
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_CYAN);

  /* Trailing Boot */
  FgColor = BGR_WHITE;
  PablUiFormatTrailingBootInfo (LineBuf, sizeof (LineBuf), &FgColor);
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, FgColor);

  /* Optional OEM Region */
  OemColor = OEM_UI_COLOR_WHITE;
  if (OemPlatformFormatRegionLine (GetOemBootOps (), LineBuf, sizeof (LineBuf),
                                   &OemColor)) {
    FgColor = MapOemUiColor (OemColor);
    AppendFormattedDevInfoRow (Rows, &Count, LineBuf, FgColor);
  }

  /* Super Partition */
  FgColor = BGR_WHITE;
  PablUiFormatSuperInfo (LineBuf, sizeof (LineBuf), &FgColor, ForceSuperRefresh);
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, FgColor);

  /* Battery Voltage */
  FgColor = BGR_WHITE;
  PablUiFormatBatteryInfo (LineBuf, sizeof (LineBuf), &FgColor, &IsLowBatt);
  PablUiUpdateBatteryCache (&gPablUiDirtyState, LineBuf, FgColor, IsLowBatt,
                            GetTimerCountms ());
  AppendFormattedDevInfoRow (Rows, &Count, LineBuf, FgColor);

  /* Late-night tip */
  if (PablUiFormatLateNightTip (LineBuf, sizeof (LineBuf))) {
    AsciiStrCpyS (gPablUiDirtyState.LastLateNightRawMsg,
                  sizeof (gPablUiDirtyState.LastLateNightRawMsg), LineBuf);
    gPablUiDirtyState.LastLateNightShown = TRUE;
    AppendFormattedDevInfoRow (Rows, &Count, LineBuf, BGR_LIGHTBLUE);
  } else {
    gPablUiDirtyState.LastLateNightRawMsg[0] = '\0';
    gPablUiDirtyState.LastLateNightShown = FALSE;
  }

  if (OutCount != NULL) {
    *OutCount = Count;
  }
}

BOOLEAN
PablUiCheckDynamicStateDirty (
  IN OUT PABL_UI_DIRTY_STATE *State,
  IN     UINT64               NowMs,
  IN     UINT64               IntervalMs
  )
{
  UINT32          FgColor = BGR_WHITE;
  BOOLEAN         IsLowBatt = FALSE;
  CHAR8           RawMsg[MAX_MSG_SIZE] = "";
  CHAR8           LateMsg[MAX_MSG_SIZE] = "";
  BOOLEAN         ShowLateNow;
  UINT32          RtcHour = 0U;
  UINT32          RtcMin = 0U;
  PABL_THEME_MODE CurTheme;
  BOOLEAN         NeedRedraw = FALSE;

  if (State == NULL) {
    return FALSE;
  }

  if (State->BatteryRefreshInitialized &&
      (NowMs >= State->LastBatteryRefreshMs) &&
      ((NowMs - State->LastBatteryRefreshMs) < IntervalMs)) {
    return FALSE;
  }
  State->LastBatteryRefreshMs = NowMs;

  PablUiFormatBatteryInfo (RawMsg, sizeof (RawMsg), &FgColor, &IsLowBatt);
  if ((AsciiStrCmp (RawMsg, State->LastBatteryRawMsg) != 0) ||
      (FgColor != State->LastBatteryFgColor) ||
      (IsLowBatt != State->LastBatteryLowWarn)) {
    NeedRedraw = TRUE;
  }

  ShowLateNow = PablUiFormatLateNightTip (LateMsg, sizeof (LateMsg));
  if ((ShowLateNow != State->LastLateNightShown) ||
      (ShowLateNow && (AsciiStrCmp (LateMsg, State->LastLateNightRawMsg) != 0))) {
    NeedRedraw = TRUE;
  }

  {
    BOOLEAN HasRtc = PablQueryRtcLocalTime (&RtcHour, &RtcMin);
    CurTheme = PablResolveThemeMode (HasRtc, RtcHour);
  }
  if (CurTheme != State->LastRenderedThemeMode) {
    NeedRedraw = TRUE;
  }

  return NeedRedraw;
}

STATIC VOID
AddPageTile (
  IN OUT FASTBOOT_MENU_PAGE *Page,
  IN OUT UINT32             *InOutCount,
  IN     CONST CHAR8        *Title,
  IN     CONST CHAR8        *Badge,
  IN     CONST CHAR8        *Desc,
  IN     PABL_TILE_ICON      Icon,
  IN     PABL_TILE_ACCENT    Accent,
  IN     UINT32              Action,
  IN     BOOLEAN             IsStub
  )
{
  UINT32        Idx;
  PABL_UI_ITEM *Tile;
  MENU_MSG_INFO *Opt;

  if ((Page == NULL) || (InOutCount == NULL) ||
      (*InOutCount >= PABL_MAX_PAGE_TILES)) {
    return;
  }

  Idx = *InOutCount;
  Tile = &Page->Tiles[Idx];
  Opt = &Page->Options[Idx];

  ZeroMem (Tile, sizeof (*Tile));
  ZeroMem (Opt, sizeof (*Opt));

  AsciiStrnCpyS (Tile->Title, sizeof (Tile->Title),
                 (Title != NULL) ? Title : "", sizeof (Tile->Title) - 1U);
  AsciiStrnCpyS (Tile->Badge, sizeof (Tile->Badge),
                 (Badge != NULL) ? Badge : "", sizeof (Tile->Badge) - 1U);
  AsciiStrnCpyS (Tile->Desc, sizeof (Tile->Desc),
                 (Desc != NULL) ? Desc : "", sizeof (Tile->Desc) - 1U);
  Tile->Icon = Icon;
  Tile->Accent = Accent;
  Tile->Action = Action;
  Tile->IsStub = IsStub;

  AsciiStrnCpyS (Opt->Msg, sizeof (Opt->Msg),
                 Tile->Title, sizeof (Opt->Msg) - 1U);
  Opt->ScaleFactorType = BIG_FACTOR;
  Opt->FgColor = BGR_WHITE;
  Opt->BgColor = BGR_BLACK;
  Opt->Attribute = OPTION_ITEM;
  Opt->Location = 0U;
  Opt->Action = Action;

  (*InOutCount)++;
}

CONST CHAR8 *
PablUiGetBreadcrumbForPage (IN FASTBOOT_MENU_PAGE_ID PageId)
{
  switch (PageId) {
  case FASTBOOT_MENU_PAGE_REBOOT:
    return PablStr (STR_GUI_BC_REBOOT);
  case FASTBOOT_MENU_PAGE_RPMB:
    return PablStr (STR_GUI_BC_RPMB);
  case FASTBOOT_MENU_PAGE_DEVINFO:
    return PablStr (STR_GUI_BC_DEVINFO);
  case FASTBOOT_MENU_PAGE_LOGS:
    return PablStr (STR_GUI_BC_LOGS);
  case FASTBOOT_MENU_PAGE_SETTINGS:
    return PablStr (STR_GUI_BC_SETTINGS);
  case FASTBOOT_MENU_PAGE_TERMS_DECLINED:
    return PablStr (STR_GUI_BC_DECLINED);
  case FASTBOOT_MENU_PAGE_MAIN:
  default:
    return PablStr (STR_GUI_BC_MAIN);
  }
}

VOID
PablUiInitMainPage (IN OUT FASTBOOT_MENU_PAGE *Page)
{
  UINT32      Count = 0U;
  CONST CHAR8 *TargetName;
  CHAR8       DescBuf[256];

  TargetName = GetPrimaryBootTargetDisplayName (GetPrimaryBootTarget ());
  AsciiSPrint (DescBuf, sizeof (DescBuf), PablStr (STR_GUI_DESC_START_FMT),
               TargetName);
  AddPageTile (Page, &Count,
               PablStr (STR_GUI_TILE_START),
               TargetName,
               DescBuf,
               PABL_ICON_PLAY,
               PABL_ACCENT_START,
               RESTART,
               FALSE);

  AddPageTile (Page, &Count,
               PablStr (STR_GUI_TILE_REBOOT),
               PablStr (STR_GUI_BADGE_SUBMENU),
               PablStr (STR_GUI_DESC_REBOOT),
               PABL_ICON_REBOOT,
               PABL_ACCENT_INFO,
               FASTBOOT_SUBMENU_REBOOT,
               FALSE);

  if (FixedPcdGetBool (PcdPablNoAvbSupported)) {
    AddPageTile (Page, &Count,
                 PablStr (STR_GUI_TILE_RPMB),
                 PablStr (STR_GUI_BADGE_SUBMENU),
                 PablStr (STR_GUI_DESC_RPMB),
                 PABL_ICON_SHIELD,
                 PABL_ACCENT_WARN,
                 FASTBOOT_SUBMENU_RPMB,
                 FALSE);
  }

  AddPageTile (Page, &Count,
               PablStr (STR_GUI_TILE_DEVINFO),
               PablStr (STR_GUI_BADGE_VIEW),
               PablStr (STR_GUI_DESC_DEVINFO),
               PABL_ICON_INFO,
               PABL_ACCENT_INFO,
               FASTBOOT_SUBMENU_DEVINFO,
               FALSE);

  AddPageTile (Page, &Count,
               PablStr (STR_GUI_TILE_LOGS),
               PablStr (STR_GUI_BADGE_VIEW),
               PablStr (STR_GUI_DESC_LOGS),
               PABL_ICON_DOC,
               PABL_ACCENT_INFO,
               FASTBOOT_SUBMENU_LOGS,
               FALSE);

  AddPageTile (Page, &Count,
               PablStr (STR_GUI_TILE_SETTINGS),
               PablStr (STR_GUI_BADGE_SUBMENU),
               PablStr (STR_GUI_DESC_SETTINGS),
               PABL_ICON_SETTINGS,
               PABL_ACCENT_INFO,
               FASTBOOT_SUBMENU_SETTINGS,
               FALSE);

  Page->OptionCount = Count;
}

VOID
PablUiInitRebootPage (IN OUT FASTBOOT_MENU_PAGE *Page)
{
  UINT32 Count = 0U;

  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_PABL),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_PABL),
               PABL_ICON_REBOOT, PABL_ACCENT_INFO, REBOOT_POST_ABL_FASTBOOT, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_BL),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_BL),
               PABL_ICON_CHIP, PABL_ACCENT_WARN, FASTBOOT, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_REC),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_REC),
               PABL_ICON_REBOOT, PABL_ACCENT_WARN, REBOOT_RECOVERY, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_FBD),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_FBD),
               PABL_ICON_CHIP, PABL_ACCENT_WARN, REBOOT_FASTBOOTD, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_AND),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_AND),
               PABL_ICON_PLAY, PABL_ACCENT_START, REBOOT_ANDROID, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_ESP),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_ESP),
               PABL_ICON_PLAY, PABL_ACCENT_INFO, REBOOT_ESP, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_EDL),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_EDL),
               PABL_ICON_WARN, PABL_ACCENT_DANGER, REBOOT_EDL, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_REB_OFF),
               PablStr (STR_GUI_BADGE_ACTION), PablStr (STR_GUI_DESC_REB_OFF),
               PABL_ICON_POWER, PABL_ACCENT_MUTED, POWEROFF, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_GUI_TILE_BACK),
               PablStr (STR_GUI_BADGE_BACK), PablStr (STR_GUI_DESC_BACK),
               PABL_ICON_BACK, PABL_ACCENT_INFO, FASTBOOT_SUBMENU_BACK, FALSE);

  Page->OptionCount = Count;
}

VOID
PablUiInitRpmbPage (IN OUT FASTBOOT_MENU_PAGE *Page)
{
  UINT32      Count = 0U;
  UINT32      AllowUnlock = 0U;
  CHAR8       DescBuf[256];
  CONST CHAR8 *OemStateStr;

  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    AddPageTile (Page, &Count, PablStr (STR_GUI_TILE_BACK),
                 PablStr (STR_GUI_BADGE_BACK), PablStr (STR_GUI_DESC_BACK),
                 PABL_ICON_BACK, PABL_ACCENT_INFO, FASTBOOT_SUBMENU_BACK, FALSE);
    Page->OptionCount = Count;
    return;
  }

  AddPageTile (Page, &Count, PablStr (STR_GUI_RPMB_ROLLBACK),
               PablStr (STR_GUI_BADGE_CONFIRM),
               PablStr (STR_GUI_DESC_RPMB_ROLLBACK),
               PABL_ICON_SHIELD, PABL_ACCENT_DANGER,
               RPMB_RESET_ROLLBACK, FALSE);

  if (OemPlatformSupportsRpmbRegionToggle ()) {
    AddPageTile (Page, &Count, PablStr (STR_GUI_RPMB_REGION),
                 PablStr (STR_GUI_BADGE_CONFIRM),
                 PablStr (STR_GUI_DESC_RPMB_REGION),
                 PABL_ICON_SHIELD, PABL_ACCENT_DANGER,
                 RPMB_TOGGLE_REGION, FALSE);
  }

  if (EFI_ERROR (ReadAllowUnlockFlag (&AllowUnlock))) {
    AllowUnlock = 0U;
  }
  OemStateStr = (AllowUnlock != 0U) ? PablStr (STR_GUI_BADGE_ON)
                                    : PablStr (STR_GUI_BADGE_OFF);
  AsciiSPrint (DescBuf, sizeof (DescBuf), PablStr (STR_GUI_DESC_RPMB_OEM_FMT),
               OemStateStr);
  AddPageTile (Page, &Count, PablStr (STR_GUI_RPMB_OEM_SW),
               OemStateStr, DescBuf,
               PABL_ICON_SHIELD,
               (AllowUnlock != 0U) ? PABL_ACCENT_START : PABL_ACCENT_WARN,
               RPMB_TOGGLE_OEM_UNLOCK, FALSE);

  if (IsUnlocked ()) {
    AddPageTile (Page, &Count, PablStr (STR_GUI_RPMB_LOCK_BL),
                 PablStr (STR_GUI_BADGE_CONFIRM),
                 PablStr (STR_GUI_DESC_RPMB_LBL),
                 PABL_ICON_SHIELD, PABL_ACCENT_DANGER,
                 RPMB_LOCK_BOOTLOADER, FALSE);
  } else {
    AddPageTile (Page, &Count, PablStr (STR_GUI_RPMB_UNLOCK_BL),
                 PablStr (STR_GUI_BADGE_CONFIRM),
                 PablStr (STR_GUI_DESC_RPMB_UBL),
                 PABL_ICON_SHIELD, PABL_ACCENT_DANGER,
                 RPMB_UNLOCK_BOOTLOADER, FALSE);
  }

  if (IsUnlockCritical ()) {
    AddPageTile (Page, &Count, PablStr (STR_GUI_RPMB_LOCK_CRIT),
                 PablStr (STR_GUI_BADGE_CONFIRM),
                 PablStr (STR_GUI_DESC_RPMB_LCRIT),
                 PABL_ICON_SHIELD, PABL_ACCENT_DANGER,
                 RPMB_LOCK_CRITICAL, FALSE);
  } else {
    AddPageTile (Page, &Count, PablStr (STR_GUI_RPMB_UNLOCK_CRIT),
                 PablStr (STR_GUI_BADGE_CONFIRM),
                 PablStr (STR_GUI_DESC_RPMB_UCRIT),
                 PABL_ICON_SHIELD, PABL_ACCENT_DANGER,
                 RPMB_UNLOCK_CRITICAL, FALSE);
  }

  AddPageTile (Page, &Count, PablStr (STR_GUI_TILE_BACK),
               PablStr (STR_GUI_BADGE_BACK), PablStr (STR_GUI_DESC_BACK),
               PABL_ICON_BACK, PABL_ACCENT_INFO, FASTBOOT_SUBMENU_BACK, FALSE);

  Page->OptionCount = Count;
}

VOID
PablUiInitDevInfoPage (IN OUT FASTBOOT_MENU_PAGE *Page)
{
  UINT32 Count = 0U;

  AddPageTile (Page, &Count, PablStr (STR_GUI_BTN_BACK_MAIN),
               PablStr (STR_GUI_BADGE_BACK), PablStr (STR_GUI_DESC_BACK),
               PABL_ICON_BACK, PABL_ACCENT_INFO, FASTBOOT_SUBMENU_BACK, FALSE);

  Page->OptionCount = Count;
}

VOID
PablUiInitLogsPage (IN OUT FASTBOOT_MENU_PAGE *Page)
{
  UINT32 Count = 0U;

  AddPageTile (Page, &Count, PablStr (STR_GUI_BTN_BACK_MAIN),
               PablStr (STR_GUI_BADGE_BACK), PablStr (STR_GUI_DESC_BACK),
               PABL_ICON_BACK, PABL_ACCENT_INFO, FASTBOOT_SUBMENU_BACK, FALSE);

  Page->OptionCount = Count;
}

VOID
PablUiInitSettingsPage (IN OUT FASTBOOT_MENU_PAGE *Page)
{
  UINT32      Count = 0U;
  CONST CHAR8 *TargetName;
  CONST CHAR8 *ProfileName;
  CHAR8       DescBuf[256];
  UINT32      RtcHour = 0U;
  UINT32      RtcMin = 0U;
  BOOLEAN     IsLightNow = FALSE;

  /* 1. Primary Boot OS */
  TargetName = GetPrimaryBootTargetDisplayName (GetPrimaryBootTarget ());
  AsciiSPrint (DescBuf, sizeof (DescBuf),
               PablStr (STR_GUI_DESC_SET_PRIMARY_FMT), TargetName);
  AddPageTile (Page, &Count,
               PablStr (STR_GUI_SET_PRIMARY_OS),
               TargetName,
               DescBuf,
               PABL_ICON_PLAY,
               PABL_ACCENT_START,
               TOGGLE_PRIMARY_OS,
               FALSE);

  /* 2. UI Language */
  AddPageTile (Page, &Count,
               PablStr (STR_GUI_SET_LANG),
               PablStr (STR_GUI_BADGE_LANG_VAL),
               PablStr (STR_GUI_DESC_SET_LANG),
               PABL_ICON_LANG,
               PABL_ACCENT_INFO,
               TOGGLE_UI_LANGUAGE,
               FALSE);

  /* 3. UI Mode (Auto -> Minimal -> Console) */
  ProfileName = GetUiProfileDisplayName (GetUiProfileConfig ());
  AsciiSPrint (DescBuf, sizeof (DescBuf),
               PablStr (STR_GUI_DESC_SET_UI_MODE_FMT), ProfileName);
  AddPageTile (Page, &Count,
               PablStr (STR_GUI_SET_UI_MODE),
               ProfileName,
               DescBuf,
               PABL_ICON_THEME,
               PABL_ACCENT_INFO,
               TOGGLE_UI_PROFILE,
               FALSE);

  /* 4. Conditional AVB2 Passthrough or NO_AVB ORANGE */
  if (FixedPcdGetBool (PcdPablNoAvbSupported)) {
    if (IsAvb2ModeDetected ()) {
      BOOLEAN PtOn = IsAvb2PassthroughEnabled ();
      CONST CHAR8 *PtBadge = PtOn ? PablStr (STR_GUI_BADGE_ON)
                                  : PablStr (STR_GUI_BADGE_OFF);
      AsciiSPrint (DescBuf, sizeof (DescBuf),
                   PablStr (STR_GUI_DESC_SET_AVB2_FMT), PtBadge);
      AddPageTile (Page, &Count,
                   PablStr (STR_GUI_SET_AVB2_PT),
                   PtBadge,
                   DescBuf,
                   PABL_ICON_SHIELD,
                   PtOn ? PABL_ACCENT_START : PABL_ACCENT_WARN,
                   TOGGLE_AVB2_PASSTHROUGH,
                   FALSE);
    } else if (IsNoAvbRealOrangeEligible ()) {
      BOOLEAN OraOn = IsNoAvbOrangeModeEnabled ();
      CONST CHAR8 *OraBadge = OraOn ? PablStr (STR_GUI_BADGE_ON)
                                    : PablStr (STR_GUI_BADGE_OFF);
      AsciiSPrint (DescBuf, sizeof (DescBuf),
                   PablStr (STR_GUI_DESC_SET_NOAVB_ORA_FMT), OraBadge);
      AddPageTile (Page, &Count,
                   PablStr (STR_GUI_SET_NOAVB_ORA),
                   OraBadge,
                   DescBuf,
                   PABL_ICON_SHIELD,
                   OraOn ? PABL_ACCENT_START : PABL_ACCENT_WARN,
                   TOGGLE_NOAVB_ORANGE,
                   FALSE);
    }
  }

  /* 5. User Agreement */
  AddPageTile (Page, &Count,
               PablStr (STR_GUI_SET_USER_AGREEMENT),
               PablStr (STR_GUI_BADGE_VIEW),
               PablStr (STR_GUI_DESC_SET_AGREEMENT),
               PABL_ICON_DOC,
               PABL_ACCENT_INFO,
               VIEW_LICENSE_TERMS,
               FALSE);

  /* 6. Boot Prompt (NO_AVB only; hidden on AVB2 Passthrough) */
  if (IsBootSplashStateWarnSupported ()) {
    UINT8        SplashMode = GetBootSplashModeConfig ();
    CONST CHAR8 *SplashBadge = GetBootSplashModeDisplayName (SplashMode);

    AsciiSPrint (DescBuf, sizeof (DescBuf),
                 PablStr (STR_GUI_DESC_SET_BOOT_SPLASH_FMT), SplashBadge);
    AddPageTile (Page, &Count,
                 PablStr (STR_GUI_SET_BOOT_SPLASH),
                 SplashBadge,
                 DescBuf,
                 PABL_ICON_SHIELD,
                 (SplashMode == PABL_BOOT_SPLASH_STATE_WARN) ? PABL_ACCENT_WARN
                                                             : PABL_ACCENT_INFO,
                 TOGGLE_BOOT_SPLASH,
                 FALSE);
  }

  /* 7. Color Mode (Auto (RTC) -> Dark -> Light) */
  {
    UINT8        ColorMode = GetColorModeConfig ();
    CONST CHAR8 *ColorBadge;

    if (ColorMode == PABL_COLOR_MODE_DARK) {
      ColorBadge = PablStr (STR_GUI_BADGE_COLOR_DARK);
    } else if (ColorMode == PABL_COLOR_MODE_LIGHT) {
      ColorBadge = PablStr (STR_GUI_BADGE_COLOR_LIGHT);
    } else {
      if (PablQueryRtcLocalTime (&RtcHour, &RtcMin) &&
          (RtcHour >= 7U) && (RtcHour < 18U)) {
        IsLightNow = TRUE;
      }
      ColorBadge = IsLightNow ? PablStr (STR_GUI_BADGE_COLOR_AUTO_LIGHT)
                              : PablStr (STR_GUI_BADGE_COLOR_AUTO_DARK);
    }
    AsciiSPrint (DescBuf, sizeof (DescBuf),
                 PablStr (STR_GUI_DESC_SET_COLOR_FMT), ColorBadge);
    AddPageTile (Page, &Count,
                 PablStr (STR_GUI_SET_COLOR_MODE),
                 ColorBadge,
                 DescBuf,
                 PABL_ICON_THEME,
                 PABL_ACCENT_INFO,
                 TOGGLE_COLOR_MODE,
                 FALSE);
  }

  /* 7. Back */
  AddPageTile (Page, &Count,
               PablStr (STR_GUI_TILE_BACK),
               PablStr (STR_GUI_BADGE_BACK),
               PablStr (STR_GUI_DESC_BACK),
               PABL_ICON_BACK,
               PABL_ACCENT_INFO,
               FASTBOOT_SUBMENU_BACK,
               FALSE);

  Page->OptionCount = Count;
}

VOID
PablUiInitDeclinedPage (IN OUT FASTBOOT_MENU_PAGE *Page)
{
  UINT32 Count = 0U;

  AddPageTile (Page, &Count, PablStr (STR_MENU_DECLINED_REBOOT),
               "", "", PABL_ICON_REBOOT, PABL_ACCENT_INFO, REBOOT_NORMAL, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_MENU_DECLINED_REREAD),
               "", "", PABL_ICON_DOC, PABL_ACCENT_INFO, REREAD_LICENSE_TERMS, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_MENU_DECLINED_POWEROFF),
               "", "", PABL_ICON_POWER, PABL_ACCENT_MUTED, POWEROFF, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_MENU_TOGGLE_LANG),
               "", "", PABL_ICON_LANG, PABL_ACCENT_INFO, TOGGLE_UI_LANGUAGE_VOLATILE, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_MENU_REBOOT_BOOTLOADER),
               "", "", PABL_ICON_CHIP, PABL_ACCENT_WARN, FASTBOOT, FALSE);
  AddPageTile (Page, &Count, PablStr (STR_MENU_REBOOT_EDL),
               "", "", PABL_ICON_WARN, PABL_ACCENT_DANGER, REBOOT_EDL, FALSE);

  Page->OptionCount = Count;
}

VOID
PablUiInitAllPages (IN OUT FASTBOOT_MENU_PAGE Pages[FASTBOOT_MENU_PAGE_MAX])
{
  PablUiInitMainPage (&Pages[FASTBOOT_MENU_PAGE_MAIN]);
  PablUiInitRebootPage (&Pages[FASTBOOT_MENU_PAGE_REBOOT]);
  PablUiInitRpmbPage (&Pages[FASTBOOT_MENU_PAGE_RPMB]);
  PablUiInitDevInfoPage (&Pages[FASTBOOT_MENU_PAGE_DEVINFO]);
  PablUiInitLogsPage (&Pages[FASTBOOT_MENU_PAGE_LOGS]);
  PablUiInitSettingsPage (&Pages[FASTBOOT_MENU_PAGE_SETTINGS]);
  PablUiInitDeclinedPage (&Pages[FASTBOOT_MENU_PAGE_TERMS_DECLINED]);
}

BOOLEAN
PablUiIsKeypadAvailable (VOID)
{
  VOID *Proto = NULL;

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiSimpleTextInputExProtocolGuid,
                                        NULL, &Proto)) &&
      (Proto != NULL)) {
    return TRUE;
  }

  Proto = NULL;
  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiSimpleTextInProtocolGuid,
                                        NULL, &Proto)) &&
      (Proto != NULL)) {
    return TRUE;
  }

  return FALSE;
}

UINT8
PablUiResolveActiveProfile (OUT PABL_UI_FALLBACK_REASON *OutReason OPTIONAL)
{
  UINT8                    Configured = GetUiProfileConfig ();
  UINT8                    Effective = Configured;
  UINT32                   Mask = FixedPcdGet32 (PcdPablUiProfileMask);
  PABL_UI_FALLBACK_REASON  Reason = PABL_UI_FALLBACK_NONE;

  if (Configured == PABL_UI_PROFILE_AUTO) {
    Effective = FixedPcdGet8 (PcdPablDefaultUiProfile);
  }

  /* Phase 3 FANCY reservation: gracefully falls back to CONSOLE */
  if (Effective == PABL_UI_PROFILE_FANCY) {
    Effective = PABL_UI_PROFILE_CONSOLE;
    Reason = PABL_UI_FALLBACK_UNSUPPORTED;
  }

  if ((Effective != PABL_UI_PROFILE_MINIMAL) &&
      (Effective != PABL_UI_PROFILE_CONSOLE)) {
    Effective = PABL_UI_PROFILE_CONSOLE;
  }

  /* Respect compile-time profile mask (bit0=MINIMAL, bit1=CONSOLE) */
  if ((Effective == PABL_UI_PROFILE_CONSOLE) && ((Mask & 0x2U) == 0U)) {
    Effective = PABL_UI_PROFILE_MINIMAL;
    Reason = PABL_UI_FALLBACK_UNSUPPORTED;
  } else if ((Effective == PABL_UI_PROFILE_MINIMAL) && ((Mask & 0x1U) == 0U)) {
    Effective = PABL_UI_PROFILE_CONSOLE;
    Reason = PABL_UI_FALLBACK_UNSUPPORTED;
  }

  /* Auto mode falls back to Minimal when no keypad protocol is available */
  if ((Configured == PABL_UI_PROFILE_AUTO) && !PablUiIsKeypadAvailable ()) {
    Effective = PABL_UI_PROFILE_MINIMAL;
    Reason = PABL_UI_FALLBACK_NO_KEYPAD;
  }

  if (OutReason != NULL) {
    *OutReason = Reason;
  }
  return Effective;
}
