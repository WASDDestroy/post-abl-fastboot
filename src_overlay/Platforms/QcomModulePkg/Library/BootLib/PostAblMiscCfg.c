/*
 * Copyright (c) 2026 PABL-FB Contributors. All rights reserved.
 * SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
 *
 * Persistent misc partition configuration (PABL/PABU/PABR/PABV),
 * one-shot boot actions, and reboot helpers extracted from MenuKeysDetection.c.
 */

#include "AutoGen.h"
#include "FastbootVersionInfo.h"
#ifndef PABL_FB_VERSION_CODE
#define PABL_FB_VERSION_CODE 0U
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
#include <Library/KeyPad.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/OemPlatformLib.h>
#include <Library/PablCanvas.h>
#include <Library/PablHwWdog.h>
#include <Library/PablI18n.h>
#include <Library/PartitionTableUpdate.h>
#include <Library/PrintLib.h>
#include <Library/Recovery.h>
#include <Library/ShutdownServices.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Resources/Edk2Ascii8x19.h>
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
#include <Library/FrameBufferSerialPortLib.h>
#endif
#include <Uefi.h>

STATIC BOOLEAN mBootToEspRequested = FALSE;
STATIC BOOLEAN mBootToAndroidRequested = FALSE;
STATIC BOOLEAN mBootToRecoveryRequested = FALSE;
STATIC BOOLEAN mPostAblCfgLoaded = FALSE;
STATIC UINT8   mPrimaryBootTargetCached = POST_ABL_PRIMARY_BOOT_FASTBOOT;
STATIC BOOLEAN mScreenLogDisplayCached = TRUE;
STATIC BOOLEAN mRecordEarlyKlogCached = FALSE;
STATIC UINT8   mUiLanguageCached = PABL_UI_LANG_EN;
STATIC UINT8   mBootWdogModeCached = POST_ABL_BOOT_WDOG_DEFAULT;
STATIC BOOLEAN mAvb2PassthroughCached = FALSE;
STATIC BOOLEAN mNoAvbOrangeModeCached = FALSE;
STATIC BOOLEAN mLicenseTermsAcceptedCached = FALSE;
STATIC UINT8   mUiProfileCached = PABL_UI_PROFILE_AUTO;
STATIC UINT8   mColorModeCached = PABL_COLOR_MODE_AUTO;
STATIC UINT8   mBootSplashModeCached = PABL_BOOT_SPLASH_EXECUTING;
STATIC BOOLEAN mLicenseTermsDeclined = FALSE;
STATIC BOOLEAN mScreenLogTempSuppressed = FALSE;

#define POST_ABL_MISC_OFFSET         0x1000U
#define POST_ABL_MISC_MAGIC          0x4C424150U /* 'PABL' */
#define POST_ABL_MISC_VERSION        1U
#define POST_ABL_MISC_WRITE_ATTEMPTS 3U

#pragma pack(1)
typedef struct {
  UINT32 Magic;
  UINT16 Version;
  UINT8  PrimaryBootEsp;
  UINT8  OneShotAction;
  UINT8  DisableScreenLog;
  UINT8  RecordEarlyKlog;
  UINT8  UiLanguage;
  UINT8  BootWdogMode;
  UINT8  Avb2Passthrough;
  UINT8  NoAvbOrangeMode;
  UINT8  LicenseTermsAccepted;
  UINT8  UiProfile;
  UINT8  ColorMode;
  UINT8  BootSplashMode;
  UINT8  Reserved[10];
  UINT32 Crc32;
} POST_ABL_MISC_CFG;
#pragma pack()

STATIC_ASSERT (sizeof (POST_ABL_MISC_CFG) == 32, "POST_ABL_MISC_CFG size mismatch");
STATIC_ASSERT (OFFSET_OF (POST_ABL_MISC_CFG, UiProfile) == 15, "POST_ABL_MISC_CFG UiProfile offset mismatch");
STATIC_ASSERT (OFFSET_OF (POST_ABL_MISC_CFG, ColorMode) == 16, "POST_ABL_MISC_CFG ColorMode offset mismatch");
STATIC_ASSERT (OFFSET_OF (POST_ABL_MISC_CFG, BootSplashMode) == 17, "POST_ABL_MISC_CFG BootSplashMode offset mismatch");
STATIC_ASSERT (OFFSET_OF (POST_ABL_MISC_CFG, Crc32) == 28, "POST_ABL_MISC_CFG Crc32 offset mismatch");
STATIC_ASSERT (sizeof (PABL_UPDATE_HINT) == 128, "PABL_UPDATE_HINT size mismatch");
STATIC_ASSERT (OFFSET_OF (PABL_UPDATE_HINT, Crc32) == 124, "PABL_UPDATE_HINT Crc32 offset mismatch");
STATIC_ASSERT (sizeof (PABL_BOOT_VER_STAMP) == 64, "PABL_BOOT_VER_STAMP size mismatch");
STATIC_ASSERT (OFFSET_OF (PABL_BOOT_VER_STAMP, Crc32) == 60, "PABL_BOOT_VER_STAMP Crc32 offset mismatch");

STATIC EFI_STATUS
WritePostAblMiscCfg (
  IN UINT8   PrimaryBootTarget,
  IN UINT8   OneShotAction,
  IN BOOLEAN ScreenLogDisplay,
  IN BOOLEAN RecordEarlyKlog,
  IN UINT8   UiLanguage,
  IN UINT8   BootWdogMode,
  IN BOOLEAN Avb2Passthrough,
  IN BOOLEAN NoAvbOrangeMode,
  IN BOOLEAN LicenseTermsAccepted,
  IN UINT8   UiProfile,
  IN UINT8   ColorMode,
  IN UINT8   BootSplashMode
  );

STATIC VOID
ApplyScreenLogDisplaySetting (
  IN BOOLEAN Enabled
  )
{
  BOOLEAN Effective = Enabled && !mScreenLogTempSuppressed;
  if (Effective) {
    BackUpBootLogoBltBuffer ();
  }
#if defined(USE_SCREEN_FOR_SERIAL_OUTPUT) && (USE_SCREEN_FOR_SERIAL_OUTPUT == 1)
  FbConSetScreenLogEnabled (Effective);
#else
  (VOID)Effective;
#endif
}

VOID
SetScreenLogTemporarySuppress (
  IN BOOLEAN Suppress
  )
{
  mScreenLogTempSuppressed = Suppress;
  ApplyScreenLogDisplaySetting (mScreenLogDisplayCached);
}

BOOLEAN
IsScreenLogTemporarilySuppressed (
  VOID
  )
{
  return mScreenLogTempSuppressed;
}

STATIC EFI_STATUS
LocateMiscPartitionBlkIo (
  OUT EFI_BLOCK_IO_PROTOCOL **OutBlkIo
  )
{
  EFI_STATUS        Status;
  PartiSelectFilter HandleFilter;
  HandleInfo        HandleInfoList[2];
  UINT32            MaxHandles;
  UINT32            BlkIOAttrib;
  CHAR16            MiscLabel[] = L"misc";
  EFI_GUID          MiscGuid = gEfiMiscPartitionGuid;

  if (OutBlkIo == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *OutBlkIo = NULL;

  BlkIOAttrib = BLK_IO_SEL_MEDIA_TYPE_NON_REMOVABLE |
                BLK_IO_SEL_PARTITIONED_GPT |
                BLK_IO_SEL_MATCH_PARTITION_LABEL;
  ZeroMem (&HandleFilter, sizeof (HandleFilter));
  HandleFilter.PartitionLabel = MiscLabel;
  MaxHandles = ARRAY_SIZE (HandleInfoList);

  Status = GetBlkIOHandles (BlkIOAttrib, &HandleFilter, HandleInfoList, &MaxHandles);
  if (Status == EFI_NOT_FOUND || (!EFI_ERROR (Status) && MaxHandles == 0)) {
    BlkIOAttrib = BLK_IO_SEL_MEDIA_TYPE_NON_REMOVABLE |
                  BLK_IO_SEL_PARTITIONED_GPT |
                  BLK_IO_SEL_MATCH_PARTITION_TYPE_GUID;
    ZeroMem (&HandleFilter, sizeof (HandleFilter));
    HandleFilter.PartitionType = &MiscGuid;
    MaxHandles = ARRAY_SIZE (HandleInfoList);
    Status = GetBlkIOHandles (BlkIOAttrib, &HandleFilter, HandleInfoList, &MaxHandles);
  }

  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (MaxHandles > 1) {
    return EFI_COMPROMISED_DATA;
  }
  if (MaxHandles == 0 || HandleInfoList[0].BlkIo == NULL ||
      HandleInfoList[0].BlkIo->Media == NULL ||
      HandleInfoList[0].BlkIo->Media->BlockSize == 0) {
    return EFI_NOT_FOUND;
  }

  *OutBlkIo = HandleInfoList[0].BlkIo;
  return EFI_SUCCESS;
}

STATIC VOID
LogPostAblMiscBcb (
  IN EFI_BLOCK_IO_PROTOCOL *BlkIo
  )
{
  UINT32 BlockSize;
  UINT8  *Buf;
  CHAR8  Cmd[33];
  UINTN  i;

  BlockSize = BlkIo->Media->BlockSize;
  if (BlockSize == 0) {
    return;
  }
  Buf = AllocateZeroPool (BlockSize);
  if (Buf == NULL) {
    return;
  }
  if (!EFI_ERROR (BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, 0, BlockSize, Buf))) {
    for (i = 0; i < 32; i++) {
      Cmd[i] = (Buf[i] >= 0x20 && Buf[i] < 0x7F) ? (CHAR8)Buf[i] : '.';
    }
    Cmd[32] = '\0';
    DEBUG ((EFI_D_WARN, "Post-ABL misc BCB[0..31]='%a'\n", Cmd));
  }
  FreePool (Buf);
}

STATIC EFI_STATUS
ReadMiscCfgAtOffset (
  IN  EFI_BLOCK_IO_PROTOCOL *BlkIo,
  IN  UINTN                 Offset,
  OUT POST_ABL_MISC_CFG     *OutCfg
  )
{
  EFI_STATUS Status;
  UINT32     BlockSize;
  EFI_LBA    Lba;
  UINTN      OffsetInBlock;
  UINT8      *Buf;
  UINT32     CalcCrc = 0;

  BlockSize = BlkIo->Media->BlockSize;
  if (BlockSize == 0) {
    return EFI_BAD_BUFFER_SIZE;
  }
  Lba = (EFI_LBA)(Offset / BlockSize);
  OffsetInBlock = Offset % BlockSize;
  if (OffsetInBlock + sizeof (*OutCfg) > BlockSize ||
      Lba > BlkIo->Media->LastBlock) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Buf = AllocateZeroPool (BlockSize);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }
  Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, Buf);
  if (!EFI_ERROR (Status)) {
    CopyMem (OutCfg, Buf + OffsetInBlock, sizeof (*OutCfg));
  }
  FreePool (Buf);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "ReadMiscCfgAtOffset: ReadBlocks at 0x%x failed: %r\n", Offset, Status));
    return Status;
  }

  if (OutCfg->Magic != POST_ABL_MISC_MAGIC ||
      OutCfg->Version != POST_ABL_MISC_VERSION) {
    return EFI_NOT_FOUND;
  }

  Status = gBS->CalculateCrc32 (OutCfg, OFFSET_OF (POST_ABL_MISC_CFG, Crc32), &CalcCrc);
  if (EFI_ERROR (Status) || CalcCrc != OutCfg->Crc32) {
    DEBUG ((EFI_D_ERROR,
            "Post-ABL misc cfg CRC mismatch at 0x%x (got 0x%08x, expected 0x%08x)\n",
            Offset,
            CalcCrc,
            OutCfg->Crc32));
    return EFI_CRC_ERROR;
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
WriteMiscCfgAtOffset (
  IN EFI_BLOCK_IO_PROTOCOL *BlkIo,
  IN UINTN                 Offset,
  IN POST_ABL_MISC_CFG     *Cfg
  )
{
  EFI_STATUS Status;
  UINT32     BlockSize;
  EFI_LBA    Lba;
  UINTN      OffsetInBlock;
  UINT8      *Buf;
  UINT8      *VerifyBuf;
  UINT32     Attempt;

  BlockSize = BlkIo->Media->BlockSize;
  if (BlockSize == 0) {
    return EFI_BAD_BUFFER_SIZE;
  }
  Lba = (EFI_LBA)(Offset / BlockSize);
  OffsetInBlock = Offset % BlockSize;
  if (OffsetInBlock + sizeof (*Cfg) > BlockSize ||
      Lba > BlkIo->Media->LastBlock) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Buf = AllocateZeroPool (BlockSize);
  VerifyBuf = AllocateZeroPool (BlockSize);
  if (Buf == NULL || VerifyBuf == NULL) {
    if (Buf != NULL) {
      FreePool (Buf);
    }
    if (VerifyBuf != NULL) {
      FreePool (VerifyBuf);
    }
    return EFI_OUT_OF_RESOURCES;
  }

  Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, Buf);
  if (EFI_ERROR (Status)) {
    // Never replace unrelated bytes in this sector after a failed read.
    FreePool (VerifyBuf);
    FreePool (Buf);
    return Status;
  }
  CopyMem (Buf + OffsetInBlock, Cfg, sizeof (*Cfg));

  /* Write, flush and read back; UFS can swallow a write that is not
   * committed, so verify the exact struct byte-for-byte and retry. */
  for (Attempt = 0U; Attempt < POST_ABL_MISC_WRITE_ATTEMPTS; Attempt++) {
    Status = BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, Buf);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR,
              "WriteMiscCfgAtOffset: WriteBlocks at 0x%x failed (attempt %u): %r\n",
              Offset, Attempt + 1U, Status));
      continue;
    }

    if (BlkIo->FlushBlocks != NULL) {
      Status = BlkIo->FlushBlocks (BlkIo);
      if (EFI_ERROR (Status)) {
        DEBUG ((EFI_D_ERROR,
                "WriteMiscCfgAtOffset: FlushBlocks at 0x%x failed (attempt %u): %r\n",
                Offset, Attempt + 1U, Status));
        continue;
      }
    }

    Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, VerifyBuf);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR,
              "WriteMiscCfgAtOffset: verify ReadBlocks at 0x%x failed (attempt %u): %r\n",
              Offset, Attempt + 1U, Status));
      continue;
    }

    if (CompareMem (VerifyBuf + OffsetInBlock, Cfg, sizeof (*Cfg)) == 0) {
      DEBUG ((EFI_D_WARN,
              "WriteMiscCfgAtOffset: stored cfg at misc+0x%x (terms=%u oneshot=%u uiprofile=%u color=%u splash=%u crc=0x%08x attempt=%u)\n",
              Offset,
              Cfg->LicenseTermsAccepted ? 1U : 0U,
              Cfg->OneShotAction,
              Cfg->UiProfile,
              Cfg->ColorMode,
              Cfg->BootSplashMode,
              Cfg->Crc32,
              Attempt + 1U));
      FreePool (VerifyBuf);
      FreePool (Buf);
      return EFI_SUCCESS;
    }

    DEBUG ((EFI_D_ERROR,
            "WriteMiscCfgAtOffset: read-back mismatch at 0x%x (attempt %u)\n",
            Offset, Attempt + 1U));
  }

  FreePool (VerifyBuf);
  FreePool (Buf);
  return EFI_DEVICE_ERROR;
}

STATIC EFI_STATUS
ReadPostAblMiscCfg (
  OUT UINT8   *OutPrimaryBootTarget,
  OUT UINT8   *OutOneShotAction,
  OUT BOOLEAN *OutScreenLogDisplay,
  OUT BOOLEAN *OutRecordEarlyKlog,
  OUT UINT8   *OutUiLanguage,
  OUT UINT8   *OutBootWdogMode,
  OUT BOOLEAN *OutAvb2Passthrough,
  OUT BOOLEAN *OutNoAvbOrangeMode,
  OUT BOOLEAN *OutLicenseTermsAccepted,
  OUT UINT8   *OutUiProfile,
  OUT UINT8   *OutColorMode,
  OUT UINT8   *OutBootSplashMode
  )
{
  EFI_STATUS            Status;
  EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
  POST_ABL_MISC_CFG     Cfg;

  if (OutPrimaryBootTarget != NULL) {
    *OutPrimaryBootTarget = POST_ABL_PRIMARY_BOOT_FASTBOOT;
  }
  if (OutOneShotAction != NULL) {
    *OutOneShotAction = POST_ABL_ONESHOT_NONE;
  }
  if (OutScreenLogDisplay != NULL) {
    *OutScreenLogDisplay = TRUE;
  }
  if (OutRecordEarlyKlog != NULL) {
    *OutRecordEarlyKlog = FALSE;
  }
  if (OutUiLanguage != NULL) {
    *OutUiLanguage = PABL_UI_LANG_EN;
  }
  if (OutBootWdogMode != NULL) {
    *OutBootWdogMode = POST_ABL_BOOT_WDOG_DEFAULT;
  }
  if (OutAvb2Passthrough != NULL) {
    *OutAvb2Passthrough = !FixedPcdGetBool (PcdPablNoAvbSupported);
  }
  if (OutNoAvbOrangeMode != NULL) {
    *OutNoAvbOrangeMode = FALSE;
  }
  if (OutLicenseTermsAccepted != NULL) {
    *OutLicenseTermsAccepted = FALSE;
  }
  if (OutUiProfile != NULL) {
    *OutUiProfile = PABL_UI_PROFILE_AUTO;
  }
  if (OutColorMode != NULL) {
    *OutColorMode = PABL_COLOR_MODE_AUTO;
  }
  if (OutBootSplashMode != NULL) {
    *OutBootSplashMode = PABL_BOOT_SPLASH_EXECUTING;
  }

  Status = LocateMiscPartitionBlkIo (&BlkIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  LogPostAblMiscBcb (BlkIo);

  Status = ReadMiscCfgAtOffset (BlkIo, POST_ABL_MISC_OFFSET, &Cfg);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "Post-ABL misc cfg at 0x%x unavailable (%r)\n",
            POST_ABL_MISC_OFFSET,
            Status));
    return Status;
  }

  if (OutPrimaryBootTarget != NULL) {
    *OutPrimaryBootTarget = (Cfg.PrimaryBootEsp <= POST_ABL_PRIMARY_BOOT_ANDROID)
                                ? Cfg.PrimaryBootEsp
                                : POST_ABL_PRIMARY_BOOT_FASTBOOT;
  }
  if (OutOneShotAction != NULL) {
    *OutOneShotAction = Cfg.OneShotAction;
  }
  if (OutScreenLogDisplay != NULL) {
    *OutScreenLogDisplay = (Cfg.DisableScreenLog == 0U);
  }
  if (OutRecordEarlyKlog != NULL) {
    *OutRecordEarlyKlog = (Cfg.RecordEarlyKlog != 0U);
  }
  if (OutUiLanguage != NULL) {
    *OutUiLanguage = (Cfg.UiLanguage < PABL_UI_LANG_MAX)
                         ? Cfg.UiLanguage
                         : PABL_UI_LANG_EN;
  }
  if (OutBootWdogMode != NULL) {
    *OutBootWdogMode = (Cfg.BootWdogMode <= POST_ABL_BOOT_WDOG_ON)
                           ? Cfg.BootWdogMode
                           : POST_ABL_BOOT_WDOG_DEFAULT;
  }
  if (OutAvb2Passthrough != NULL) {
    *OutAvb2Passthrough = !FixedPcdGetBool (PcdPablNoAvbSupported)
                              ? TRUE
                              : (Cfg.Avb2Passthrough != 0U);
  }
  if (OutNoAvbOrangeMode != NULL) {
    *OutNoAvbOrangeMode = !FixedPcdGetBool (PcdPablNoAvbSupported)
                              ? FALSE
                              : (Cfg.NoAvbOrangeMode != 0U);
  }
  if (OutLicenseTermsAccepted != NULL) {
    *OutLicenseTermsAccepted = (Cfg.LicenseTermsAccepted != 0U);
  }
  if (OutUiProfile != NULL) {
    *OutUiProfile = (Cfg.UiProfile < PABL_UI_PROFILE_MAX)
                        ? Cfg.UiProfile
                        : PABL_UI_PROFILE_AUTO;
  }
  if (OutColorMode != NULL) {
    *OutColorMode = (Cfg.ColorMode < PABL_COLOR_MODE_MAX)
                        ? Cfg.ColorMode
                        : PABL_COLOR_MODE_AUTO;
  }
  if (OutBootSplashMode != NULL) {
    *OutBootSplashMode = !FixedPcdGetBool (PcdPablNoAvbSupported)
                             ? PABL_BOOT_SPLASH_EXECUTING
                             : ((Cfg.BootSplashMode < PABL_BOOT_SPLASH_MAX)
                                    ? Cfg.BootSplashMode
                                    : PABL_BOOT_SPLASH_EXECUTING);
  }
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
WritePostAblMiscCfg (
  IN UINT8   PrimaryBootTarget,
  IN UINT8   OneShotAction,
  IN BOOLEAN ScreenLogDisplay,
  IN BOOLEAN RecordEarlyKlog,
  IN UINT8   UiLanguage,
  IN UINT8   BootWdogMode,
  IN BOOLEAN Avb2Passthrough,
  IN BOOLEAN NoAvbOrangeMode,
  IN BOOLEAN LicenseTermsAccepted,
  IN UINT8   UiProfile,
  IN UINT8   ColorMode,
  IN UINT8   BootSplashMode
  )
{
  EFI_STATUS            Status;
  EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
  POST_ABL_MISC_CFG     Cfg;
  UINT8                 ClampedTarget;
  UINT8                 ClampedLang;
  UINT8                 ClampedWdogMode;
  UINT8                 ClampedProfile;
  UINT8                 ClampedColorMode;
  UINT8                 ClampedBootSplash;

  ClampedTarget = (PrimaryBootTarget <= POST_ABL_PRIMARY_BOOT_ANDROID)
                      ? PrimaryBootTarget
                      : POST_ABL_PRIMARY_BOOT_FASTBOOT;
  ClampedLang = (UiLanguage < PABL_UI_LANG_MAX)
                    ? UiLanguage
                    : PABL_UI_LANG_EN;
  ClampedWdogMode = (BootWdogMode <= POST_ABL_BOOT_WDOG_ON)
                        ? BootWdogMode
                        : POST_ABL_BOOT_WDOG_DEFAULT;
  ClampedProfile = (UiProfile < PABL_UI_PROFILE_MAX)
                       ? UiProfile
                       : PABL_UI_PROFILE_AUTO;
  ClampedColorMode = (ColorMode < PABL_COLOR_MODE_MAX)
                         ? ColorMode
                         : PABL_COLOR_MODE_AUTO;
  ClampedBootSplash = (BootSplashMode < PABL_BOOT_SPLASH_MAX)
                          ? BootSplashMode
                          : PABL_BOOT_SPLASH_EXECUTING;

  Status = LocateMiscPartitionBlkIo (&BlkIo);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR, "WritePostAblMiscCfg: locate misc failed: %r\n", Status));
    return Status;
  }

  ZeroMem (&Cfg, sizeof (Cfg));
  Cfg.Magic = POST_ABL_MISC_MAGIC;
  Cfg.Version = POST_ABL_MISC_VERSION;
  Cfg.PrimaryBootEsp = ClampedTarget;
  Cfg.OneShotAction = OneShotAction;
  Cfg.DisableScreenLog = ScreenLogDisplay ? 0U : 1U;
  Cfg.RecordEarlyKlog = RecordEarlyKlog ? 1U : 0U;
  Cfg.UiLanguage = ClampedLang;
  Cfg.BootWdogMode = ClampedWdogMode;
  Cfg.Avb2Passthrough = Avb2Passthrough ? 1U : 0U;
  Cfg.NoAvbOrangeMode = NoAvbOrangeMode ? 1U : 0U;
  Cfg.LicenseTermsAccepted = LicenseTermsAccepted ? 1U : 0U;
  Cfg.UiProfile = ClampedProfile;
  Cfg.ColorMode = ClampedColorMode;
  Cfg.BootSplashMode = ClampedBootSplash;
  Status = gBS->CalculateCrc32 (&Cfg, OFFSET_OF (POST_ABL_MISC_CFG, Crc32), &Cfg.Crc32);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = WriteMiscCfgAtOffset (BlkIo, POST_ABL_MISC_OFFSET, &Cfg);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "WritePostAblMiscCfg: write misc+0x%x failed: %r\n",
            POST_ABL_MISC_OFFSET,
            Status));
    return Status;
  }

  mPrimaryBootTargetCached = ClampedTarget;
  mScreenLogDisplayCached = ScreenLogDisplay;
  mRecordEarlyKlogCached = RecordEarlyKlog;
  mUiLanguageCached = ClampedLang;
  mBootWdogModeCached = ClampedWdogMode;
  mAvb2PassthroughCached = Avb2Passthrough;
  mNoAvbOrangeModeCached = NoAvbOrangeMode;
  mLicenseTermsAcceptedCached = LicenseTermsAccepted;
  mUiProfileCached = ClampedProfile;
  mColorModeCached = ClampedColorMode;
  mBootSplashModeCached = ClampedBootSplash;
  PablI18nSetLanguage (ClampedLang);
  mPostAblCfgLoaded = TRUE;
  return EFI_SUCCESS;
}

BOOLEAN IsBootToEspRequested (VOID)
{
  return mBootToEspRequested;
}

VOID RequestBootToEsp (VOID)
{
  mBootToEspRequested = TRUE;
}

VOID ClearBootToEspRequest (VOID)
{
  mBootToEspRequested = FALSE;
}

BOOLEAN IsBootToAndroidRequested (VOID)
{
  return mBootToAndroidRequested;
}

VOID RequestBootToAndroid (VOID)
{
  mBootToAndroidRequested = TRUE;
}

VOID ClearBootToAndroidRequest (VOID)
{
  mBootToAndroidRequested = FALSE;
}

BOOLEAN IsBootToRecoveryRequested (VOID)
{
  return mBootToRecoveryRequested;
}

VOID RequestBootToRecovery (VOID)
{
  mBootToRecoveryRequested = TRUE;
}

VOID ClearBootToRecoveryRequest (VOID)
{
  mBootToRecoveryRequested = FALSE;
}

VOID
ConsumePostAblOneShotAndInitCfg (
  OUT UINT8 *OutOneShotAction
  )
{
  EFI_STATUS Status;
  UINT8      PrimaryBootTarget = POST_ABL_PRIMARY_BOOT_FASTBOOT;
  UINT8      OneShotAction = POST_ABL_ONESHOT_NONE;
  BOOLEAN    ScreenLogDisplay = TRUE;
  BOOLEAN    RecordEarlyKlog = FALSE;
  UINT8      UiLanguage = PABL_UI_LANG_EN;
  UINT8      BootWdogMode = POST_ABL_BOOT_WDOG_DEFAULT;
  BOOLEAN    Avb2Passthrough = !FixedPcdGetBool (PcdPablNoAvbSupported);
  BOOLEAN    NoAvbOrangeMode = FALSE;
  BOOLEAN    LicenseTermsAccepted = FALSE;
  UINT8      UiProfile = PABL_UI_PROFILE_AUTO;
  UINT8      ColorMode = PABL_COLOR_MODE_AUTO;
  UINT8      BootSplashMode = PABL_BOOT_SPLASH_EXECUTING;

  Status = ReadPostAblMiscCfg (&PrimaryBootTarget,
                               &OneShotAction,
                               &ScreenLogDisplay,
                               &RecordEarlyKlog,
                               &UiLanguage,
                               &BootWdogMode,
                               &Avb2Passthrough,
                               &NoAvbOrangeMode,
                               &LicenseTermsAccepted,
                               &UiProfile,
                               &ColorMode,
                               &BootSplashMode);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_WARN,
            "Post-ABL misc cfg unavailable (%r); using defaults\n",
            Status));
    mPrimaryBootTargetCached = POST_ABL_PRIMARY_BOOT_FASTBOOT;
    mScreenLogDisplayCached = TRUE;
    mRecordEarlyKlogCached = FALSE;
    mUiLanguageCached = PABL_UI_LANG_EN;
    mBootWdogModeCached = POST_ABL_BOOT_WDOG_DEFAULT;
    mAvb2PassthroughCached = !FixedPcdGetBool (PcdPablNoAvbSupported);
    mNoAvbOrangeModeCached = FALSE;
    mLicenseTermsAcceptedCached = FALSE;
    mUiProfileCached = PABL_UI_PROFILE_AUTO;
    mColorModeCached = PABL_COLOR_MODE_AUTO;
    mBootSplashModeCached = PABL_BOOT_SPLASH_EXECUTING;
    PablI18nSetLanguage (PABL_UI_LANG_EN);
    mPostAblCfgLoaded = TRUE;
    ApplyScreenLogDisplaySetting (TRUE);
    if (OutOneShotAction != NULL) {
      *OutOneShotAction = POST_ABL_ONESHOT_NONE;
    }
    return;
  }

  mPrimaryBootTargetCached = PrimaryBootTarget;
  mScreenLogDisplayCached = ScreenLogDisplay;
  mRecordEarlyKlogCached = RecordEarlyKlog;
  mUiLanguageCached = UiLanguage;
  mBootWdogModeCached = BootWdogMode;
  mAvb2PassthroughCached = Avb2Passthrough;
  mNoAvbOrangeModeCached = NoAvbOrangeMode;
  mLicenseTermsAcceptedCached = LicenseTermsAccepted;
  mUiProfileCached = UiProfile;
  mColorModeCached = ColorMode;
  mBootSplashModeCached = BootSplashMode;
  PablI18nSetLanguage (UiLanguage);
  mPostAblCfgLoaded = TRUE;
  DEBUG ((EFI_D_WARN,
          "Post-ABL misc cfg loaded: primary=%u oneshot=%u terms=%u lang=%u uiprofile=%u color=%u splash=%u\n",
          PrimaryBootTarget,
          OneShotAction,
          LicenseTermsAccepted ? 1U : 0U,
          UiLanguage,
          UiProfile,
          ColorMode,
          BootSplashMode));
  ApplyScreenLogDisplaySetting (ScreenLogDisplay);

  if (OneShotAction != POST_ABL_ONESHOT_NONE) {
    Status = WritePostAblMiscCfg (PrimaryBootTarget,
                                  POST_ABL_ONESHOT_NONE,
                                  ScreenLogDisplay,
                                  RecordEarlyKlog,
                                  UiLanguage,
                                  BootWdogMode,
                                  Avb2Passthrough,
                                  NoAvbOrangeMode,
                                  LicenseTermsAccepted,
                                  UiProfile,
                                  ColorMode,
                                  BootSplashMode);
    if (EFI_ERROR (Status)) {
      DEBUG ((EFI_D_ERROR,
              "Failed to clear Post-ABL one-shot flag (%u): %r\n",
              OneShotAction,
              Status));
    }
  }

  if (OutOneShotAction != NULL) {
    *OutOneShotAction = OneShotAction;
  }
}

STATIC VOID
EnsurePostAblMiscCfgLoaded (VOID)
{
  if (!mPostAblCfgLoaded) {
    UINT8   PrimaryBootTarget = POST_ABL_PRIMARY_BOOT_FASTBOOT;
    BOOLEAN ScreenLogDisplay = TRUE;
    BOOLEAN RecordEarlyKlog = FALSE;
    UINT8   UiLanguage = PABL_UI_LANG_EN;
    UINT8   BootWdogMode = POST_ABL_BOOT_WDOG_DEFAULT;
    BOOLEAN Avb2Passthrough = !FixedPcdGetBool (PcdPablNoAvbSupported);
    BOOLEAN NoAvbOrangeMode = FALSE;
    BOOLEAN LicenseTermsAccepted = FALSE;
    UINT8   UiProfile = PABL_UI_PROFILE_AUTO;
    UINT8   ColorMode = PABL_COLOR_MODE_AUTO;
    UINT8   BootSplashMode = PABL_BOOT_SPLASH_EXECUTING;

    if (!EFI_ERROR (ReadPostAblMiscCfg (&PrimaryBootTarget,
                                         NULL,
                                         &ScreenLogDisplay,
                                         &RecordEarlyKlog,
                                         &UiLanguage,
                                         &BootWdogMode,
                                         &Avb2Passthrough,
                                         &NoAvbOrangeMode,
                                         &LicenseTermsAccepted,
                                         &UiProfile,
                                         &ColorMode,
                                         &BootSplashMode))) {
      mPrimaryBootTargetCached = PrimaryBootTarget;
      mScreenLogDisplayCached = ScreenLogDisplay;
      mRecordEarlyKlogCached = RecordEarlyKlog;
      mUiLanguageCached = UiLanguage;
      mBootWdogModeCached = BootWdogMode;
      mAvb2PassthroughCached = Avb2Passthrough;
      mNoAvbOrangeModeCached = NoAvbOrangeMode;
      mLicenseTermsAcceptedCached = LicenseTermsAccepted;
      mUiProfileCached = UiProfile;
      mColorModeCached = ColorMode;
      mBootSplashModeCached = BootSplashMode;
    } else {
      mPrimaryBootTargetCached = POST_ABL_PRIMARY_BOOT_FASTBOOT;
      mScreenLogDisplayCached = TRUE;
      mRecordEarlyKlogCached = FALSE;
      mUiLanguageCached = PABL_UI_LANG_EN;
      mBootWdogModeCached = POST_ABL_BOOT_WDOG_DEFAULT;
      mAvb2PassthroughCached = !FixedPcdGetBool (PcdPablNoAvbSupported);
      mNoAvbOrangeModeCached = FALSE;
      mLicenseTermsAcceptedCached = FALSE;
      mUiProfileCached = PABL_UI_PROFILE_AUTO;
      mColorModeCached = PABL_COLOR_MODE_AUTO;
      mBootSplashModeCached = PABL_BOOT_SPLASH_EXECUTING;
    }
    PablI18nSetLanguage (mUiLanguageCached);
    mPostAblCfgLoaded = TRUE;
  }
}

VOID
ReloadPostAblMiscCfg (VOID)
{
  mPostAblCfgLoaded = FALSE;
  EnsurePostAblMiscCfgLoaded ();
  ApplyScreenLogDisplaySetting (mScreenLogDisplayCached);
}

UINT8 GetPrimaryBootTarget (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mPrimaryBootTargetCached;
}

CONST CHAR8 *GetPrimaryBootTargetName (IN UINT8 Target)
{
  switch (Target) {
  case POST_ABL_PRIMARY_BOOT_ESP:
    return "UEFI ESP";
  case POST_ABL_PRIMARY_BOOT_ANDROID:
    return "Android (Trailing Boot)";
  case POST_ABL_PRIMARY_BOOT_FASTBOOT:
  default:
    return "Post-ABL Fastboot";
  }
}

CONST CHAR8 *GetPrimaryBootTargetDisplayName (IN UINT8 Target)
{
  switch (Target) {
  case POST_ABL_PRIMARY_BOOT_ESP:
    return PablStr (STR_TARGET_ESP);
  case POST_ABL_PRIMARY_BOOT_ANDROID:
    return PablStr (STR_TARGET_ANDROID);
  case POST_ABL_PRIMARY_BOOT_FASTBOOT:
  default:
    return PablStr (STR_TARGET_PABL);
  }
}

BOOLEAN IsPrimaryBootEspEnabled (VOID)
{
  return (GetPrimaryBootTarget () == POST_ABL_PRIMARY_BOOT_ESP);
}

BOOLEAN IsScreenLogDisplayEnabled (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mScreenLogDisplayCached;
}

BOOLEAN IsRecordEarlyKlogEnabled (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mRecordEarlyKlogCached;
}

UINT8 GetUiLanguage (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mUiLanguageCached;
}

UINT8 GetUiProfileConfig (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mUiProfileCached;
}

UINT8 GetColorModeConfig (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mColorModeCached;
}

CONST CHAR8 *GetColorModeName (IN UINT8 ColorMode)
{
  switch (ColorMode) {
  case PABL_COLOR_MODE_DARK:
    return "dark";
  case PABL_COLOR_MODE_LIGHT:
    return "light";
  case PABL_COLOR_MODE_AUTO:
  default:
    return "auto";
  }
}

UINT8 GetBootSplashModeConfig (VOID)
{
  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return PABL_BOOT_SPLASH_EXECUTING;
  }
  EnsurePostAblMiscCfgLoaded ();
  return mBootSplashModeCached;
}

CONST CHAR8 *GetBootSplashModeName (IN UINT8 Mode)
{
  switch (Mode) {
  case PABL_BOOT_SPLASH_STATE_WARN:
    return "state-warn";
  case PABL_BOOT_SPLASH_EXECUTING:
  default:
    return "executing";
  }
}

CONST CHAR8 *GetBootSplashModeDisplayName (IN UINT8 Mode)
{
  switch (Mode) {
  case PABL_BOOT_SPLASH_STATE_WARN:
    return PablStr (STR_BOOT_SPLASH_STATE_WARN);
  case PABL_BOOT_SPLASH_EXECUTING:
  default:
    return PablStr (STR_BOOT_SPLASH_EXECUTING);
  }
}

BOOLEAN IsBootSplashStateWarnSupported (VOID)
{
  return FixedPcdGetBool (PcdPablNoAvbSupported) && !IsAvb2ModeDetected ();
}

BOOLEAN IsBootSplashStateWarnActive (VOID)
{
  return IsBootSplashStateWarnSupported () &&
         (GetBootSplashModeConfig () == PABL_BOOT_SPLASH_STATE_WARN);
}

CONST CHAR8 *GetUiProfileName (IN UINT8 Profile)
{
  switch (Profile) {
  case PABL_UI_PROFILE_MINIMAL:
    return "minimal";
  case PABL_UI_PROFILE_CONSOLE:
    return "console";
  case PABL_UI_PROFILE_FANCY:
    return "fancy";
  case PABL_UI_PROFILE_AUTO:
  default:
    return "auto";
  }
}

CONST CHAR8 *GetUiProfileDisplayName (IN UINT8 Profile)
{
  switch (Profile) {
  case PABL_UI_PROFILE_MINIMAL:
    return PablStr (STR_UI_PROFILE_MINIMAL);
  case PABL_UI_PROFILE_CONSOLE:
    return PablStr (STR_UI_PROFILE_CONSOLE);
  case PABL_UI_PROFILE_FANCY:
    return PablStr (STR_UI_PROFILE_FANCY);
  case PABL_UI_PROFILE_AUTO:
  default:
    return PablStr (STR_UI_PROFILE_AUTO);
  }
}

UINT8 GetBootHwWdogMode (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mBootWdogModeCached;
}

BOOLEAN IsBootHwWdogEnabled (VOID)
{
  UINT8 Mode = GetBootHwWdogMode ();
  if (Mode == POST_ABL_BOOT_WDOG_OFF) {
    return FALSE;
  }
  if (Mode == POST_ABL_BOOT_WDOG_ON) {
    return TRUE;
  }
  return FixedPcdGetBool (PcdBootHwWdogGuard);
}

BOOLEAN IsAvb2PassthroughEnabled (VOID)
{
  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return TRUE;
  }
  EnsurePostAblMiscCfgLoaded ();
  return mAvb2PassthroughCached;
}

BOOLEAN IsNoAvbOrangeModeEnabled (VOID)
{
  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return FALSE;
  }
  EnsurePostAblMiscCfgLoaded ();
  return mNoAvbOrangeModeCached;
}

BOOLEAN IsLicenseTermsAccepted (VOID)
{
  EnsurePostAblMiscCfgLoaded ();
  return mLicenseTermsAcceptedCached;
}

BOOLEAN IsLicenseTermsDeclined (VOID)
{
  return mLicenseTermsDeclined;
}

VOID SetLicenseTermsDeclined (IN BOOLEAN Declined)
{
  mLicenseTermsDeclined = Declined;
}

EFI_STATUS
SetPrimaryBootTarget (
  IN UINT8 Target
  )
{
  EFI_STATUS Status;

  if (Target > POST_ABL_PRIMARY_BOOT_ANDROID) {
    return EFI_INVALID_PARAMETER;
  }

  Status = WritePostAblMiscCfg (Target, POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetPrimaryBootTarget: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetScreenLogDisplayEnabled (
  IN BOOLEAN Enabled
  )
{
  EFI_STATUS Status;

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                Enabled,
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetScreenLogDisplayEnabled: persist to misc failed: %r\n",
            Status));
    return Status;
  }

  ApplyScreenLogDisplaySetting (Enabled);
  return EFI_SUCCESS;
}

EFI_STATUS
SetRecordEarlyKlogEnabled (
  IN BOOLEAN Enabled
  )
{
  EFI_STATUS Status;

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                Enabled,
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetRecordEarlyKlogEnabled: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetUiLanguage (
  IN UINT8 Lang
  )
{
  EFI_STATUS Status;

  if (Lang >= PABL_UI_LANG_MAX) {
    return EFI_INVALID_PARAMETER;
  }

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                Lang,
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetUiLanguage: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetUiProfileConfig (
  IN UINT8 Profile
  )
{
  EFI_STATUS Status;

  if (Profile >= PABL_UI_PROFILE_MAX) {
    return EFI_INVALID_PARAMETER;
  }

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                Profile,
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetUiProfileConfig: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetColorModeConfig (
  IN UINT8 ColorMode
  )
{
  EFI_STATUS Status;

  if (ColorMode >= PABL_COLOR_MODE_MAX) {
    return EFI_INVALID_PARAMETER;
  }

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                ColorMode,
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetColorModeConfig: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetBootSplashModeConfig (
  IN UINT8 Mode
  )
{
  EFI_STATUS Status;

  if (Mode >= PABL_BOOT_SPLASH_MAX) {
    return EFI_INVALID_PARAMETER;
  }
  if (!FixedPcdGetBool (PcdPablNoAvbSupported) &&
      (Mode != PABL_BOOT_SPLASH_EXECUTING)) {
    return EFI_UNSUPPORTED;
  }

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                Mode);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetBootSplashModeConfig: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetBootHwWdogMode (
  IN UINT8 Mode
  )
{
  EFI_STATUS Status;

  if (Mode > POST_ABL_BOOT_WDOG_ON) {
    return EFI_INVALID_PARAMETER;
  }

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                Mode,
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetBootHwWdogMode: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetAvb2PassthroughEnabled (
  IN BOOLEAN Enabled
  )
{
  EFI_STATUS Status;

  if (!FixedPcdGetBool (PcdPablNoAvbSupported) && !Enabled) {
    return EFI_UNSUPPORTED;
  }

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                Enabled,
                                IsNoAvbOrangeModeEnabled (),
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetAvb2PassthroughEnabled: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetNoAvbOrangeModeEnabled (
  IN BOOLEAN Enabled
  )
{
  EFI_STATUS Status;

  if (!FixedPcdGetBool (PcdPablNoAvbSupported) && Enabled) {
    return EFI_UNSUPPORTED;
  }

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                Enabled,
                                IsLicenseTermsAccepted (),
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetNoAvbOrangeModeEnabled: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
SetLicenseTermsAccepted (
  IN BOOLEAN Accepted
  )
{
  EFI_STATUS Status;

  Status = WritePostAblMiscCfg (GetPrimaryBootTarget (), POST_ABL_ONESHOT_NONE,
                                IsScreenLogDisplayEnabled (),
                                IsRecordEarlyKlogEnabled (),
                                GetUiLanguage (),
                                GetBootHwWdogMode (),
                                IsAvb2PassthroughEnabled (),
                                IsNoAvbOrangeModeEnabled (),
                                Accepted,
                                GetUiProfileConfig (),
                                GetColorModeConfig (),
                                GetBootSplashModeConfig ());
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "SetLicenseTermsAccepted: persist to misc failed: %r\n",
            Status));
    return Status;
  }
  return EFI_SUCCESS;
}

STATIC VOID
SanitizeAsciiString (
  IN OUT CHAR8 *Str,
  IN UINTN      Size
  )
{
  UINTN i;

  if (Str == NULL || Size == 0) {
    return;
  }
  for (i = 0; i < Size - 1U; i++) {
    UINT8 Ch = (UINT8)Str[i];
    if (Ch == 0U) {
      break;
    }
    if (Ch < 0x20U || Ch > 0x7EU) {
      Str[i] = '\0';
      break;
    }
  }
  Str[Size - 1U] = '\0';
}

EFI_STATUS
ReadPostAblUpdateHint (
  OUT PABL_UPDATE_HINT *OutHint
  )
{
  EFI_STATUS            Status;
  EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
  UINT32                BlockSize;
  EFI_LBA               Lba;
  UINTN                 OffsetInBlock;
  UINT8                 *Buf = NULL;
  PABL_UPDATE_HINT      Hint;
  UINT32                CalcCrc = 0;

  if (OutHint == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (OutHint, sizeof (*OutHint));

  Status = LocateMiscPartitionBlkIo (&BlkIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  BlockSize = BlkIo->Media->BlockSize;
  Lba = PABL_UPD_MISC_OFFSET / BlockSize;
  OffsetInBlock = PABL_UPD_MISC_OFFSET % BlockSize;
  if (OffsetInBlock + sizeof (PABL_UPDATE_HINT) > BlockSize ||
      Lba > BlkIo->Media->LastBlock) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Buf = AllocateZeroPool (BlockSize);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, Buf);
  if (EFI_ERROR (Status)) {
    FreePool (Buf);
    return Status;
  }

  CopyMem (&Hint, Buf + OffsetInBlock, sizeof (Hint));
  FreePool (Buf);

  if (Hint.Magic != PABL_UPD_MISC_MAGIC ||
      Hint.StructVersion != PABL_UPD_MISC_VERSION) {
    return EFI_NOT_FOUND;
  }

  Status = gBS->CalculateCrc32 (&Hint, OFFSET_OF (PABL_UPDATE_HINT, Crc32), &CalcCrc);
  if (EFI_ERROR (Status) || CalcCrc != Hint.Crc32) {
    DEBUG ((EFI_D_ERROR,
            "Post-ABL update hint CRC mismatch (got 0x%08x, expected 0x%08x)\n",
            CalcCrc,
            Hint.Crc32));
    return EFI_CRC_ERROR;
  }

  SanitizeAsciiString (Hint.LatestPablVerName, sizeof (Hint.LatestPablVerName));
  SanitizeAsciiString (Hint.LatestModVerName, sizeof (Hint.LatestModVerName));
  CopyMem (OutHint, &Hint, sizeof (Hint));
  return EFI_SUCCESS;
}

EFI_STATUS
ReadPostAblRtcAnchor (
  OUT PABL_RTC_ANCHOR *OutAnchor
  )
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL  *BlkIo = NULL;
  UINT32                 BlockSize;
  EFI_LBA                Lba;
  UINTN                  OffsetInBlock;
  UINT8                  *Buf = NULL;
  PABL_RTC_ANCHOR        Anchor;
  UINT32                 CalcCrc = 0;

  if (OutAnchor == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (OutAnchor, sizeof (*OutAnchor));

  Status = LocateMiscPartitionBlkIo (&BlkIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  BlockSize = BlkIo->Media->BlockSize;
  Lba = PABL_RTC_MISC_OFFSET / BlockSize;
  OffsetInBlock = PABL_RTC_MISC_OFFSET % BlockSize;
  if (OffsetInBlock + sizeof (PABL_RTC_ANCHOR) > BlockSize ||
      Lba > BlkIo->Media->LastBlock) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Buf = AllocateZeroPool (BlockSize);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, Buf);
  if (EFI_ERROR (Status)) {
    FreePool (Buf);
    return Status;
  }

  CopyMem (&Anchor, Buf + OffsetInBlock, sizeof (Anchor));
  FreePool (Buf);

  if (Anchor.Magic != PABL_RTC_MISC_MAGIC) {
    return EFI_NOT_FOUND;
  }
  if (Anchor.StructVersion != PABL_RTC_MISC_VERSION) {
    return EFI_UNSUPPORTED;
  }

  Status = gBS->CalculateCrc32 (&Anchor, OFFSET_OF (PABL_RTC_ANCHOR, Crc32), &CalcCrc);
  if (EFI_ERROR (Status) || CalcCrc != Anchor.Crc32) {
    DEBUG ((EFI_D_ERROR,
            "Post-ABL RTC anchor CRC mismatch (got 0x%08x, expected 0x%08x)\n",
            CalcCrc,
            Anchor.Crc32));
    return EFI_CRC_ERROR;
  }

  if ((Anchor.Flags & PABL_RTC_FLAG_VALID) == 0U ||
      Anchor.AnchorRtcRaw == 0U ||
      Anchor.AnchorUtcSec < PABL_RTC_MIN_UTC_SEC ||
      Anchor.TzOffsetSec < PABL_RTC_MIN_TZ_OFFSET_SEC ||
      Anchor.TzOffsetSec > PABL_RTC_MAX_TZ_OFFSET_SEC) {
    return EFI_COMPROMISED_DATA;
  }

  CopyMem (OutAnchor, &Anchor, sizeof (Anchor));
  return EFI_SUCCESS;
}

EFI_STATUS
RecordPostAblBootVersionStamp (
  IN BOOLEAN BootIntoRecovery,
  IN BOOLEAN MultiSlotBoot
  )
{
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL  *BlkIo = NULL;
  UINT32                 BlockSize;
  EFI_LBA                Lba;
  UINTN                  OffsetInBlock;
  UINT8                  *Buf = NULL;
  UINT8                  *VerifyBuf = NULL;
  PABL_BOOT_VER_STAMP    Stamp;
  UINT32                 Attempt;
  UINT8                  BootSlot = PABL_VER_SLOT_NONE;

  if (MultiSlotBoot) {
    Slot CurSlot = GetCurrentSlotSuffix ();
    if (StrCmp (CurSlot.Suffix, L"_a") == 0) {
      BootSlot = 0U;
    } else if (StrCmp (CurSlot.Suffix, L"_b") == 0) {
      BootSlot = 1U;
    }
  }

  ZeroMem (&Stamp, sizeof (Stamp));
  Stamp.Magic = PABL_VER_MISC_MAGIC;
  Stamp.StructVersion = PABL_VER_MISC_VERSION;
  Stamp.Flags = PABL_VER_FLAG_VALID |
                (BootIntoRecovery ? PABL_VER_FLAG_RECOVERY : 0U);
  Stamp.VerCode = PABL_FB_VERSION_CODE;
  Stamp.BootSlot = BootSlot;
  AsciiStrnCpyS (Stamp.VerName,
                 sizeof (Stamp.VerName),
                 PABL_FB_VERSION_NAME,
                 sizeof (Stamp.VerName) - 1U);
  SanitizeAsciiString (Stamp.VerName, sizeof (Stamp.VerName));

  Status = gBS->CalculateCrc32 (&Stamp,
                                OFFSET_OF (PABL_BOOT_VER_STAMP, Crc32),
                                &Stamp.Crc32);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = LocateMiscPartitionBlkIo (&BlkIo);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  BlockSize = BlkIo->Media->BlockSize;
  if (BlockSize == 0U) {
    return EFI_BAD_BUFFER_SIZE;
  }
  Lba = PABL_VER_MISC_OFFSET / BlockSize;
  OffsetInBlock = PABL_VER_MISC_OFFSET % BlockSize;
  if (OffsetInBlock + sizeof (Stamp) > BlockSize ||
      Lba > BlkIo->Media->LastBlock) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Buf = AllocateZeroPool (BlockSize);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, Buf);
  if (!EFI_ERROR (Status) &&
      CompareMem (Buf + OffsetInBlock, &Stamp, sizeof (Stamp)) == 0) {
    FreePool (Buf);
    return EFI_SUCCESS;
  }
  if (EFI_ERROR (Status)) {
    ZeroMem (Buf, BlockSize);
  }

  VerifyBuf = AllocateZeroPool (BlockSize);
  if (VerifyBuf == NULL) {
    FreePool (Buf);
    return EFI_OUT_OF_RESOURCES;
  }

  CopyMem (Buf + OffsetInBlock, &Stamp, sizeof (Stamp));
  for (Attempt = 0U; Attempt < POST_ABL_MISC_WRITE_ATTEMPTS; Attempt++) {
    Status = BlkIo->WriteBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, Buf);
    if (EFI_ERROR (Status)) {
      continue;
    }
    if (BlkIo->FlushBlocks != NULL) {
      Status = BlkIo->FlushBlocks (BlkIo);
      if (EFI_ERROR (Status)) {
        continue;
      }
    }
    Status = BlkIo->ReadBlocks (BlkIo, BlkIo->Media->MediaId, Lba, BlockSize, VerifyBuf);
    if (!EFI_ERROR (Status) &&
        CompareMem (VerifyBuf + OffsetInBlock, &Stamp, sizeof (Stamp)) == 0) {
      DEBUG ((EFI_D_WARN,
              "Post-ABL boot version stamp updated at misc+0x%x (ver=%a #%u slot=%u)\n",
              PABL_VER_MISC_OFFSET,
              Stamp.VerName,
              Stamp.VerCode,
              (UINT32)Stamp.BootSlot));
      FreePool (VerifyBuf);
      FreePool (Buf);
      return EFI_SUCCESS;
    }
  }

  FreePool (VerifyBuf);
  FreePool (Buf);
  return EFI_DEVICE_ERROR;
}

BOOLEAN
IsPostAblUpdateAvailable (
  OUT CHAR8  *OutVerName OPTIONAL,
  IN  UINTN   OutVerNameSize,
  OUT UINT32 *OutVerCode OPTIONAL
  )
{
  PABL_UPDATE_HINT Hint;

  if (OutVerName != NULL && OutVerNameSize > 0) {
    OutVerName[0] = '\0';
  }
  if (OutVerCode != NULL) {
    *OutVerCode = 0U;
  }

  if (EFI_ERROR (ReadPostAblUpdateHint (&Hint))) {
    return FALSE;
  }

  if ((Hint.Flags & PABL_UPD_FLAG_ENABLED) == 0U) {
    return FALSE;
  }

  if ((Hint.LatestPablVerCode <= PABL_FB_VERSION_CODE) ||
      (Hint.DismissedVerCode >= Hint.LatestPablVerCode)) {
    return FALSE;
  }

  if (OutVerName != NULL && OutVerNameSize > 0) {
    if (Hint.LatestPablVerName[0] != '\0') {
      AsciiStrCpyS (OutVerName, OutVerNameSize, Hint.LatestPablVerName);
    } else {
      AsciiSPrint (OutVerName, OutVerNameSize, "#%u", Hint.LatestPablVerCode);
    }
  }
  if (OutVerCode != NULL) {
    *OutVerCode = Hint.LatestPablVerCode;
  }
  return TRUE;
}

VOID
DisplayBootExecutingOverlay (VOID)
{
  CONST CHAR8 *BannerMsg = PablStr (STR_BOOT_EXECUTING_BANNER);
  UINT32       ActualY = 0U;
  EFI_STATUS   Status;

  if ((BannerMsg == NULL) || (BannerMsg[0] == '\0')) {
    return;
  }

  Status = DrawCenteredBootBannerAtPct (BannerMsg,
                                        COMMON_FACTOR,
                                        BGR_WHITE,
                                        BGR_BLACK,
                                        PABL_FB_UPDATE_BANNER_Y_PCT,
                                        &ActualY);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "BootExecutingBanner: failed to draw banner (%r)\n",
            Status));
  } else {
    DEBUG ((EFI_D_WARN,
            "BootExecutingBanner: drew banner at Y=%u (%u%%)\n",
            ActualY, PABL_FB_UPDATE_BANNER_Y_PCT));
  }
}

STATIC UINT32
ComputeV3BootFontScale (
  IN UINT32 Width,
  IN UINT32 Height,
  IN UINT32 ScaleFactorType
  )
{
  UINT32 NumPerRow = (Width < Height) ? CHAR_NUM_PERROW_POR : CHAR_NUM_PERROW_HOR;
  UINT32 MaxRowLimit = (Width < Height) ? MAX_ROW_FOR_POR : MAX_ROW_FOR_HOR;
  UINT32 Scale1 = (Width / EDK2_GLYPH_WIDTH) / NumPerRow;
  UINT32 Scale2 = (Height / EDK2_GLYPH_HEIGHT) / MaxRowLimit;
  UINT32 BaseScale = (Scale1 > Scale2) ? Scale2 : Scale1;

  if (BaseScale < 2U) {
    BaseScale = 1U;
  } else if (BaseScale > (8U / MAX_FACTORTYPE)) {
    BaseScale = 8U / MAX_FACTORTYPE;
  }
  return BaseScale * ScaleFactorType;
}

STATIC VOID
DrawEdk2Bitmap8x19Char (
  IN OUT PABL_CANVAS_CTX               *Ctx,
  IN     INT32                          X,
  IN     INT32                          Y,
  IN     CHAR8                          Ch,
  IN     UINT32                         Scale,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  UINT32       Idx;
  UINT32       Row;
  UINT32       Col;
  CONST UINT8 *Glyph;

  if ((Ctx == NULL) || (Scale == 0U)) {
    return;
  }
  if (((UINT8)Ch < EDK2_ASCII_FIRST) || ((UINT8)Ch > EDK2_ASCII_LAST)) {
    Ch = '?';
  }
  Idx = (UINT32)((UINT8)Ch - EDK2_ASCII_FIRST);
  Glyph = mEdk2Ascii8x19[Idx];

  for (Row = 0U; Row < EDK2_GLYPH_HEIGHT; Row++) {
    UINT8 Bits = Glyph[Row];
    if (Bits == 0U) {
      continue;
    }
    for (Col = 0U; Col < EDK2_GLYPH_WIDTH; Col++) {
      if ((Bits & (UINT8)(0x80U >> Col)) != 0U) {
        PablCanvasFillRect (Ctx,
                            X + (INT32)(Col * Scale),
                            Y + (INT32)(Row * Scale),
                            (INT32)Scale,
                            (INT32)Scale,
                            Color);
      }
    }
  }
}

STATIC INT32
DrawEdk2Bitmap8x19Wrapped (
  IN OUT PABL_CANVAS_CTX               *Ctx,
  IN     INT32                          X,
  IN     INT32                          Y,
  IN     INT32                          MaxWidth,
  IN     CONST CHAR8                   *Str,
  IN     UINT32                         Scale,
  IN     EFI_GRAPHICS_OUTPUT_BLT_PIXEL  Color
  )
{
  UINT32 CharAdv;
  UINT32 LineH;
  UINT32 MaxCols;
  INT32  CurY = Y;
  UINTN  Len;
  UINTN  Pos = 0U;

  if ((Ctx == NULL) || (Str == NULL) || (Scale == 0U) || (MaxWidth <= 0)) {
    return 0;
  }

  CharAdv = EDK2_GLYPH_WIDTH * Scale;
  LineH = EDK2_GLYPH_HEIGHT * Scale;
  MaxCols = (UINT32)MaxWidth / CharAdv;
  if (MaxCols == 0U) {
    MaxCols = 1U;
  }
  Len = AsciiStrLen (Str);

  while (Pos < Len) {
    UINTN LineStart;
    UINTN LineEnd;
    UINTN LastSpace = 0U;
    UINTN i;
    INT32 CurX;

    if (Str[Pos] == '\n') {
      CurY += (INT32)LineH;
      Pos++;
      continue;
    }

    LineStart = Pos;
    LineEnd = LineStart;
    while ((LineEnd < Len) && (Str[LineEnd] != '\n') &&
           ((LineEnd - LineStart) < MaxCols)) {
      if (Str[LineEnd] == ' ') {
        LastSpace = LineEnd;
      }
      LineEnd++;
    }

    if ((LineEnd < Len) && (Str[LineEnd] != '\n') && (Str[LineEnd] != ' ') &&
        (LastSpace > LineStart)) {
      LineEnd = LastSpace;
    }

    CurX = X;
    for (i = LineStart; i < LineEnd; i++) {
      DrawEdk2Bitmap8x19Char (Ctx, CurX, CurY, Str[i], Scale, Color);
      CurX += (INT32)CharAdv;
    }
    CurY += (INT32)LineH;

    Pos = LineEnd;
    if ((Pos < Len) && (Str[Pos] == '\n')) {
      Pos++;
    } else {
      while ((Pos < Len) && (Str[Pos] == ' ')) {
        Pos++;
      }
    }
  }

  return CurY - Y;
}

EFI_STATUS
RenderBootStateWarningFrame (
  IN BOOLEAN IsOrange,
  IN UINT32  RemainingSec
  )
{
  EFI_STATUS                    Status;
  PABL_CANVAS_CTX               Ctx;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL Black;
  EFI_GRAPHICS_OUTPUT_BLT_PIXEL TextColor;
  UINT32                        BodyScale;
  UINT32                        TitleScale;
  INT32                         BodyCharW;
  INT32                         BodyLineH;
  INT32                         ColX;
  INT32                         ColW;
  INT32                         CurY;
  INT32                         HintY;
  UINT32                        Sec;
  CHAR8                         CountBuf[96];

  Status = PablCanvasBeginFrame (FALSE, &Ctx);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Black = PablRgb (0x00, 0x00, 0x00);
  /* Classic AOSP/MTK coloring aligned with v3.0.0 DrawUI BGR_YELLOW / BGR_GREEN */
  TextColor = IsOrange ? PablRgb (0xFF, 0xFF, 0x00)
                       : PablRgb (0x00, 0xFF, 0x00);

  PablCanvasFillRect (&Ctx, 0, 0, (INT32)Ctx.ScreenW, (INT32)Ctx.ScreenH, Black);

  BodyScale = ComputeV3BootFontScale (Ctx.ScreenW, Ctx.ScreenH, COMMON_FACTOR);
  TitleScale = ComputeV3BootFontScale (Ctx.ScreenW, Ctx.ScreenH, BIG_FACTOR);
  BodyCharW = (INT32)(EDK2_GLYPH_WIDTH * BodyScale);
  BodyLineH = (INT32)(EDK2_GLYPH_HEIGHT * BodyScale);

  ColW = (Ctx.ScreenW > Ctx.ScreenH)
             ? (INT32)((Ctx.ScreenW * 76U) / 100U)
             : ((INT32)Ctx.ScreenW - (BodyCharW * 4));
  if (ColW < (BodyCharW * 20)) {
    ColW = (INT32)Ctx.ScreenW - (BodyCharW * 2);
  }
  if (ColW < BodyCharW) {
    ColW = (INT32)Ctx.ScreenW;
  }
  ColX = ((INT32)Ctx.ScreenW - ColW) / 2;

  CurY = Ctx.SafeTopPx + (BodyLineH * 2);

  CurY += DrawEdk2Bitmap8x19Wrapped (
              &Ctx, ColX, CurY, ColW,
              IsOrange ? "ORANGE STATE" : "GREEN STATE",
              TitleScale, TextColor);
  CurY += BodyLineH;

  if (IsOrange) {
    CurY += DrawEdk2Bitmap8x19Wrapped (
                &Ctx, ColX, CurY, ColW,
                "Your device has been unlocked and can't be trusted.\n"
                "Software integrity cannot be guaranteed. Any data stored on the device may be available to attackers.\n\n"
                "Visit this link on another device:\n"
                "g.co/ABH",
                BodyScale, TextColor);
  } else {
    CurY += DrawEdk2Bitmap8x19Wrapped (
                &Ctx, ColX, CurY, ColW,
                "Your device is booting in GREEN verified state and can be trusted.\n"
                "Bootloader is locked or Spoof GREEN is active under PABL-FB.",
                BodyScale, TextColor);
  }

  CurY += BodyLineH;

  Sec = (RemainingSec > 0U) ? RemainingSec : 1U;
  AsciiSPrint (CountBuf, sizeof (CountBuf),
               (Sec == 1U) ? "Your device will boot in %u second."
                           : "Your device will boot in %u seconds.",
               Sec);
  CurY += DrawEdk2Bitmap8x19Wrapped (&Ctx, ColX, CurY, ColW, CountBuf,
                                     BodyScale, TextColor);

  HintY = (INT32)Ctx.ScreenH - (BodyLineH * 3);
  if (HintY < (CurY + BodyLineH)) {
    HintY = CurY + BodyLineH;
  }
  DrawEdk2Bitmap8x19Wrapped (&Ctx, ColX, HintY, ColW,
                             "Press Power key to continue immediately.",
                             BodyScale, TextColor);

  return PablCanvasEndFrame (&Ctx);
}

VOID
DisplayBootStateWarningScreen (VOID)
{
  BOOLEAN    IsOrange;
  BOOLEAN    PrevSuppress;
  BOOLEAN    PowerReleased;
  UINT32     Key = SCAN_NULL;
  UINT64     StartMs;
  UINT32     LastShownSec = 0U;
  EFI_STATUS Status;

  if (!IsBootSplashStateWarnActive () || !IsEnableDisplayMenuFlagSupported ()) {
    return;
  }

  IsOrange = IsNoAvbRealOrangeActive ();
  PrevSuppress = IsScreenLogTemporarilySuppressed ();
  SetScreenLogTemporarySuppress (TRUE);
  (VOID)BackUpBootLogoBltBuffer ();

  if (PablGhWdogIsEnabled ()) {
    PablGhWdogPet ();
  }

  /* Edge-trigger Power key: ignore if still held from power-on or menu press */
  PowerReleased = TRUE;
  if (!EFI_ERROR (GetKeyPress (&Key)) && (Key == SCAN_SUSPEND)) {
    PowerReleased = FALSE;
  }

  DEBUG ((EFI_D_WARN,
          "BootStateWarn: showing %a STATE prompt (5s, press Power to continue)\n",
          IsOrange ? "ORANGE" : "GREEN"));

  StartMs = GetTimerCountms ();
  while (TRUE) {
    UINT64 ElapsedMs = GetTimerCountms () - StartMs;
    UINT32 RemSec;

    if (ElapsedMs >= PABL_BOOT_STATE_WARN_TIMEOUT_MS) {
      break;
    }

    RemSec = (UINT32)(((PABL_BOOT_STATE_WARN_TIMEOUT_MS - ElapsedMs) + 999ULL) / 1000ULL);
    if (RemSec == 0U) {
      RemSec = 1U;
    }
    if (RemSec != LastShownSec) {
      Status = RenderBootStateWarningFrame (IsOrange, RemSec);
      if (EFI_ERROR (Status)) {
        DEBUG ((EFI_D_ERROR,
                "BootStateWarn: failed to render frame (%r)\n",
                Status));
        break;
      }
      LastShownSec = RemSec;
      if (PablGhWdogIsEnabled ()) {
        PablGhWdogPet ();
      }
    }

    Key = SCAN_NULL;
    Status = GetKeyPress (&Key);
    if (!EFI_ERROR (Status) && (Key == SCAN_SUSPEND)) {
      if (PowerReleased) {
        DEBUG ((EFI_D_WARN,
                "BootStateWarn: Power key pressed; continuing boot immediately\n"));
        break;
      }
    } else {
      PowerReleased = TRUE;
    }

    MicroSecondDelay (25000);
  }

  RestoreBootLogoBitBuffer ();
  SetScreenLogTemporarySuppress (PrevSuppress);
  if (PablGhWdogIsEnabled ()) {
    PablGhWdogPet ();
  }
}

VOID
DisplayBootUpdateHintOverlay (VOID)
{
  CHAR8      VerName[32] = "";
  UINT32     VerCode = 0U;
  CHAR8      BannerMsg[MAX_MSG_SIZE] = "";
  UINT32     ActualY = 0U;
  EFI_STATUS Status;

  if (IsPostAblUpdateAvailable (VerName, sizeof (VerName), &VerCode)) {
    AsciiSPrint (BannerMsg, sizeof (BannerMsg),
                 PablStr (STR_BOOT_UPD_BANNER_FMT),
                 VerName, VerCode);
  } else if (PABL_FB_ALWAYS_SHOW_UPDATE_PROMPT) {
    AsciiSPrint (BannerMsg, sizeof (BannerMsg),
                 PablStr (STR_BOOT_UPD_BANNER_DBG_FMT),
                 PABL_FB_VERSION_NAME,
                 (UINT32)PABL_FB_VERSION_CODE,
                 (UINT32)PABL_FB_UPDATE_BANNER_Y_PCT);
  } else {
    return;
  }

  Status = DrawCenteredBootBannerAtPct (BannerMsg,
                                        COMMON_FACTOR,
                                        BGR_YELLOW,
                                        BGR_BLACK,
                                        PABL_FB_UPDATE_BANNER_Y_PCT,
                                        &ActualY);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "BootUpdateHint: failed to draw banner (%r): %a\n",
            Status, BannerMsg));
  } else {
    DEBUG ((EFI_D_WARN,
            "BootUpdateHint: drew banner at Y=%u (%u%%): %a\n",
            ActualY, PABL_FB_UPDATE_BANNER_Y_PCT, BannerMsg));
  }
}

EFI_STATUS
RequestPostAblOneShotAction (IN UINT8 OneShotAction)
{
  return WritePostAblMiscCfg (GetPrimaryBootTarget (),
                              OneShotAction,
                              IsScreenLogDisplayEnabled (),
                              IsRecordEarlyKlogEnabled (),
                              GetUiLanguage (),
                              GetBootHwWdogMode (),
                              IsAvb2PassthroughEnabled (),
                              IsNoAvbOrangeModeEnabled (),
                              IsLicenseTermsAccepted (),
                              GetUiProfileConfig (),
                              GetColorModeConfig (),
                              GetBootSplashModeConfig ());
}

EFI_STATUS
RequestPostAblFastbootOneShot (VOID)
{
  return RequestPostAblOneShotAction (POST_ABL_ONESHOT_FASTBOOT_MENU);
}

VOID
RebootToPostAblFastboot (VOID)
{
  EFI_STATUS Status = RequestPostAblFastbootOneShot ();
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "RebootToPostAblFastboot: failed to write misc flag: %r\n",
            Status));
  }
  RebootDevice (NORMAL_MODE);
}

EFI_STATUS
RebootToRecoveryCold (VOID)
{
  EFI_STATUS Status = WriteRecoveryMessage (RECOVERY_BOOT_RECOVERY);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "RebootToRecoveryCold: WriteRecoveryMessage failed: %r\n",
            Status));
    return Status;
  }
  gST->ConOut->ClearScreen (gST->ConOut);
  RebootDevice (NORMAL_MODE);
  return EFI_SUCCESS;
}

EFI_STATUS
RebootToFastbootD (VOID)
{
  EFI_STATUS Status;

  if (!IsDynamicPartitionSupport ()) {
    DEBUG ((EFI_D_ERROR,
            "RebootToFastbootD: dynamic partitions not supported\n"));
    return EFI_UNSUPPORTED;
  }

  Status = WriteRecoveryMessage (RECOVERY_BOOT_FASTBOOT);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "RebootToFastbootD: WriteRecoveryMessage failed: %r\n",
            Status));
    return Status;
  }
  gST->ConOut->ClearScreen (gST->ConOut);
  RebootDevice (NORMAL_MODE);
  return EFI_SUCCESS;
}

EFI_STATUS
RebootToAndroid (VOID)
{
  EFI_STATUS Status = RequestPostAblOneShotAction (POST_ABL_ONESHOT_ANDROID);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "RebootToAndroid: failed to write misc flag: %r\n",
            Status));
    return Status;
  }
  gST->ConOut->ClearScreen (gST->ConOut);
  RebootDevice (NORMAL_MODE);
  return EFI_SUCCESS;
}

EFI_STATUS
RebootToEsp (VOID)
{
  EFI_STATUS Status = RequestPostAblOneShotAction (POST_ABL_ONESHOT_ESP);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "RebootToEsp: failed to write misc flag: %r\n",
            Status));
    return Status;
  }
  gST->ConOut->ClearScreen (gST->ConOut);
  RebootDevice (NORMAL_MODE);
  return EFI_SUCCESS;
}
