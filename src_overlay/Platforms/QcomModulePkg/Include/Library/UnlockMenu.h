/* Copyright (c) 2016, The Linux Foundation. All rights reserved.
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

#ifndef _UNLOCKMENU_H_
#define _UNLOCKMENU_H_

#include <Library/DrawUI.h>

typedef struct {
  INTN UnlockType;
  BOOLEAN UnlockValue;
} UNLOCK_INFO;

VOID
ResetDeviceUnlockStatus (INTN Type);
EFI_STATUS
DisplayUnlockMenu (INTN Type, BOOLEAN Value);
EFI_STATUS
DisplayRpmbConfirmMenu (IN DISPLAY_MENU_TYPE MenuType,
                        IN CONST CHAR8 *CurrentRegion OPTIONAL,
                        IN CONST CHAR8 *TargetRegion OPTIONAL);
#define PABL_LICENSE_TERMS_DELAY_MS 10000ULL

EFI_STATUS
DisplayVbModeConfirmMenu (IN DISPLAY_MENU_TYPE MenuType,
                          IN BOOLEAN TargetEnable);
BOOLEAN
GetPendingVbModeConfirmTarget (VOID);
EFI_STATUS
DisplayLicenseTermsMenu (IN BOOLEAN FromFastbootMenu);
EFI_STATUS
RefreshLicenseTermsLanguage (IN OPTION_MENU_INFO *OptionMenuInfo);
VOID
ShowLicenseTermsPersistError (IN OPTION_MENU_INFO *OptionMenuInfo);
VOID
UpdateLicenseTermsCountdown (IN OPTION_MENU_INFO *OptionMenuInfo);
BOOLEAN
IsLicenseTermsDelayElapsed (VOID);
BOOLEAN
IsLicenseTermsLaunchedFromFastboot (VOID);
#endif
