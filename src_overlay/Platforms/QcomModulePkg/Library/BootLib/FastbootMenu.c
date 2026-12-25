/* Copyright (c) 2016-2020, The Linux Foundation. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 * * Redistributions of source code must retain the above copyright
 *  notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following
 * disclaimer in the documentation and/or other materials provided
 *  with the distribution.
 *   * Neither the name of The Linux Foundation nor the names of its
 * contributors may be used to endorse or promote products derived
 * from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
 * BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
 * OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 * IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Changes from Qualcomm Innovation Center are provided under the following license:
 *
 * Copyright (c) 2022-2023 Qualcomm Innovation Center, Inc. All rights reserved.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted (subject to the limitations in the
 *  disclaimer below) provided that the following conditions are met:
 *
 *      * Redistributions of source code must retain the above copyright
 *        notice, this list of conditions and the following disclaimer.
 *
 *      * Redistributions in binary form must reproduce the above
 *        copyright notice, this list of conditions and the following
 *        disclaimer in the documentation and/or other materials provided
 *        with the distribution.
 *
 *      * Neither the name of Qualcomm Innovation Center, Inc. nor the names of its
 *        contributors may be used to endorse or promote products derived
 *        from this software without specific prior written permission.
 *
 *  NO EXPRESS OR IMPLIED LICENSES TO ANY PARTY'S PATENT RIGHTS ARE
 *  GRANTED BY THIS LICENSE. THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT
 *  HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED
 *   WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 *  MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 *  IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR
 *  ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 *  DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
 *  GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
 *  INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER
 *  IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR
 *  OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 *  IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "AutoGen.h"
#include "FastbootVersionInfo.h"
#ifndef PABL_FB_VERSION_STR
#define PABL_FB_VERSION_STR __DATE__
#endif
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/Debug.h>
#include <Library/DeviceInfo.h>
#include <Library/DrawUI.h>
#include <Library/FastbootMenu.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MenuKeysDetection.h>
#include <Library/PartitionTableUpdate.h>
#include <Library/PrintLib.h>
#include <Library/SuperPartition.h>
#include <Library/TrailingBoot.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/UpdateDeviceTree.h>
#include <Library/BootLinux.h>
#include <Library/OemPlatformLib.h>
#include <Library/PablI18n.h>
#include <Protocol/EFIChargerEx.h>
#include <Protocol/EFIPmicRtc.h>
#include <Protocol/EFIVerifiedBoot.h>
#include <Uefi.h>

#define FASTBOOT_CURRENT_SLOT_INDEX 10
#define FASTBOOT_PRIMARY_BOOT_INDEX 11
#define FASTBOOT_TRAILING_BOOT_INDEX 12
#define FASTBOOT_REGION_INFO_INDEX 13
#define FASTBOOT_SUPER_INFO_INDEX 14
#define FASTBOOT_BATTERY_INFO_INDEX 15
#define FASTBOOT_BATTERY_REFRESH_INTERVAL_MS 30000ULL

STATIC OPTION_MENU_INFO gMenuInfo;
STATIC CHAR8 mLastCurrentSlotRawMsg[MAX_MSG_SIZE];
STATIC CHAR8 mLastPrimaryBootRawMsg[MAX_MSG_SIZE];
STATIC CHAR8 mLastTrailingBootRawMsg[MAX_MSG_SIZE];
STATIC UINT32 mLastTrailingBootFgColor = BGR_WHITE;
STATIC BOOLEAN mTrailingBootRefreshInitialized;
STATIC CHAR8 mLastRegionRawMsg[MAX_MSG_SIZE];
STATIC UINT32 mLastRegionFgColor = BGR_WHITE;
STATIC BOOLEAN mRegionRefreshInitialized;
STATIC CHAR8 mLastSuperRawMsg[MAX_MSG_SIZE];
STATIC UINT32 mLastSuperFgColor = BGR_WHITE;
STATIC BOOLEAN mSuperRefreshInitialized;
STATIC CHAR8 mLastBatteryRawMsg[MAX_MSG_SIZE];
STATIC UINT32 mLastBatteryFgColor = BGR_WHITE;
STATIC UINT64 mLastBatteryRefreshMs;
STATIC BOOLEAN mBatteryRefreshInitialized;
STATIC MENU_MSG_INFO mFastbootLateNightMsgInfo = {
    {""},
    COMMON_FACTOR,
    BGR_LIGHTBLUE,
    BGR_BLACK,
    ALIGN_LEFT,
    0,
    NOACTION};
STATIC PABL_RTC_ANCHOR mRtcAnchor;
STATIC BOOLEAN mRtcAnchorLoaded;
STATIC BOOLEAN mRtcAnchorValid;
STATIC CHAR8 mLastLateNightRawMsg[MAX_MSG_SIZE];
STATIC BOOLEAN mLastLateNightShown;
STATIC BOOLEAN mLateNightRefreshInitialized;

typedef struct {
  PABL_STR_ID LabelId;
  UINT32      FgColor;
  UINT32      Action;
} FASTBOOT_MENU_ITEM_SPEC;

STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootMainSpecs[] = {
    {STR_MENU_START,             BGR_GREEN,     RESTART},
    {STR_MENU_REBOOT_SUBMENU,    BGR_CYAN,      FASTBOOT_SUBMENU_REBOOT},
    {STR_MENU_RPMB_SUBMENU,      BGR_ORANGE,    FASTBOOT_SUBMENU_RPMB},
    {STR_MENU_TOGGLE_PRIMARY_OS, BGR_YELLOW,    TOGGLE_PRIMARY_OS},
    {STR_MENU_TOGGLE_LANG,       BGR_LIGHTBLUE, TOGGLE_UI_LANGUAGE},
};

STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootMainSpecAvb2PtOff = {
    STR_MENU_AVB2_PT_OFF, BGR_ORANGE, TOGGLE_AVB2_PASSTHROUGH};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootMainSpecAvb2PtOn = {
    STR_MENU_AVB2_PT_ON, BGR_GREEN, TOGGLE_AVB2_PASSTHROUGH};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootMainSpecNoAvbOrangeOff = {
    STR_MENU_NOAVB_ORANGE_OFF, BGR_ORANGE, TOGGLE_NOAVB_ORANGE};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootMainSpecNoAvbOrangeOn = {
    STR_MENU_NOAVB_ORANGE_ON, BGR_GREEN, TOGGLE_NOAVB_ORANGE};

STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRebootSpecs[] = {
    {STR_MENU_REBOOT_PABL_FB,    BGR_CYAN,   REBOOT_POST_ABL_FASTBOOT},
    {STR_MENU_REBOOT_BOOTLOADER, BGR_RED,    FASTBOOT},
    {STR_MENU_REBOOT_RECOVERY,   BGR_RED,    REBOOT_RECOVERY},
    {STR_MENU_REBOOT_FASTBOOTD,  BGR_RED,    REBOOT_FASTBOOTD},
    {STR_MENU_REBOOT_ANDROID,    BGR_GREEN,  REBOOT_ANDROID},
    {STR_MENU_REBOOT_ESP,        BGR_CYAN,   REBOOT_ESP},
    {STR_MENU_REBOOT_EDL,        BGR_RED,    REBOOT_EDL},
    {STR_MENU_REBOOT_POWEROFF,   BGR_WHITE,  POWEROFF},
    {STR_MENU_REBOOT_BACK,       BGR_YELLOW, FASTBOOT_SUBMENU_BACK},
};

STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecResetRollback = {
    STR_MENU_RPMB_RESET_ROLLBACK, BGR_RED, RPMB_RESET_ROLLBACK};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecToggleRegion = {
    STR_MENU_RPMB_TOGGLE_REGION, BGR_RED, RPMB_TOGGLE_REGION};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecOemUnlockOff = {
    STR_MENU_RPMB_OEM_UNLOCK_OFF, BGR_YELLOW, RPMB_TOGGLE_OEM_UNLOCK};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecOemUnlockOn = {
    STR_MENU_RPMB_OEM_UNLOCK_ON, BGR_GREEN, RPMB_TOGGLE_OEM_UNLOCK};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecUnlockBl = {
    STR_MENU_RPMB_UNLOCK_BL, BGR_RED, RPMB_UNLOCK_BOOTLOADER};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecLockBl = {
    STR_MENU_RPMB_LOCK_BL, BGR_RED, RPMB_LOCK_BOOTLOADER};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecUnlockCrit = {
    STR_MENU_RPMB_UNLOCK_CRIT, BGR_RED, RPMB_UNLOCK_CRITICAL};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecLockCrit = {
    STR_MENU_RPMB_LOCK_CRIT, BGR_RED, RPMB_LOCK_CRITICAL};
STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootRpmbSpecBack = {
    STR_MENU_RPMB_BACK, BGR_YELLOW, FASTBOOT_SUBMENU_BACK};

STATIC CONST FASTBOOT_MENU_ITEM_SPEC mFastbootDeclinedSpecs[] = {
    {STR_MENU_DECLINED_REBOOT,   BGR_WHITE, REBOOT_NORMAL},
    {STR_MENU_DECLINED_REREAD,   BGR_WHITE, REREAD_LICENSE_TERMS},
    {STR_MENU_DECLINED_POWEROFF, BGR_WHITE, POWEROFF},
    {STR_MENU_TOGGLE_LANG,       BGR_WHITE, TOGGLE_UI_LANGUAGE_VOLATILE},
    {STR_MENU_REBOOT_BOOTLOADER, BGR_WHITE, FASTBOOT},
    {STR_MENU_REBOOT_EDL,        BGR_WHITE, REBOOT_EDL},
};

STATIC MENU_MSG_INFO mFastbootMainOptions[ARRAY_SIZE (mFastbootMainSpecs) + 1];
STATIC MENU_MSG_INFO mFastbootRebootOptions[ARRAY_SIZE (mFastbootRebootSpecs)];
STATIC MENU_MSG_INFO mFastbootRpmbOptions[6];
STATIC MENU_MSG_INFO mFastbootDeclinedOptions[ARRAY_SIZE (mFastbootDeclinedSpecs)];
STATIC MENU_MSG_INFO mFastbootDeclinedMsgInfo[8];

typedef struct {
  FASTBOOT_MENU_PAGE_ID PageId;
  FASTBOOT_MENU_PAGE_ID ParentPageId;
  MENU_MSG_INFO         *Options;
  UINT32                OptionCount;
  UINT32                SavedIndex;
} FASTBOOT_MENU_PAGE;

STATIC FASTBOOT_MENU_PAGE mFastbootMenuPages[FASTBOOT_MENU_PAGE_MAX] = {
    [FASTBOOT_MENU_PAGE_MAIN] = {
        FASTBOOT_MENU_PAGE_MAIN,
        FASTBOOT_MENU_PAGE_MAIN,
        mFastbootMainOptions,
        (UINT32)ARRAY_SIZE (mFastbootMainOptions),
        0U},
    [FASTBOOT_MENU_PAGE_REBOOT] = {
        FASTBOOT_MENU_PAGE_REBOOT,
        FASTBOOT_MENU_PAGE_MAIN,
        mFastbootRebootOptions,
        (UINT32)ARRAY_SIZE (mFastbootRebootOptions),
        0U},
    [FASTBOOT_MENU_PAGE_RPMB] = {
        FASTBOOT_MENU_PAGE_RPMB,
        FASTBOOT_MENU_PAGE_MAIN,
        mFastbootRpmbOptions,
        0U,
        0U},
    [FASTBOOT_MENU_PAGE_TERMS_DECLINED] = {
        FASTBOOT_MENU_PAGE_TERMS_DECLINED,
        FASTBOOT_MENU_PAGE_TERMS_DECLINED,
        mFastbootDeclinedOptions,
        (UINT32)ARRAY_SIZE (mFastbootDeclinedOptions),
        0U},
};

STATIC FASTBOOT_MENU_PAGE_ID mActiveFastbootPage = FASTBOOT_MENU_PAGE_MAIN;
STATIC BOOLEAN mFastbootMenuVisible = FALSE;
STATIC FASTBOOT_MENU_PAGE_ID mReturnFastbootPage = FASTBOOT_MENU_PAGE_MAIN;

STATIC CONST MENU_COLOR_SPAN mFastbootPromptSpans[] = {
    {"Gemini", 0x4796E3U, 0x9177C7U},
    {"DeepSeek", 0x4D6BFEU, 0x4D6BFEU},
    {"deepseek", 0x4D6BFEU, 0x4D6BFEU},
};

STATIC MENU_MSG_INFO mFastbootCommonMsgInfo[] = {
    {{""},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{"Device Info"},
     COMMON_FACTOR,
     BGR_RED,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{"Product Name - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{"Variant - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{"PABL-FB Version - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{""},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{""},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{""},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{"Secure Boot - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{"Device State - "},
     COMMON_FACTOR,
     BGR_RED,
     BGR_BLACK,
     COMMON,
     0,
     NOACTION},
    {{"Current Slot - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     ALIGN_LEFT,
     0,
     NOACTION},
    {{"Primary Boot OS - "},
     COMMON_FACTOR,
     BGR_CYAN,
     BGR_BLACK,
     ALIGN_LEFT,
     0,
     NOACTION},
    {{"Trailing Boot - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     ALIGN_LEFT,
     0,
     NOACTION},
    {{""},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     ALIGN_LEFT,
     0,
     NOACTION},
    {{"Super Partition - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     ALIGN_LEFT,
     0,
     NOACTION},
    {{"Battery Voltage - "},
     COMMON_FACTOR,
     BGR_WHITE,
     BGR_BLACK,
     ALIGN_LEFT,
     0,
     NOACTION},
};

STATIC VOID
FormatFastbootBatteryInfo (OUT CHAR8 *Msg,
                           IN UINTN MsgSize,
                           OUT UINT32 *FgColor)
{
  EFI_STATUS Status;
  EFI_CHARGER_EX_PROTOCOL *ChgDetectProtocol = NULL;
  EFI_CHARGER_EX_FLASH_INFO FlashInfo = {0};
  UINT32 BattVoltage = 0;

  AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_BATT_UNAVAIL));
  *FgColor = BGR_YELLOW;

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
      return;
    }
  }

  Status = ChgDetectProtocol->GetBatteryVoltage (&BattVoltage);
  if (!EFI_ERROR (Status)) {
    AsciiSPrint (Msg, MsgSize, PablStr (STR_BATT_MV_FMT), BattVoltage);
    *FgColor = BGR_WHITE;
  }
}

STATIC BOOLEAN
FormatFastbootLateNightTip (OUT CHAR8 *Msg, IN UINTN MsgSize)
{
  EFI_STATUS Status;
  EFI_QCOM_PMIC_RTC_PROTOCOL *PmicRtcProtocol = NULL;
  UINT32 CurRtcSec = 0U;
  UINT64 ElapsedRtcSec;
  INT64 CurLocalSec;
  UINT64 SecOfDay;
  UINT32 LocalHour;
  UINT32 LocalMin;

  if (Msg == NULL || MsgSize == 0) {
    return FALSE;
  }
  Msg[0] = '\0';

  if (!mRtcAnchorLoaded) {
    Status = ReadPostAblRtcAnchor (&mRtcAnchor);
    mRtcAnchorLoaded = TRUE;
    mRtcAnchorValid = !EFI_ERROR (Status);
  }
  if (!mRtcAnchorValid) {
    return FALSE;
  }

  Status = gBS->LocateProtocol (&gQcomPmicRtcProtocolGuid, NULL,
                                (VOID **)&PmicRtcProtocol);
  if (EFI_ERROR (Status) ||
      (PmicRtcProtocol == NULL) ||
      (PmicRtcProtocol->GetTimeValueRaw == NULL)) {
    return FALSE;
  }

  Status = PmicRtcProtocol->GetTimeValueRaw (0U, &CurRtcSec);
  if (EFI_ERROR (Status) ||
      (CurRtcSec == 0U) ||
      (CurRtcSec < mRtcAnchor.AnchorRtcRaw)) {
    return FALSE;
  }

  ElapsedRtcSec = (UINT64)(CurRtcSec - mRtcAnchor.AnchorRtcRaw);
  if (ElapsedRtcSec > (10ULL * 365ULL * 86400ULL)) {
    return FALSE;
  }

  CurLocalSec = mRtcAnchor.AnchorUtcSec +
                (INT64)ElapsedRtcSec +
                (INT64)mRtcAnchor.TzOffsetSec;
  if (CurLocalSec < 0) {
    return FALSE;
  }

  SecOfDay = ((UINT64)CurLocalSec) % 86400ULL;
  LocalHour = (UINT32)(SecOfDay / 3600ULL);
  LocalMin = (UINT32)((SecOfDay % 3600ULL) / 60ULL);
  if (LocalHour >= 6U) {
    return FALSE;
  }

  AsciiSPrint (
      Msg, MsgSize,
      PablStr (STR_LATE_NIGHT_TIP_FMT),
      LocalHour, LocalMin);
  return TRUE;
}

STATIC VOID
FormatFastbootTrailingBootInfo (OUT CHAR8 *Msg,
                                IN UINTN MsgSize,
                                OUT UINT32 *FgColor)
{
  typedef enum {
    TB_STATE_PRESENT = 0,
    TB_STATE_ABSENT,
    TB_STATE_CORRUPT,
    TB_STATE_UNAVAILABLE
  } TB_UI_STATE;

  EFI_STATUS Status;
  EFI_STATUS RotStatus;
  CHAR16 BootPartName[MAX_GPT_NAME_SIZE];
  PABL_TRAILING_BOOT_META Meta;
  NO_AVB_OEM_ROT_INFO RotInfo;
  TB_UI_STATE TbState = TB_STATE_UNAVAILABLE;
  CHAR8 SizeStr[32] = "";
  CONST CHAR8 *OemSrc = "unknown";
  BOOLEAN OemKeyOk = FALSE;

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
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_TB_ORANGE_PRESENT_FMT),
                   SizeStr);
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
        AsciiSPrint (Msg, MsgSize,
                     PablStr (STR_TB_PRESENT_ERR_FMT),
                     SizeStr);
      } else {
        AsciiSPrint (Msg, MsgSize,
                     PablStr (STR_TB_PRESENT_FALLBACK_FMT),
                     SizeStr, OemSrc);
      }
      *FgColor = BGR_RED;
    } else if (RotInfo.TrailingBootPkMatchesOem) {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_TB_PRESENT_MATCH_FMT),
                   SizeStr, OemSrc);
      *FgColor = BGR_GREEN;
    } else if (RotInfo.HasTrailingBootAvb && (RotInfo.TrailingBootPkLen > 0)) {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_TB_PRESENT_MISMATCH_FMT),
                   SizeStr, OemSrc);
      *FgColor = BGR_RED;
    } else {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_TB_PRESENT_NOAVB_FMT),
                   SizeStr, OemSrc);
      *FgColor = BGR_RED;
    }
    break;
  case TB_STATE_ABSENT:
    if (!OemKeyOk) {
      if (EFI_ERROR (RotStatus) || !RotInfo.HasPublicKey) {
        AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_ABSENT_ERR));
      } else {
        AsciiSPrint (Msg, MsgSize,
                     PablStr (STR_TB_ABSENT_FALLBACK_FMT),
                     OemSrc);
      }
      *FgColor = BGR_RED;
    } else {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_TB_ABSENT_READY_FMT),
                   OemSrc);
      *FgColor = BGR_YELLOW;
    }
    break;
  case TB_STATE_CORRUPT:
    if (!OemKeyOk) {
      if (EFI_ERROR (RotStatus) || !RotInfo.HasPublicKey) {
        AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_CORRUPT_ERR));
      } else {
        AsciiSPrint (Msg, MsgSize,
                     PablStr (STR_TB_CORRUPT_FALLBACK_FMT),
                     OemSrc);
      }
    } else {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_TB_CORRUPT_READY_FMT),
                   OemSrc);
    }
    *FgColor = BGR_RED;
    break;
  case TB_STATE_UNAVAILABLE:
  default:
    if (!OemKeyOk) {
      if (EFI_ERROR (RotStatus) || !RotInfo.HasPublicKey) {
        AsciiSPrint (Msg, MsgSize, "%a", PablStr (STR_TB_UNAVAIL_ERR));
      } else {
        AsciiSPrint (Msg, MsgSize,
                     PablStr (STR_TB_UNAVAIL_FALLBACK_FMT),
                     OemSrc);
      }
      *FgColor = BGR_RED;
    } else {
      AsciiSPrint (Msg, MsgSize,
                   PablStr (STR_TB_UNAVAIL_READY_FMT),
                   OemSrc);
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

STATIC VOID
FormatFastbootSuperInfo (OUT CHAR8 *Msg,
                         IN UINTN MsgSize,
                         OUT UINT32 *FgColor,
                         IN BOOLEAN ForceRefresh)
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

EFI_STATUS
UpdateFastbootOptionItem (UINT32 OptionItem, UINT32 *pLocation)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 Location = 0;
  UINT32 Height = 0;
  MENU_MSG_INFO *FastbootLineInfo = NULL;
  MENU_MSG_INFO *ItemCopy = NULL;
  CONST FASTBOOT_MENU_PAGE *Page = NULL;

  if (mActiveFastbootPage >= FASTBOOT_MENU_PAGE_MAX) {
    return EFI_INVALID_PARAMETER;
  }
  Page = &mFastbootMenuPages[mActiveFastbootPage];
  if ((Page->Options == NULL) || (OptionItem >= Page->OptionCount)) {
    return EFI_INVALID_PARAMETER;
  }

  FastbootLineInfo = AllocateZeroPool (sizeof (MENU_MSG_INFO));
  ItemCopy = AllocateZeroPool (sizeof (MENU_MSG_INFO));
  if ((FastbootLineInfo == NULL) || (ItemCopy == NULL)) {
    if (FastbootLineInfo != NULL) {
      FreePool (FastbootLineInfo);
    }
    if (ItemCopy != NULL) {
      FreePool (ItemCopy);
    }
    DEBUG ((EFI_D_ERROR, "Failed to allocate zero pool.\n"));
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem (ItemCopy, &Page->Options[OptionItem], sizeof (MENU_MSG_INFO));

  SetMenuMsgInfo (FastbootLineInfo, "__________", COMMON_FACTOR,
                  ItemCopy->FgColor,
                  ItemCopy->BgColor, LINEATION, Location,
                  NOACTION);
  Status = DrawMenu (FastbootLineInfo, &Height);
  if (Status != EFI_SUCCESS)
    goto Exit;
  Location += Height;

  ItemCopy->Location = Location;
  Status = DrawMenu (ItemCopy, &Height);
  if (Status != EFI_SUCCESS)
    goto Exit;
  Location += Height;

  FastbootLineInfo->Location = Location;
  Status = DrawMenu (FastbootLineInfo, &Height);
  if (Status != EFI_SUCCESS)
    goto Exit;
  Location += Height;

Exit:
  FreePool (ItemCopy);
  ItemCopy = NULL;
  FreePool (FastbootLineInfo);
  FastbootLineInfo = NULL;

  if (pLocation != NULL)
    *pLocation = Location;

  return Status;
}

STATIC VOID
PopulateMenuItemFromSpec (OUT MENU_MSG_INFO *Dst,
                          IN CONST FASTBOOT_MENU_ITEM_SPEC *Spec)
{
  if ((Dst == NULL) || (Spec == NULL)) {
    return;
  }
  ZeroMem (Dst, sizeof (MENU_MSG_INFO));
  AsciiStrnCpyS (Dst->Msg, sizeof (Dst->Msg),
                 PablStr (Spec->LabelId), sizeof (Dst->Msg) - 1U);
  Dst->ScaleFactorType = BIG_FACTOR;
  Dst->FgColor = Spec->FgColor;
  Dst->BgColor = BGR_BLACK;
  Dst->Attribute = OPTION_ITEM;
  Dst->Location = 0U;
  Dst->Action = Spec->Action;
}

STATIC VOID
InitFastbootMainPage (VOID)
{
  UINT32 Count = 0U;
  UINT32 i;

  ZeroMem (mFastbootMainOptions, sizeof (mFastbootMainOptions));
  for (i = 0U; i < ARRAY_SIZE (mFastbootMainSpecs); i++) {
    if ((mFastbootMainSpecs[i].Action == FASTBOOT_SUBMENU_RPMB) &&
        !FixedPcdGetBool (PcdPablNoAvbSupported)) {
      continue;
    }
    PopulateMenuItemFromSpec (&mFastbootMainOptions[Count], &mFastbootMainSpecs[i]);
    Count++;
  }

  if (FixedPcdGetBool (PcdPablNoAvbSupported)) {
    if (IsAvb2ModeDetected ()) {
      PopulateMenuItemFromSpec (
          &mFastbootMainOptions[Count],
          IsAvb2PassthroughEnabled () ? &mFastbootMainSpecAvb2PtOn
                                     : &mFastbootMainSpecAvb2PtOff);
      Count++;
    } else if (IsNoAvbRealOrangeEligible ()) {
      PopulateMenuItemFromSpec (
          &mFastbootMainOptions[Count],
          IsNoAvbOrangeModeEnabled () ? &mFastbootMainSpecNoAvbOrangeOn
                                      : &mFastbootMainSpecNoAvbOrangeOff);
      Count++;
    }
  }

  mFastbootMenuPages[FASTBOOT_MENU_PAGE_MAIN].OptionCount = Count;
}

STATIC VOID
InitFastbootStaticPages (VOID)
{
  UINT32 i;

  InitFastbootMainPage ();
  for (i = 0U; i < ARRAY_SIZE (mFastbootRebootSpecs); i++) {
    PopulateMenuItemFromSpec (&mFastbootRebootOptions[i], &mFastbootRebootSpecs[i]);
  }
  for (i = 0U; i < ARRAY_SIZE (mFastbootDeclinedSpecs); i++) {
    PopulateMenuItemFromSpec (&mFastbootDeclinedOptions[i], &mFastbootDeclinedSpecs[i]);
  }
}

STATIC VOID
AppendFastbootRpmbOption (IN OUT UINT32 *Count,
                          IN CONST FASTBOOT_MENU_ITEM_SPEC *Spec)
{
  if ((*Count < ARRAY_SIZE (mFastbootRpmbOptions)) && (Spec != NULL)) {
    PopulateMenuItemFromSpec (&mFastbootRpmbOptions[*Count], Spec);
    (*Count)++;
  }
}

STATIC VOID
InitFastbootRpmbPage (VOID)
{
  UINT32 Count = 0U;
  UINT32 AllowUnlock = 0U;

  ZeroMem (mFastbootRpmbOptions, sizeof (mFastbootRpmbOptions));

  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    AppendFastbootRpmbOption (&Count, &mFastbootRpmbSpecBack);
    mFastbootMenuPages[FASTBOOT_MENU_PAGE_RPMB].OptionCount = Count;
    return;
  }

  AppendFastbootRpmbOption (&Count, &mFastbootRpmbSpecResetRollback);
  if (OemPlatformSupportsRpmbRegionToggle ()) {
    AppendFastbootRpmbOption (&Count, &mFastbootRpmbSpecToggleRegion);
  }

  if (EFI_ERROR (ReadAllowUnlockFlag (&AllowUnlock))) {
    AllowUnlock = 0U;
  }
  AppendFastbootRpmbOption (
      &Count,
      (AllowUnlock != 0U) ? &mFastbootRpmbSpecOemUnlockOn
                          : &mFastbootRpmbSpecOemUnlockOff);

  AppendFastbootRpmbOption (
      &Count,
      IsUnlocked () ? &mFastbootRpmbSpecLockBl
                    : &mFastbootRpmbSpecUnlockBl);
  AppendFastbootRpmbOption (
      &Count,
      IsUnlockCritical () ? &mFastbootRpmbSpecLockCrit
                          : &mFastbootRpmbSpecUnlockCrit);
  AppendFastbootRpmbOption (&Count, &mFastbootRpmbSpecBack);

  mFastbootMenuPages[FASTBOOT_MENU_PAGE_RPMB].OptionCount = Count;
}

STATIC EFI_STATUS
ApplyFastbootMenuPage (IN OPTION_MENU_INFO *OptionMenuInfo,
                       IN FASTBOOT_MENU_PAGE_ID PageId,
                       IN UINT32 InitialIndex,
                       OUT UINT32 *pLocation OPTIONAL)
{
  FASTBOOT_MENU_PAGE *Page = NULL;
  UINT32 i;
  UINT32 SelectedIndex;
  UINT32 OptionItem;

  if ((OptionMenuInfo == NULL) || (PageId >= FASTBOOT_MENU_PAGE_MAX)) {
    return EFI_INVALID_PARAMETER;
  }

  Page = &mFastbootMenuPages[PageId];
  if ((Page->Options == NULL) || (Page->OptionCount == 0U) ||
      (Page->OptionCount > OPTION_ACTION_MAX)) {
    return EFI_INVALID_PARAMETER;
  }

  mActiveFastbootPage = PageId;
  SelectedIndex = (InitialIndex < Page->OptionCount) ? InitialIndex : 0U;

  OptionMenuInfo->Info.MsgInfo = Page->Options;
  OptionMenuInfo->Info.OptionNum = Page->OptionCount;
  OptionMenuInfo->Info.OptionIndex = SelectedIndex;
  OptionMenuInfo->Info.MenuType = DISPLAY_MENU_FASTBOOT;
  for (i = 0; i < Page->OptionCount; i++) {
    OptionMenuInfo->Info.OptionItems[i] = i;
  }

  OptionItem = OptionMenuInfo->Info.OptionItems[SelectedIndex];
  return UpdateFastbootOptionItem (OptionItem, pLocation);
}

EFI_STATUS
EnterFastbootSubmenu (IN OPTION_MENU_INFO *OptionMenuInfo,
                      IN FASTBOOT_MENU_PAGE_ID PageId)
{
  if ((OptionMenuInfo == NULL) || (PageId >= FASTBOOT_MENU_PAGE_MAX) ||
      (mActiveFastbootPage >= FASTBOOT_MENU_PAGE_MAX)) {
    return EFI_INVALID_PARAMETER;
  }

  if ((PageId == FASTBOOT_MENU_PAGE_RPMB) &&
      !FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return EFI_UNSUPPORTED;
  }

  mFastbootMenuPages[mActiveFastbootPage].SavedIndex =
      OptionMenuInfo->Info.OptionIndex;
  if (PageId == FASTBOOT_MENU_PAGE_RPMB) {
    InitFastbootRpmbPage ();
  }
  return ApplyFastbootMenuPage (OptionMenuInfo, PageId, 0U, NULL);
}

EFI_STATUS
RefreshFastbootRpmbSubmenu (IN OPTION_MENU_INFO *OptionMenuInfo)
{
  InitFastbootRpmbPage ();
  if ((OptionMenuInfo != NULL) &&
      (mActiveFastbootPage == FASTBOOT_MENU_PAGE_RPMB)) {
    return ApplyFastbootMenuPage (OptionMenuInfo,
                                  FASTBOOT_MENU_PAGE_RPMB,
                                  OptionMenuInfo->Info.OptionIndex,
                                  NULL);
  }
  return EFI_SUCCESS;
}

EFI_STATUS
ExitFastbootSubmenu (IN OPTION_MENU_INFO *OptionMenuInfo)
{
  FASTBOOT_MENU_PAGE_ID ParentId;
  UINT32 SavedIndex;

  if ((OptionMenuInfo == NULL) ||
      (mActiveFastbootPage >= FASTBOOT_MENU_PAGE_MAX)) {
    return EFI_INVALID_PARAMETER;
  }

  ParentId = mFastbootMenuPages[mActiveFastbootPage].ParentPageId;
  if (ParentId >= FASTBOOT_MENU_PAGE_MAX) {
    ParentId = FASTBOOT_MENU_PAGE_MAIN;
  }
  SavedIndex = mFastbootMenuPages[ParentId].SavedIndex;
  return ApplyFastbootMenuPage (OptionMenuInfo, ParentId, SavedIndex, NULL);
}

STATIC EFI_STATUS
FastbootMenuShowScreen (OPTION_MENU_INFO *OptionMenuInfo,
                        FASTBOOT_MENU_PAGE_ID InitialPage,
                        UINT32 InitialIndex,
                        BOOLEAN ResetSavedIndices)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 Location = 0;
  UINT32 Height = 0;
  UINT32 i = 0;
  CHAR8 StrTemp[MAX_RSP_SIZE] = "";
  CHAR8 StrTemp1[MAX_RSP_SIZE] = "";
  CHAR8 LineBuf[MAX_MSG_SIZE] = "";
  CHAR8 SlotSuffix[MAX_GPT_NAME_SIZE] = "";

  ZeroMem (&OptionMenuInfo->Info, sizeof (MENU_OPTION_ITEM_INFO));
  mRtcAnchorLoaded = FALSE;
  mRtcAnchorValid = FALSE;
  mLastLateNightRawMsg[0] = '\0';
  mLastLateNightShown = FALSE;
  mLateNightRefreshInitialized = FALSE;

  InitFastbootStaticPages ();
  InitFastbootRpmbPage ();
  if (IsLicenseTermsDeclined ()) {
    InitialPage = FASTBOOT_MENU_PAGE_TERMS_DECLINED;
  } else if ((InitialPage >= FASTBOOT_MENU_PAGE_MAX) ||
             (InitialPage == FASTBOOT_MENU_PAGE_TERMS_DECLINED)) {
    InitialPage = FASTBOOT_MENU_PAGE_MAIN;
  }

  if (ResetSavedIndices) {
    for (i = 0; i < FASTBOOT_MENU_PAGE_MAX; i++) {
      mFastbootMenuPages[i].SavedIndex = 0U;
    }
  }

  Status = ApplyFastbootMenuPage (OptionMenuInfo, InitialPage, InitialIndex,
                                  &Location);
  if (Status != EFI_SUCCESS)
    return Status;

  if (IsLicenseTermsDeclined ()) {
    CONST CHAR8 *TargetsCsv = (CONST CHAR8 *)FixedPcdGetPtr (PcdPablDeclinedRestoreTargets);

    if ((TargetsCsv == NULL) || (TargetsCsv[0] == '\0')) {
      TargetsCsv = "raw_boot,abl,xbl,partition:4";
    }

    mTrailingBootRefreshInitialized = FALSE;
    mRegionRefreshInitialized = FALSE;
    mSuperRefreshInitialized = FALSE;
    mLateNightRefreshInitialized = FALSE;
    for (i = 0; i < ARRAY_SIZE (mFastbootCommonMsgInfo); i++) {
      mFastbootCommonMsgInfo[i].Location = 0;
    }

    ZeroMem (mFastbootDeclinedMsgInfo, sizeof (mFastbootDeclinedMsgInfo));
    for (i = 0; i < ARRAY_SIZE (mFastbootDeclinedMsgInfo); i++) {
      mFastbootDeclinedMsgInfo[i].ScaleFactorType = COMMON_FACTOR;
      mFastbootDeclinedMsgInfo[i].FgColor = BGR_WHITE;
      mFastbootDeclinedMsgInfo[i].BgColor = BGR_BLACK;
      mFastbootDeclinedMsgInfo[i].Attribute = COMMON;
      mFastbootDeclinedMsgInfo[i].Location = 0;
      mFastbootDeclinedMsgInfo[i].Action = NOACTION;
    }

    AsciiStrnCpyS (mFastbootDeclinedMsgInfo[0].Msg,
                   sizeof (mFastbootDeclinedMsgInfo[0].Msg),
                   PablStr (STR_DECLINED_TITLE),
                   sizeof (mFastbootDeclinedMsgInfo[0].Msg) - 1U);
    mFastbootDeclinedMsgInfo[0].FgColor = BGR_WHITE;

    AsciiStrnCpyS (mFastbootDeclinedMsgInfo[1].Msg,
                   sizeof (mFastbootDeclinedMsgInfo[1].Msg),
                   PablStr (STR_FB_KEY_HINT),
                   sizeof (mFastbootDeclinedMsgInfo[1].Msg) - 1U);
    mFastbootDeclinedMsgInfo[1].FgColor = BGR_WHITE;

    AsciiSPrint (mFastbootDeclinedMsgInfo[2].Msg,
                 sizeof (mFastbootDeclinedMsgInfo[2].Msg),
                 PablStr (STR_DECLINED_TARGETS_FMT),
                 TargetsCsv);
    mFastbootDeclinedMsgInfo[2].FgColor = BGR_WHITE;

    AsciiStrnCpyS (mFastbootDeclinedMsgInfo[3].Msg,
                   sizeof (mFastbootDeclinedMsgInfo[3].Msg),
                   PablStr (STR_DECLINED_ORDER_WARN),
                   sizeof (mFastbootDeclinedMsgInfo[3].Msg) - 1U);
    mFastbootDeclinedMsgInfo[3].FgColor = BGR_WHITE;

    AsciiStrnCpyS (mFastbootDeclinedMsgInfo[4].Msg,
                   sizeof (mFastbootDeclinedMsgInfo[4].Msg),
                   PablStr (STR_DECLINED_VOLATILE_NOTE),
                   sizeof (mFastbootDeclinedMsgInfo[4].Msg) - 1U);
    mFastbootDeclinedMsgInfo[4].FgColor = BGR_WHITE;

    AsciiSPrint (mFastbootDeclinedMsgInfo[5].Msg,
                 sizeof (mFastbootDeclinedMsgInfo[5].Msg),
                 PablStr (STR_INFO_PRODUCT_FMT),
                 (CONST CHAR8 *)FixedPcdGetPtr (PcdABLProduct));

    UnicodeStrToAsciiStrS (GetCurrentSlotSuffix ().Suffix,
                           SlotSuffix, sizeof (SlotSuffix));
    AsciiSPrint (mFastbootDeclinedMsgInfo[6].Msg,
                 sizeof (mFastbootDeclinedMsgInfo[6].Msg),
                 PablStr (STR_INFO_CURRENT_SLOT_FMT),
                 SlotSuffix[0] != '\0' ? SlotSuffix : PablStr (STR_INFO_NON_AB));

    AsciiSPrint (mFastbootDeclinedMsgInfo[7].Msg,
                 sizeof (mFastbootDeclinedMsgInfo[7].Msg),
                 PablStr (STR_INFO_DEVICE_STATE_FMT),
                 IsUnlocked () ? PablStr (STR_INFO_UNLOCKED) : PablStr (STR_INFO_LOCKED));
    mFastbootDeclinedMsgInfo[7].FgColor = BGR_WHITE;

    for (i = 0; i < ARRAY_SIZE (mFastbootDeclinedMsgInfo); i++) {
      mFastbootDeclinedMsgInfo[i].Location = Location;
      Status = DrawMenu (&mFastbootDeclinedMsgInfo[i], &Height);
      if (Status != EFI_SUCCESS) {
        return Status;
      }
      Location += Height;
    }

    FormatFastbootBatteryInfo (LineBuf, sizeof (LineBuf),
                               &mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].FgColor);
    AsciiStrCpyS (mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].Msg,
                  sizeof (mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].Msg),
                  LineBuf);
    mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].Location = Location;
    Status = DrawMenu (&mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX], &Height);
    if (Status != EFI_SUCCESS) {
      return Status;
    }
    AsciiStrCpyS (mLastBatteryRawMsg, sizeof (mLastBatteryRawMsg), LineBuf);
    mLastBatteryFgColor = mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].FgColor;
    mLastBatteryRefreshMs = GetTimerCountms ();
    mBatteryRefreshInitialized = TRUE;

    OptionMenuInfo->Info.MenuType = DISPLAY_MENU_FASTBOOT;
    OptionMenuInfo->Info.OptionNum =
        mFastbootMenuPages[InitialPage].OptionCount;
    mFastbootMenuVisible = TRUE;
    return Status;
  }

  for (i = 0; i < ARRAY_SIZE (mFastbootCommonMsgInfo); i++) {
    switch (i) {
    case 0:
      {
        CONST CHAR8 *BannerModel = (CONST CHAR8 *)FixedPcdGetPtr (PcdSmbiosSystemModel);
        if ((BannerModel == NULL) || (BannerModel[0] == '\0')) {
          BannerModel = (CONST CHAR8 *)FixedPcdGetPtr (PcdABLProduct);
        }
        AsciiSPrint (LineBuf,
                     sizeof (LineBuf),
                     PablStr (STR_FB_BANNER_FMT),
                     BannerModel);
        AsciiStrCpyS (mFastbootCommonMsgInfo[i].Msg,
                      sizeof (mFastbootCommonMsgInfo[i].Msg),
                      "\n");
        AsciiStrCatS (mFastbootCommonMsgInfo[i].Msg,
                      sizeof (mFastbootCommonMsgInfo[i].Msg),
                      LineBuf);
        AsciiStrCatS (mFastbootCommonMsgInfo[i].Msg,
                      sizeof (mFastbootCommonMsgInfo[i].Msg),
                      PablStr (STR_FB_KEY_HINT));
      }
      break;
    case 1:
      AsciiStrnCpyS (mFastbootCommonMsgInfo[i].Msg,
                     sizeof (mFastbootCommonMsgInfo[i].Msg),
                     PablStr (STR_INFO_TITLE),
                     sizeof (mFastbootCommonMsgInfo[i].Msg) - 1U);
      break;
    case 2:
      AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                   sizeof (mFastbootCommonMsgInfo[i].Msg),
                   PablStr (STR_INFO_PRODUCT_FMT),
                   (CONST CHAR8 *)FixedPcdGetPtr (PcdABLProduct));
      break;
    case 3:
      ZeroMem (StrTemp, sizeof (StrTemp));
      ZeroMem (StrTemp1, sizeof (StrTemp1));
      BoardHwPlatformName (StrTemp, sizeof (StrTemp));
      GetRootDeviceType (StrTemp1, sizeof (StrTemp1));
      AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                   sizeof (mFastbootCommonMsgInfo[i].Msg),
                   PablStr (STR_INFO_VARIANT_FMT), StrTemp, StrTemp1);
      break;
    case 4:
      {
        CHAR8  UpdVerName[32] = "";
        UINT32 UpdVerCode = 0U;
        if (IsPostAblUpdateAvailable (UpdVerName, sizeof (UpdVerName), &UpdVerCode)) {
          AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                       sizeof (mFastbootCommonMsgInfo[i].Msg),
                       PablStr (STR_INFO_VERSION_UPD_FMT),
                       PABL_FB_VERSION_STR, UpdVerName, UpdVerCode);
          mFastbootCommonMsgInfo[i].FgColor = BGR_YELLOW;
        } else {
          AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                       sizeof (mFastbootCommonMsgInfo[i].Msg),
                       PablStr (STR_INFO_VERSION_FMT), PABL_FB_VERSION_STR);
          mFastbootCommonMsgInfo[i].FgColor = BGR_WHITE;
        }
      }
      break;
    case 5:
      if (!OemPlatformFormatBuildDisplayIdLine (GetOemBootOps (),
                                                mFastbootCommonMsgInfo[i].Msg,
                                                sizeof (mFastbootCommonMsgInfo[i].Msg))) {
        mFastbootCommonMsgInfo[i].Location = 0;
        continue;
      }
      break;
    case 6:
      ZeroMem (StrTemp, sizeof (StrTemp));
      BoardSerialNum (StrTemp, MAX_RSP_SIZE);
      OemPlatformFormatSerialLine (StrTemp,
                                   mFastbootCommonMsgInfo[i].Msg,
                                   sizeof (mFastbootCommonMsgInfo[i].Msg));
      break;
    case 7:
      if (!OemPlatformFormatSecondarySerialLine (GetOemBootOps (),
                                                 mFastbootCommonMsgInfo[i].Msg,
                                                 sizeof (mFastbootCommonMsgInfo[i].Msg))) {
        mFastbootCommonMsgInfo[i].Location = 0;
        continue;
      }
      break;
    case 8:
      if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
        mFastbootCommonMsgInfo[i].Location = 0;
        continue;
      }
      AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                   sizeof (mFastbootCommonMsgInfo[i].Msg),
                   PablStr (STR_INFO_SECURE_BOOT_FMT),
                   IsSecureBootEnabled () ? PablStr (STR_INFO_YES) : PablStr (STR_INFO_NO));
      break;
    case 9:
      if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
        mFastbootCommonMsgInfo[i].Location = 0;
        continue;
      }
      AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                   sizeof (mFastbootCommonMsgInfo[i].Msg),
                   PablStr (STR_INFO_DEVICE_STATE_FMT),
                   IsUnlocked () ? PablStr (STR_INFO_UNLOCKED) : PablStr (STR_INFO_LOCKED));
      break;
    case FASTBOOT_CURRENT_SLOT_INDEX:
      UnicodeStrToAsciiStrS (GetCurrentSlotSuffix ().Suffix,
                             SlotSuffix, sizeof (SlotSuffix));
      AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                   sizeof (mFastbootCommonMsgInfo[i].Msg),
                   PablStr (STR_INFO_CURRENT_SLOT_FMT),
                   SlotSuffix[0] != '\0' ? SlotSuffix : PablStr (STR_INFO_NON_AB));
      AsciiStrCpyS (mLastCurrentSlotRawMsg, sizeof (mLastCurrentSlotRawMsg),
                    mFastbootCommonMsgInfo[i].Msg);
      break;
    case FASTBOOT_PRIMARY_BOOT_INDEX:
      AsciiSPrint (mFastbootCommonMsgInfo[i].Msg,
                   sizeof (mFastbootCommonMsgInfo[i].Msg),
                   PablStr (STR_INFO_PRIMARY_OS_FMT),
                   GetPrimaryBootTargetDisplayName (GetPrimaryBootTarget ()));
      AsciiStrCpyS (mLastPrimaryBootRawMsg, sizeof (mLastPrimaryBootRawMsg),
                    mFastbootCommonMsgInfo[i].Msg);
      break;
    case FASTBOOT_TRAILING_BOOT_INDEX:
      FormatFastbootTrailingBootInfo (LineBuf, sizeof (LineBuf),
                                      &mFastbootCommonMsgInfo[i].FgColor);
      AsciiStrCpyS (mFastbootCommonMsgInfo[i].Msg,
                    sizeof (mFastbootCommonMsgInfo[i].Msg), LineBuf);
      AsciiStrCpyS (mLastTrailingBootRawMsg, sizeof (mLastTrailingBootRawMsg),
                    LineBuf);
      mLastTrailingBootFgColor = mFastbootCommonMsgInfo[i].FgColor;
      mTrailingBootRefreshInitialized = TRUE;
      break;
    case FASTBOOT_REGION_INFO_INDEX:
      {
        OEM_UI_COLOR OemColor = OEM_UI_COLOR_WHITE;
        if (!OemPlatformFormatRegionLine (GetOemBootOps (),
                                          LineBuf,
                                          sizeof (LineBuf),
                                          &OemColor)) {
          mFastbootCommonMsgInfo[i].Location = 0;
          mRegionRefreshInitialized = FALSE;
          continue;
        }
        mFastbootCommonMsgInfo[i].FgColor = MapOemUiColor (OemColor);
        AsciiStrCpyS (mFastbootCommonMsgInfo[i].Msg,
                      sizeof (mFastbootCommonMsgInfo[i].Msg), LineBuf);
        AsciiStrCpyS (mLastRegionRawMsg, sizeof (mLastRegionRawMsg), LineBuf);
        mLastRegionFgColor = mFastbootCommonMsgInfo[i].FgColor;
        mRegionRefreshInitialized = TRUE;
      }
      break;
    case FASTBOOT_SUPER_INFO_INDEX:
      FormatFastbootSuperInfo (LineBuf, sizeof (LineBuf),
                               &mFastbootCommonMsgInfo[i].FgColor, FALSE);
      AsciiStrCpyS (mFastbootCommonMsgInfo[i].Msg,
                    sizeof (mFastbootCommonMsgInfo[i].Msg), LineBuf);
      AsciiStrCpyS (mLastSuperRawMsg, sizeof (mLastSuperRawMsg), LineBuf);
      mLastSuperFgColor = mFastbootCommonMsgInfo[i].FgColor;
      mSuperRefreshInitialized = TRUE;
      break;
    case FASTBOOT_BATTERY_INFO_INDEX:
      FormatFastbootBatteryInfo (LineBuf, sizeof (LineBuf),
                                 &mFastbootCommonMsgInfo[i].FgColor);
      AsciiStrCpyS (mFastbootCommonMsgInfo[i].Msg,
                    sizeof (mFastbootCommonMsgInfo[i].Msg), LineBuf);
      AsciiStrCpyS (mLastBatteryRawMsg, sizeof (mLastBatteryRawMsg), LineBuf);
      mLastBatteryFgColor = mFastbootCommonMsgInfo[i].FgColor;
      mLastBatteryRefreshMs = GetTimerCountms ();
      mBatteryRefreshInitialized = TRUE;
      break;
    }

    mFastbootCommonMsgInfo[i].Location = Location;
    if (i == 0) {
      Status = DrawMenuWithColorSpans (&mFastbootCommonMsgInfo[i],
                                       mFastbootPromptSpans,
                                       ARRAY_SIZE (mFastbootPromptSpans),
                                       &Height);
    } else {
      Status = DrawMenu (&mFastbootCommonMsgInfo[i], &Height);
    }
    if (Status != EFI_SUCCESS)
      return Status;
    Location += Height;
  }

  mFastbootLateNightMsgInfo.Location = Location;
  mFastbootLateNightMsgInfo.FgColor = BGR_LIGHTBLUE;
  mFastbootLateNightMsgInfo.BgColor = BGR_BLACK;
  mLateNightRefreshInitialized = TRUE;
  if (FormatFastbootLateNightTip (LineBuf, sizeof (LineBuf))) {
    AsciiStrCpyS (mFastbootLateNightMsgInfo.Msg,
                  sizeof (mFastbootLateNightMsgInfo.Msg), LineBuf);
    AsciiStrCpyS (mLastLateNightRawMsg, sizeof (mLastLateNightRawMsg),
                  LineBuf);
    mLastLateNightShown = TRUE;
    Status = DrawMenu (&mFastbootLateNightMsgInfo, &Height);
    if (Status != EFI_SUCCESS)
      return Status;
    Location += Height;
  }

  OptionMenuInfo->Info.MenuType = DISPLAY_MENU_FASTBOOT;
  OptionMenuInfo->Info.OptionNum =
      mFastbootMenuPages[InitialPage].OptionCount;
  mFastbootMenuVisible = TRUE;

  return Status;
}

VOID RefreshFastbootDeviceInfo (VOID)
{
  EFI_STATUS Status;
  UINT64 NowMs;
  UINT32 Height = 0;
  UINT32 FgColor = BGR_WHITE;
  CHAR8 RawMsg[MAX_MSG_SIZE] = "";
  CHAR8 LateNightRawMsg[MAX_MSG_SIZE] = "";
  BOOLEAN ShowLateNightNow = FALSE;

  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      !mBatteryRefreshInitialized ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT) ||
      (mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].Location == 0)) {
    return;
  }

  NowMs = GetTimerCountms ();
  if ((NowMs >= mLastBatteryRefreshMs) &&
      ((NowMs - mLastBatteryRefreshMs) < FASTBOOT_BATTERY_REFRESH_INTERVAL_MS)) {
    return;
  }
  mLastBatteryRefreshMs = NowMs;

  FormatFastbootBatteryInfo (RawMsg, sizeof (RawMsg), &FgColor);
  if ((AsciiStrCmp (RawMsg, mLastBatteryRawMsg) != 0) ||
      (FgColor != mLastBatteryFgColor)) {
    AsciiStrCpyS (mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].Msg,
                  sizeof (mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].Msg),
                  RawMsg);
    mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX].FgColor = FgColor;
    Status = DrawMenu (&mFastbootCommonMsgInfo[FASTBOOT_BATTERY_INFO_INDEX], &Height);
    if (!EFI_ERROR (Status)) {
      AsciiStrCpyS (mLastBatteryRawMsg, sizeof (mLastBatteryRawMsg), RawMsg);
      mLastBatteryFgColor = FgColor;
    }
  }

  if (mLateNightRefreshInitialized && (mFastbootLateNightMsgInfo.Location != 0)) {
    ShowLateNightNow = FormatFastbootLateNightTip (LateNightRawMsg,
                                                   sizeof (LateNightRawMsg));
    if ((ShowLateNightNow != mLastLateNightShown) ||
        (ShowLateNightNow &&
         (AsciiStrCmp (LateNightRawMsg, mLastLateNightRawMsg) != 0))) {
      AsciiStrCpyS (mFastbootLateNightMsgInfo.Msg,
                    sizeof (mFastbootLateNightMsgInfo.Msg), LateNightRawMsg);
      Status = DrawMenu (&mFastbootLateNightMsgInfo, &Height);
      if (!EFI_ERROR (Status)) {
        mLastLateNightShown = ShowLateNightNow;
        AsciiStrCpyS (mLastLateNightRawMsg, sizeof (mLastLateNightRawMsg),
                      LateNightRawMsg);
      }
    }
  }
}

VOID RefreshFastbootTrailingBootInfo (VOID)
{
  EFI_STATUS Status;
  UINT32 Height = 0;
  UINT32 FgColor = BGR_WHITE;
  CHAR8 RawMsg[MAX_MSG_SIZE] = "";
  CHAR8 SlotSuffix[MAX_GPT_NAME_SIZE] = "";

  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      !mTrailingBootRefreshInitialized ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  if (mFastbootCommonMsgInfo[FASTBOOT_CURRENT_SLOT_INDEX].Location != 0) {
    UnicodeStrToAsciiStrS (GetCurrentSlotSuffix ().Suffix,
                           SlotSuffix, sizeof (SlotSuffix));
    AsciiSPrint (RawMsg, sizeof (RawMsg), PablStr (STR_INFO_CURRENT_SLOT_FMT),
                 SlotSuffix[0] != '\0' ? SlotSuffix : PablStr (STR_INFO_NON_AB));
    if (AsciiStrCmp (RawMsg, mLastCurrentSlotRawMsg) != 0) {
      AsciiStrCpyS (mFastbootCommonMsgInfo[FASTBOOT_CURRENT_SLOT_INDEX].Msg,
                    sizeof (mFastbootCommonMsgInfo[FASTBOOT_CURRENT_SLOT_INDEX].Msg),
                    RawMsg);
      Status = DrawMenu (&mFastbootCommonMsgInfo[FASTBOOT_CURRENT_SLOT_INDEX],
                         &Height);
      if (!EFI_ERROR (Status)) {
        AsciiStrCpyS (mLastCurrentSlotRawMsg, sizeof (mLastCurrentSlotRawMsg),
                      RawMsg);
      }
    }
  }

  if (mFastbootCommonMsgInfo[FASTBOOT_PRIMARY_BOOT_INDEX].Location != 0) {
    AsciiSPrint (RawMsg, sizeof (RawMsg), PablStr (STR_INFO_PRIMARY_OS_FMT),
                 GetPrimaryBootTargetDisplayName (GetPrimaryBootTarget ()));
    if (AsciiStrCmp (RawMsg, mLastPrimaryBootRawMsg) != 0) {
      AsciiStrCpyS (mFastbootCommonMsgInfo[FASTBOOT_PRIMARY_BOOT_INDEX].Msg,
                    sizeof (mFastbootCommonMsgInfo[FASTBOOT_PRIMARY_BOOT_INDEX].Msg),
                    RawMsg);
      Status = DrawMenu (&mFastbootCommonMsgInfo[FASTBOOT_PRIMARY_BOOT_INDEX],
                         &Height);
      if (!EFI_ERROR (Status)) {
        AsciiStrCpyS (mLastPrimaryBootRawMsg, sizeof (mLastPrimaryBootRawMsg),
                      RawMsg);
      }
    }
  }

  if (mFastbootCommonMsgInfo[FASTBOOT_TRAILING_BOOT_INDEX].Location != 0) {
    FormatFastbootTrailingBootInfo (RawMsg, sizeof (RawMsg), &FgColor);
    if ((AsciiStrCmp (RawMsg, mLastTrailingBootRawMsg) != 0) ||
        (FgColor != mLastTrailingBootFgColor)) {
      AsciiStrCpyS (mFastbootCommonMsgInfo[FASTBOOT_TRAILING_BOOT_INDEX].Msg,
                    sizeof (mFastbootCommonMsgInfo[FASTBOOT_TRAILING_BOOT_INDEX].Msg),
                    RawMsg);
      mFastbootCommonMsgInfo[FASTBOOT_TRAILING_BOOT_INDEX].FgColor = FgColor;
      Status = DrawMenu (&mFastbootCommonMsgInfo[FASTBOOT_TRAILING_BOOT_INDEX],
                         &Height);
      if (!EFI_ERROR (Status)) {
        AsciiStrCpyS (mLastTrailingBootRawMsg, sizeof (mLastTrailingBootRawMsg),
                      RawMsg);
        mLastTrailingBootFgColor = FgColor;
      }
    }
  }
}

VOID RefreshFastbootRegionInfo (VOID)
{
  EFI_STATUS Status;
  UINT32 Height = 0;
  UINT32 FgColor = BGR_WHITE;
  OEM_UI_COLOR OemColor = OEM_UI_COLOR_WHITE;
  CHAR8 RawMsg[MAX_MSG_SIZE] = "";

  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      !mRegionRefreshInitialized ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT) ||
      (mFastbootCommonMsgInfo[FASTBOOT_REGION_INFO_INDEX].Location == 0)) {
    return;
  }

  if (!OemPlatformFormatRegionLine (GetOemBootOps (),
                                    RawMsg,
                                    sizeof (RawMsg),
                                    &OemColor)) {
    return;
  }
  FgColor = MapOemUiColor (OemColor);
  if ((AsciiStrCmp (RawMsg, mLastRegionRawMsg) != 0) ||
      (FgColor != mLastRegionFgColor)) {
    AsciiStrCpyS (mFastbootCommonMsgInfo[FASTBOOT_REGION_INFO_INDEX].Msg,
                  sizeof (mFastbootCommonMsgInfo[FASTBOOT_REGION_INFO_INDEX].Msg),
                  RawMsg);
    mFastbootCommonMsgInfo[FASTBOOT_REGION_INFO_INDEX].FgColor = FgColor;
    Status = DrawMenu (&mFastbootCommonMsgInfo[FASTBOOT_REGION_INFO_INDEX],
                       &Height);
    if (!EFI_ERROR (Status)) {
      AsciiStrCpyS (mLastRegionRawMsg, sizeof (mLastRegionRawMsg), RawMsg);
      mLastRegionFgColor = FgColor;
    }
  }
}

VOID RefreshFastbootSuperInfo (VOID)
{
  EFI_STATUS Status;
  UINT32 Height = 0;
  UINT32 FgColor = BGR_WHITE;
  CHAR8 RawMsg[MAX_MSG_SIZE] = "";

  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      !mSuperRefreshInitialized ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT) ||
      (mFastbootCommonMsgInfo[FASTBOOT_SUPER_INFO_INDEX].Location == 0)) {
    return;
  }

  FormatFastbootSuperInfo (RawMsg, sizeof (RawMsg), &FgColor, TRUE);
  if ((AsciiStrCmp (RawMsg, mLastSuperRawMsg) != 0) ||
      (FgColor != mLastSuperFgColor)) {
    AsciiStrCpyS (mFastbootCommonMsgInfo[FASTBOOT_SUPER_INFO_INDEX].Msg,
                  sizeof (mFastbootCommonMsgInfo[FASTBOOT_SUPER_INFO_INDEX].Msg),
                  RawMsg);
    mFastbootCommonMsgInfo[FASTBOOT_SUPER_INFO_INDEX].FgColor = FgColor;
    Status = DrawMenu (&mFastbootCommonMsgInfo[FASTBOOT_SUPER_INFO_INDEX],
                       &Height);
    if (!EFI_ERROR (Status)) {
      AsciiStrCpyS (mLastSuperRawMsg, sizeof (mLastSuperRawMsg), RawMsg);
      mLastSuperFgColor = FgColor;
    }
  }
}

VOID SuspendFastbootMenuDisplay (VOID)
{
  mFastbootMenuVisible = FALSE;
  if (mActiveFastbootPage < FASTBOOT_MENU_PAGE_MAX) {
    mReturnFastbootPage = mActiveFastbootPage;
    mFastbootMenuPages[mActiveFastbootPage].SavedIndex =
        gMenuInfo.Info.OptionIndex;
  }
}

STATIC VOID
DisplayFastbootMenuInternal (IN FASTBOOT_MENU_PAGE_ID InitialPage,
                             IN UINT32 InitialIndex,
                             IN BOOLEAN ResetSavedIndices)
{
  EFI_STATUS Status;
  OPTION_MENU_INFO *OptionMenuInfo;

  if (IsEnableDisplayMenuFlagSupported ()) {
    OptionMenuInfo = &gMenuInfo;
    DrawMenuInit ();
    DEBUG ((EFI_D_WARN, "\v[Fastboot] Log output confined to bottom 1/3\n"));
    OptionMenuInfo->LastMenuType = OptionMenuInfo->Info.MenuType;

    Status = FastbootMenuShowScreen (OptionMenuInfo,
                                     InitialPage,
                                     InitialIndex,
                                     ResetSavedIndices);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR, "Unable to show fastboot menu on screen: %r\n",
              Status));
      return;
    }

    MenuKeysDetectionInit (OptionMenuInfo);
    DEBUG ((EFI_D_VERBOSE, "Creating fastboot menu keys detect event\n"));
  }
}

VOID DisplayFastbootMenu (VOID)
{
  FASTBOOT_MENU_PAGE_ID Page = IsLicenseTermsDeclined ()
                                   ? FASTBOOT_MENU_PAGE_TERMS_DECLINED
                                   : FASTBOOT_MENU_PAGE_MAIN;
  mReturnFastbootPage = Page;
  DisplayFastbootMenuInternal (Page, 0U, TRUE);
}

VOID ResumeFastbootMenu (VOID)
{
  FASTBOOT_MENU_PAGE_ID Page = FASTBOOT_MENU_PAGE_MAIN;
  UINT32                Idx = 0U;

  if (IsLicenseTermsDeclined ()) {
    Page = FASTBOOT_MENU_PAGE_TERMS_DECLINED;
    Idx = mFastbootMenuPages[Page].SavedIndex;
  } else if ((mReturnFastbootPage < FASTBOOT_MENU_PAGE_MAX) &&
             (mReturnFastbootPage != FASTBOOT_MENU_PAGE_TERMS_DECLINED)) {
    Page = mReturnFastbootPage;
    Idx = mFastbootMenuPages[Page].SavedIndex;
  }
  DisplayFastbootMenuInternal (Page, Idx, FALSE);
}

VOID RefreshFastbootMenuLanguage (VOID)
{
  FASTBOOT_MENU_PAGE_ID Page = FASTBOOT_MENU_PAGE_MAIN;
  UINT32                Idx = 0U;

  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  if (IsLicenseTermsDeclined ()) {
    Page = FASTBOOT_MENU_PAGE_TERMS_DECLINED;
  } else if ((mActiveFastbootPage < FASTBOOT_MENU_PAGE_MAX) &&
             (mActiveFastbootPage != FASTBOOT_MENU_PAGE_TERMS_DECLINED)) {
    Page = mActiveFastbootPage;
  }
  Idx = gMenuInfo.Info.OptionIndex;
  DisplayFastbootMenuInternal (Page, Idx, FALSE);
}
