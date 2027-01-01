/*
 * SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
 * Opt-in, single-cell ChargerEx policy shared by the menu and battery check.
 */
#ifndef PABL_BATTERY_CHECK_H
#define PABL_BATTERY_CHECK_H

#include <Library/PcdLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/EFIChargerEx.h>
#ifdef YUPEI_VADC
#include <Library/YupeiVoltage.h>
#endif

typedef enum {
  PablBatteryUnknown,
  PablBatteryUnverified,
  PablBatteryLow,
  PablBatteryDenied,
  PablBatteryOk
} PABL_BATTERY_RESULT;

// Reject missing data, sentinels and wrong units. These are format bounds,
// not a replacement for the threshold returned by the charger.
STATIC BOOLEAN
PablBatteryMvInRange (IN UINT32 Mv)
{
  return Mv >= 1000U && Mv <= 5000U;
}

STATIC inline PABL_BATTERY_RESULT
PablCheckBatteryWithSource (OUT EFI_CHARGER_EX_FLASH_INFO *Info,
                            OUT BOOLEAN *UsedAdc OPTIONAL)
{
  EFI_CHARGER_EX_PROTOCOL *Protocol = NULL;
  EFI_CHARGER_EX_FLASH_INFO Sample = {0};
  BOOLEAN Present = FALSE;
  EFI_STATUS Status;

  *Info = Sample;
  if (UsedAdc) *UsedAdc = FALSE;
  Status = gBS->LocateProtocol (&gChargerExProtocolGuid, NULL, (VOID **)&Protocol);
  if (Status != EFI_SUCCESS || Protocol == NULL ||
      Protocol->Revision < CHARGER_EX_REVISION ||
      Protocol->GetBatteryPresence == NULL || Protocol->IsPowerOk == NULL) {
    return PablBatteryUnknown;
  }

  Status = Protocol->GetBatteryPresence (&Present);
  if (Status != EFI_SUCCESS || Present != TRUE) {
    return PablBatteryUnknown;
  }
  Status = Protocol->IsPowerOk (
      EFI_CHARGER_EX_POWER_FLASH_BATTERY_VOLTAGE_TYPE, &Sample);
  if (Status != EFI_SUCCESS || !PablBatteryMvInRange (Sample.BattCurrVoltage) ||
      !PablBatteryMvInRange (Sample.BattRequiredVoltage)) {
    return PablBatteryUnknown;
  }

  // The .12 charger can report success with a placeholder. Only replace
  // that field with a fresh VBATT conversion. Never replace a charger veto,
  // its threshold, or a real low reading. No cached/display values here.
  if (Sample.BattCurrVoltage == FixedPcdGet32 (PcdPablBatteryFallbackMv)) {
#ifdef YUPEI_VADC
    UINT32 Live = YupeiReadAdcMv ();
    if (!PablBatteryMvInRange (Live) ||
        Live == FixedPcdGet32 (PcdPablBatteryFallbackMv)) {
      return PablBatteryUnverified;
    }
    Sample.BattCurrVoltage = Live;
    if (UsedAdc) *UsedAdc = TRUE;
#else
    return PablBatteryUnverified;
#endif
  }
  *Info = Sample;
  if (Sample.BattCurrVoltage < Sample.BattRequiredVoltage) {
    return PablBatteryLow;
  }
  return Sample.bCanFlash == TRUE ? PablBatteryOk : PablBatteryDenied;
}

STATIC inline PABL_BATTERY_RESULT
PablCheckBattery (OUT EFI_CHARGER_EX_FLASH_INFO *Info)
{
  return PablCheckBatteryWithSource (Info, NULL);
}

#endif
