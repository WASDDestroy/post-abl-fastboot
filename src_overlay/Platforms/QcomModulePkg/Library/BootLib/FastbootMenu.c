/*
 * Copyright (c) 2026 PABL-FB Contributors. All rights reserved.
 * SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
 *
 * Thin Fastboot UI coordinator routing between PablUiModel, PablLogReader,
 * active PABL_UI_BACKEND (Console / Minimal / future Fancy), and MenuKeysDetection.
 */

#include "AutoGen.h"

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/BootLinux.h>
#include <Library/Debug.h>
#include <Library/DebugLib.h>
#include <Library/DeviceInfo.h>
#include <Library/DrawUI.h>
#include <Library/FastbootMenu.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/MenuKeysDetection.h>
#include <Library/PablCanvas.h>
#include <Library/PablLogReader.h>
#include <Library/PablUiBackend.h>
#include <Library/PablUiModel.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Uefi.h>

#ifdef YUPEI_VADC
#define FASTBOOT_BATTERY_REFRESH_INTERVAL_MS 5000ULL
#else
#define FASTBOOT_BATTERY_REFRESH_INTERVAL_MS 30000ULL
#endif

STATIC OPTION_MENU_INFO gMenuInfo;

STATIC MENU_MSG_INFO mFastbootMainOptions[PABL_MAX_PAGE_TILES];
STATIC PABL_UI_ITEM  mFastbootMainTiles[PABL_MAX_PAGE_TILES];

STATIC MENU_MSG_INFO mFastbootRebootOptions[PABL_MAX_PAGE_TILES];
STATIC PABL_UI_ITEM  mFastbootRebootTiles[PABL_MAX_PAGE_TILES];

STATIC MENU_MSG_INFO mFastbootRpmbOptions[PABL_MAX_PAGE_TILES];
STATIC PABL_UI_ITEM  mFastbootRpmbTiles[PABL_MAX_PAGE_TILES];

STATIC MENU_MSG_INFO mFastbootDevInfoOptions[2];
STATIC PABL_UI_ITEM  mFastbootDevInfoTiles[2];

STATIC MENU_MSG_INFO mFastbootLogsOptions[2];
STATIC PABL_UI_ITEM  mFastbootLogsTiles[2];

STATIC MENU_MSG_INFO mFastbootSettingsOptions[PABL_MAX_PAGE_TILES];
STATIC PABL_UI_ITEM  mFastbootSettingsTiles[PABL_MAX_PAGE_TILES];

STATIC MENU_MSG_INFO mFastbootDeclinedOptions[PABL_MAX_PAGE_TILES];
STATIC PABL_UI_ITEM  mFastbootDeclinedTiles[PABL_MAX_PAGE_TILES];

STATIC MENU_MSG_INFO mMinimalActionOptions[4];

STATIC FASTBOOT_MENU_PAGE mFastbootMenuPages[FASTBOOT_MENU_PAGE_MAX] = {
  [FASTBOOT_MENU_PAGE_MAIN] = {
    FASTBOOT_MENU_PAGE_MAIN,
    FASTBOOT_MENU_PAGE_MAIN,
    mFastbootMainOptions,
    mFastbootMainTiles,
    0U,
    0U
  },
  [FASTBOOT_MENU_PAGE_REBOOT] = {
    FASTBOOT_MENU_PAGE_REBOOT,
    FASTBOOT_MENU_PAGE_MAIN,
    mFastbootRebootOptions,
    mFastbootRebootTiles,
    0U,
    0U
  },
  [FASTBOOT_MENU_PAGE_RPMB] = {
    FASTBOOT_MENU_PAGE_RPMB,
    FASTBOOT_MENU_PAGE_MAIN,
    mFastbootRpmbOptions,
    mFastbootRpmbTiles,
    0U,
    0U
  },
  [FASTBOOT_MENU_PAGE_DEVINFO] = {
    FASTBOOT_MENU_PAGE_DEVINFO,
    FASTBOOT_MENU_PAGE_MAIN,
    mFastbootDevInfoOptions,
    mFastbootDevInfoTiles,
    0U,
    0U
  },
  [FASTBOOT_MENU_PAGE_LOGS] = {
    FASTBOOT_MENU_PAGE_LOGS,
    FASTBOOT_MENU_PAGE_MAIN,
    mFastbootLogsOptions,
    mFastbootLogsTiles,
    0U,
    0U
  },
  [FASTBOOT_MENU_PAGE_SETTINGS] = {
    FASTBOOT_MENU_PAGE_SETTINGS,
    FASTBOOT_MENU_PAGE_MAIN,
    mFastbootSettingsOptions,
    mFastbootSettingsTiles,
    0U,
    0U
  },
  [FASTBOOT_MENU_PAGE_TERMS_DECLINED] = {
    FASTBOOT_MENU_PAGE_TERMS_DECLINED,
    FASTBOOT_MENU_PAGE_TERMS_DECLINED,
    mFastbootDeclinedOptions,
    mFastbootDeclinedTiles,
    0U,
    0U
  },
};

STATIC FASTBOOT_MENU_PAGE_ID   mActiveFastbootPage = FASTBOOT_MENU_PAGE_MAIN;
STATIC FASTBOOT_MENU_PAGE_ID   mReturnFastbootPage = FASTBOOT_MENU_PAGE_MAIN;
STATIC BOOLEAN                 mFastbootMenuVisible = FALSE;
STATIC CONST PABL_UI_BACKEND  *mActiveBackend = &gPablUiBackendConsole;
STATIC UINT8                   mActiveProfileId = PABL_UI_PROFILE_CONSOLE;
STATIC PABL_UI_FALLBACK_REASON mFallbackReason = PABL_UI_FALLBACK_NONE;

STATIC VOID
RebuildAllPages (VOID)
{
  ZeroMem (mFastbootMainOptions, sizeof (mFastbootMainOptions));
  ZeroMem (mFastbootMainTiles, sizeof (mFastbootMainTiles));
  ZeroMem (mFastbootRebootOptions, sizeof (mFastbootRebootOptions));
  ZeroMem (mFastbootRebootTiles, sizeof (mFastbootRebootTiles));
  ZeroMem (mFastbootRpmbOptions, sizeof (mFastbootRpmbOptions));
  ZeroMem (mFastbootRpmbTiles, sizeof (mFastbootRpmbTiles));
  ZeroMem (mFastbootDevInfoOptions, sizeof (mFastbootDevInfoOptions));
  ZeroMem (mFastbootDevInfoTiles, sizeof (mFastbootDevInfoTiles));
  ZeroMem (mFastbootLogsOptions, sizeof (mFastbootLogsOptions));
  ZeroMem (mFastbootLogsTiles, sizeof (mFastbootLogsTiles));
  ZeroMem (mFastbootSettingsOptions, sizeof (mFastbootSettingsOptions));
  ZeroMem (mFastbootSettingsTiles, sizeof (mFastbootSettingsTiles));
  ZeroMem (mFastbootDeclinedOptions, sizeof (mFastbootDeclinedOptions));
  ZeroMem (mFastbootDeclinedTiles, sizeof (mFastbootDeclinedTiles));

  PablUiInitAllPages (mFastbootMenuPages);
}

STATIC VOID
SelectActiveBackend (VOID)
{
  UINT8                   Profile;
  PABL_UI_FALLBACK_REASON Reason = PABL_UI_FALLBACK_NONE;
  CONST PABL_UI_BACKEND  *NewBackend;
  EFI_STATUS              CanvasStatus;

  if (IsLicenseTermsDeclined ()) {
    Profile = PABL_UI_PROFILE_CONSOLE;
  } else {
    Profile = PablUiResolveActiveProfile (&Reason);
  }

  if (Profile == PABL_UI_PROFILE_MINIMAL) {
    NewBackend = &gPablUiBackendMinimal;
  } else {
    NewBackend = &gPablUiBackendConsole;
  }

  mActiveProfileId = Profile;
  mFallbackReason = Reason;
  PablUiMinimalSetFallbackReason (Reason);

  if (mActiveBackend != NewBackend) {
    if ((mActiveBackend != NULL) && (mActiveBackend->Deinit != NULL)) {
      mActiveBackend->Deinit ();
    }
    mActiveBackend = NewBackend;
  }

  CanvasStatus = (mActiveBackend->Init != NULL)
                     ? mActiveBackend->Init ()
                     : PablCanvasEnsureReady ();
  if (EFI_ERROR (CanvasStatus)) {
    /* Hardware safety fallback: re-enable bare FbCon screen log */
    mFallbackReason = PABL_UI_FALLBACK_NO_CANVAS;
    PablUiMinimalSetFallbackReason (mFallbackReason);
    SetScreenLogTemporarySuppress (FALSE);
    DEBUG ((EFI_D_ERROR,
            "[UI] PablCanvas unavailable (%r); falling back to bare FbCon\n",
            CanvasStatus));
  } else if (mActiveBackend->SuppressFbConInMenu) {
    SetScreenLogTemporarySuppress (TRUE);
  } else {
    SetScreenLogTemporarySuppress (FALSE);
  }
}

STATIC VOID
BindMinimalMenuActions (IN OUT OPTION_MENU_INFO *OptionMenuInfo)
{
  UINT32 Count = PablUiMinimalGetActionCount ();
  UINT32 i;

  ZeroMem (mMinimalActionOptions, sizeof (mMinimalActionOptions));
  for (i = 0U; (i < Count) && (i < ARRAY_SIZE (mMinimalActionOptions)); i++) {
    mMinimalActionOptions[i].Action = PablUiMinimalGetActionId (i);
    OptionMenuInfo->Info.OptionItems[i] = i;
  }
  OptionMenuInfo->Info.MsgInfo = mMinimalActionOptions;
  OptionMenuInfo->Info.OptionNum = Count;
  if (OptionMenuInfo->Info.OptionIndex >= Count) {
    OptionMenuInfo->Info.OptionIndex = 0U;
  }
  OptionMenuInfo->Info.MenuType = DISPLAY_MENU_FASTBOOT;
}

STATIC EFI_STATUS
RenderActiveFastbootPage (
  IN UINT32  SelectedIndex,
  IN BOOLEAN ForceSuperRefresh
  )
{
  CONST FASTBOOT_MENU_PAGE *Page;

  if (mActiveFastbootPage >= FASTBOOT_MENU_PAGE_MAX) {
    return EFI_INVALID_PARAMETER;
  }
  Page = &mFastbootMenuPages[mActiveFastbootPage];

  if ((mActiveBackend == NULL) || (mActiveBackend->RenderPage == NULL)) {
    return EFI_UNSUPPORTED;
  }
  return mActiveBackend->RenderPage (Page, SelectedIndex, ForceSuperRefresh);
}

FASTBOOT_MENU_PAGE_ID
GetFastbootActivePage (VOID)
{
  return mActiveFastbootPage;
}

UINT8
GetFastbootActiveUiProfile (VOID)
{
  return mActiveProfileId;
}

VOID
ScrollFastbootLogView (
  IN INT32   DeltaLines,
  IN BOOLEAN ToTail
  )
{
  if (!mFastbootMenuVisible || (mActiveBackend == NULL) ||
      (mActiveBackend->OnLogScroll == NULL)) {
    return;
  }
  mActiveBackend->OnLogScroll (DeltaLines, ToTail);
}

VOID
ToggleFastbootLogSource (VOID)
{
  if (PablUiConsoleGetLogSource () == PABL_LOG_SRC_LIVE) {
    if (PablLogReaderHasPrevLog ()) {
      PablUiConsoleSetLogSource (PABL_LOG_SRC_PREV);
    }
  } else {
    PablUiConsoleSetLogSource (PABL_LOG_SRC_LIVE);
  }
  if (mFastbootMenuVisible && (mActiveFastbootPage == FASTBOOT_MENU_PAGE_LOGS)) {
    RenderActiveFastbootPage (0U, FALSE);
  }
}

EFI_STATUS
UpdateFastbootOptionItem (
  IN  UINT32  OptionItem,
  OUT UINT32 *pLocation OPTIONAL
  )
{
  if (pLocation != NULL) {
    *pLocation = 0U;
  }
  if ((mActiveBackend != NULL) && (mActiveBackend->OnFocusChange != NULL) &&
      (mActiveFastbootPage < FASTBOOT_MENU_PAGE_MAX)) {
    return mActiveBackend->OnFocusChange (&mFastbootMenuPages[mActiveFastbootPage],
                                          OptionItem);
  }
  return RenderActiveFastbootPage (OptionItem, FALSE);
}

STATIC EFI_STATUS
ApplyFastbootMenuPage (
  IN  OPTION_MENU_INFO     *OptionMenuInfo,
  IN  FASTBOOT_MENU_PAGE_ID PageId,
  IN  UINT32                InitialIndex,
  OUT UINT32               *pLocation OPTIONAL
  )
{
  FASTBOOT_MENU_PAGE *Page;
  UINT32              i;
  UINT32              SelectedIndex;

  if ((OptionMenuInfo == NULL) || (PageId >= FASTBOOT_MENU_PAGE_MAX)) {
    return EFI_INVALID_PARAMETER;
  }

  if ((mActiveProfileId == PABL_UI_PROFILE_MINIMAL) &&
      !IsLicenseTermsDeclined ()) {
    mActiveFastbootPage = FASTBOOT_MENU_PAGE_MAIN;
    SelectedIndex = (InitialIndex < PablUiMinimalGetActionCount ())
                        ? InitialIndex
                        : 0U;
    OptionMenuInfo->Info.OptionIndex = SelectedIndex;
    BindMinimalMenuActions (OptionMenuInfo);
    return RenderActiveFastbootPage (SelectedIndex, FALSE);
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
  for (i = 0U; i < Page->OptionCount; i++) {
    OptionMenuInfo->Info.OptionItems[i] = i;
  }

  return UpdateFastbootOptionItem (SelectedIndex, pLocation);
}

EFI_STATUS
EnterFastbootSubmenu (
  IN OPTION_MENU_INFO     *OptionMenuInfo,
  IN FASTBOOT_MENU_PAGE_ID PageId
  )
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
    ZeroMem (mFastbootRpmbOptions, sizeof (mFastbootRpmbOptions));
    ZeroMem (mFastbootRpmbTiles, sizeof (mFastbootRpmbTiles));
    PablUiInitRpmbPage (&mFastbootMenuPages[FASTBOOT_MENU_PAGE_RPMB]);
  } else if (PageId == FASTBOOT_MENU_PAGE_SETTINGS) {
    ZeroMem (mFastbootSettingsOptions, sizeof (mFastbootSettingsOptions));
    ZeroMem (mFastbootSettingsTiles, sizeof (mFastbootSettingsTiles));
    PablUiInitSettingsPage (&mFastbootMenuPages[FASTBOOT_MENU_PAGE_SETTINGS]);
  } else if (PageId == FASTBOOT_MENU_PAGE_DEVINFO) {
    ZeroMem (mFastbootDevInfoOptions, sizeof (mFastbootDevInfoOptions));
    ZeroMem (mFastbootDevInfoTiles, sizeof (mFastbootDevInfoTiles));
    PablUiInitDevInfoPage (&mFastbootMenuPages[FASTBOOT_MENU_PAGE_DEVINFO]);
  } else if (PageId == FASTBOOT_MENU_PAGE_LOGS) {
    ZeroMem (mFastbootLogsOptions, sizeof (mFastbootLogsOptions));
    ZeroMem (mFastbootLogsTiles, sizeof (mFastbootLogsTiles));
    PablUiInitLogsPage (&mFastbootMenuPages[FASTBOOT_MENU_PAGE_LOGS]);
    PablUiConsoleResetLogScroll ();
  }
  return ApplyFastbootMenuPage (OptionMenuInfo, PageId, 0U, NULL);
}

EFI_STATUS
RefreshFastbootRpmbSubmenu (
  IN OPTION_MENU_INFO *OptionMenuInfo
  )
{
  ZeroMem (mFastbootRpmbOptions, sizeof (mFastbootRpmbOptions));
  ZeroMem (mFastbootRpmbTiles, sizeof (mFastbootRpmbTiles));
  PablUiInitRpmbPage (&mFastbootMenuPages[FASTBOOT_MENU_PAGE_RPMB]);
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
ExitFastbootSubmenu (
  IN OPTION_MENU_INFO *OptionMenuInfo
  )
{
  FASTBOOT_MENU_PAGE_ID ParentId;
  UINT32                SavedIndex;

  if ((OptionMenuInfo == NULL) ||
      (mActiveFastbootPage >= FASTBOOT_MENU_PAGE_MAX)) {
    return EFI_INVALID_PARAMETER;
  }

  ParentId = mFastbootMenuPages[mActiveFastbootPage].ParentPageId;
  if (ParentId >= FASTBOOT_MENU_PAGE_MAX) {
    ParentId = FASTBOOT_MENU_PAGE_MAIN;
  }
  if (ParentId == FASTBOOT_MENU_PAGE_MAIN) {
    ZeroMem (mFastbootMainOptions, sizeof (mFastbootMainOptions));
    ZeroMem (mFastbootMainTiles, sizeof (mFastbootMainTiles));
    PablUiInitMainPage (&mFastbootMenuPages[FASTBOOT_MENU_PAGE_MAIN]);
  }
  SavedIndex = mFastbootMenuPages[ParentId].SavedIndex;
  return ApplyFastbootMenuPage (OptionMenuInfo, ParentId, SavedIndex, NULL);
}

STATIC EFI_STATUS
FastbootMenuShowScreen (
  IN OUT OPTION_MENU_INFO     *OptionMenuInfo,
  IN     FASTBOOT_MENU_PAGE_ID InitialPage,
  IN     UINT32                InitialIndex,
  IN     BOOLEAN               ResetSavedIndices
  )
{
  EFI_STATUS Status;
  UINT32     Location = 0U;
  UINT32     i;

  ZeroMem (&OptionMenuInfo->Info, sizeof (MENU_OPTION_ITEM_INFO));
  SelectActiveBackend ();
  RebuildAllPages ();

  if (IsLicenseTermsDeclined ()) {
    InitialPage = FASTBOOT_MENU_PAGE_TERMS_DECLINED;
  } else if ((InitialPage >= FASTBOOT_MENU_PAGE_MAX) ||
             (InitialPage == FASTBOOT_MENU_PAGE_TERMS_DECLINED)) {
    InitialPage = FASTBOOT_MENU_PAGE_MAIN;
  }

  if (ResetSavedIndices) {
    for (i = 0U; i < FASTBOOT_MENU_PAGE_MAX; i++) {
      mFastbootMenuPages[i].SavedIndex = 0U;
    }
  }

  Status = ApplyFastbootMenuPage (OptionMenuInfo, InitialPage,
                                  InitialIndex, &Location);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  mFastbootMenuVisible = TRUE;
  return EFI_SUCCESS;
}

VOID
RefreshFastbootDeviceInfo (VOID)
{
  UINT64  NowMs;
  BOOLEAN NeedRedraw = FALSE;
  BOOLEAN LogChanged = FALSE;

  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  NowMs = GetTimerCountms ();

  /* Poll live ring log immediately when viewing Minimal UI or Console Logs tab */
  if (mActiveProfileId == PABL_UI_PROFILE_MINIMAL) {
    PablLogReaderRefresh (PABL_LOG_SRC_LIVE, &LogChanged);
    if (LogChanged) {
      NeedRedraw = TRUE;
    }
  } else if ((mActiveFastbootPage == FASTBOOT_MENU_PAGE_LOGS) &&
             PablUiConsoleIsLogTailMode ()) {
    PablLogReaderRefresh (PablUiConsoleGetLogSource (), &LogChanged);
    if (LogChanged) {
      NeedRedraw = TRUE;
    }
  }

  if (PablUiCheckDynamicStateDirty (&gPablUiDirtyState, NowMs,
                                    FASTBOOT_BATTERY_REFRESH_INTERVAL_MS)) {
    NeedRedraw = TRUE;
  }

  if (NeedRedraw) {
    if (mActiveFastbootPage == FASTBOOT_MENU_PAGE_SETTINGS) {
      ZeroMem (mFastbootSettingsOptions, sizeof (mFastbootSettingsOptions));
      ZeroMem (mFastbootSettingsTiles, sizeof (mFastbootSettingsTiles));
      PablUiInitSettingsPage (&mFastbootMenuPages[FASTBOOT_MENU_PAGE_SETTINGS]);
    }
    if ((mActiveBackend != NULL) && (mActiveBackend->OnDataDirty != NULL)) {
      mActiveBackend->OnDataDirty (&mFastbootMenuPages[mActiveFastbootPage],
                                   gMenuInfo.Info.OptionIndex);
    } else {
      RenderActiveFastbootPage (gMenuInfo.Info.OptionIndex, FALSE);
    }
  }

  if ((mActiveBackend != NULL) && (mActiveBackend->Tick != NULL)) {
    mActiveBackend->Tick (NowMs);
  }
}

VOID
RefreshFastbootTrailingBootInfo (VOID)
{
  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  RebuildAllPages ();
  RenderActiveFastbootPage (gMenuInfo.Info.OptionIndex, FALSE);
}

VOID
RefreshFastbootRegionInfo (VOID)
{
  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  if ((mActiveFastbootPage == FASTBOOT_MENU_PAGE_DEVINFO) ||
      (mActiveProfileId == PABL_UI_PROFILE_MINIMAL)) {
    RenderActiveFastbootPage (gMenuInfo.Info.OptionIndex, FALSE);
  }
}

VOID
RefreshFastbootRpmbInfo (VOID)
{
  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  RefreshFastbootRpmbSubmenu (&gMenuInfo);
}

VOID
RefreshFastbootSuperInfo (VOID)
{
  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  if ((mActiveFastbootPage == FASTBOOT_MENU_PAGE_DEVINFO) ||
      (mActiveProfileId == PABL_UI_PROFILE_MINIMAL)) {
    RenderActiveFastbootPage (gMenuInfo.Info.OptionIndex, TRUE);
  }
}

VOID
SuspendFastbootMenuDisplay (VOID)
{
  mFastbootMenuVisible = FALSE;
  if (mActiveFastbootPage < FASTBOOT_MENU_PAGE_MAX) {
    mReturnFastbootPage = mActiveFastbootPage;
    mFastbootMenuPages[mActiveFastbootPage].SavedIndex =
        gMenuInfo.Info.OptionIndex;
  }
}

STATIC VOID
DisplayFastbootMenuInternal (
  IN FASTBOOT_MENU_PAGE_ID InitialPage,
  IN UINT32                InitialIndex,
  IN BOOLEAN               ResetSavedIndices
  )
{
  EFI_STATUS        Status;
  OPTION_MENU_INFO *OptionMenuInfo;

  if (!IsEnableDisplayMenuFlagSupported ()) {
    return;
  }

  OptionMenuInfo = &gMenuInfo;
  DrawMenuInit ();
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

VOID
DisplayFastbootMenu (VOID)
{
  FASTBOOT_MENU_PAGE_ID Page = IsLicenseTermsDeclined ()
                                   ? FASTBOOT_MENU_PAGE_TERMS_DECLINED
                                   : FASTBOOT_MENU_PAGE_MAIN;
  mReturnFastbootPage = Page;
  DisplayFastbootMenuInternal (Page, 0U, TRUE);
}

VOID
ResumeFastbootMenu (VOID)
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

VOID
RefreshFastbootMenuLanguage (VOID)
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

  RebuildAllPages ();
  ApplyFastbootMenuPage (&gMenuInfo, Page, Idx, NULL);
  mFastbootMenuVisible = TRUE;
}

VOID
RefreshFastbootUiProfile (VOID)
{
  FASTBOOT_MENU_PAGE_ID Page;
  UINT32                Idx;

  if (!IsEnableDisplayMenuFlagSupported () ||
      !mFastbootMenuVisible ||
      (gMenuInfo.Info.MenuType != DISPLAY_MENU_FASTBOOT)) {
    return;
  }

  SelectActiveBackend ();
  RebuildAllPages ();

  if (IsLicenseTermsDeclined ()) {
    Page = FASTBOOT_MENU_PAGE_TERMS_DECLINED;
    Idx = 0U;
  } else if (mActiveProfileId == PABL_UI_PROFILE_MINIMAL) {
    Page = FASTBOOT_MENU_PAGE_MAIN;
    Idx = 0U;
  } else {
    Page = mActiveFastbootPage;
    Idx = gMenuInfo.Info.OptionIndex;
  }

  ApplyFastbootMenuPage (&gMenuInfo, Page, Idx, NULL);
  mFastbootMenuVisible = TRUE;
}
