// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
#ifdef YUPEI_VADC
#include <Library/YupeiVoltage.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/PrintLib.h>
#include <Library/DebugLib.h>
#include "PablBatteryCheck.h"

// OS4.0.12.0 PmicDxe ADC protocol. Same VBATT label and microvolt
// conversion used by the stock single-cell pm_chg_get_vbatt_ex.
typedef struct {
  UINT32 Device;
  UINT32 Channel;
} YUPEI_ADC_CHANNEL;

typedef struct {
  UINT32 Status;
  INT32 Physical;
  UINT32 Percent;
  UINT32 Microvolts;
  UINT32 Code;
} YUPEI_ADC_RESULT;

typedef struct {
  UINT64 Revision;
  EFI_STATUS (EFIAPI *GetChannel) (CONST CHAR8 *, UINT32, YUPEI_ADC_CHANNEL *);
  EFI_STATUS (EFIAPI *Read) (YUPEI_ADC_CHANNEL *, YUPEI_ADC_RESULT *);
} YUPEI_ADC_PROTOCOL;

STATIC EFI_GUID mAdcGuid = {0x61740cc4,0x916f,0x4471,{0xb0,0xdc,0x00,0xc6,0xf4,0x3a,0x7f,0xc6}};
STATIC CHAR8 mAdcReport[60] = "not-sampled";
STATIC CHAR8 mChargeReport[60] = "not-sampled";

CONST CHAR8 *YupeiAdcReport (VOID) { return mAdcReport; }
CONST CHAR8 *YupeiChargeReport (VOID) { return mChargeReport; }

UINT32
YupeiReadAdcMv (VOID)
{
  YUPEI_ADC_PROTOCOL *Adc = NULL;
  YUPEI_ADC_CHANNEL Channel = {0};
  YUPEI_ADC_RESULT Result = {0};
  EFI_STATUS Status;
  UINT32 Mv;

  Status = gBS->LocateProtocol (&mAdcGuid, NULL, (VOID **)&Adc);
  if (Status != EFI_SUCCESS || !Adc || Adc->Revision != 0x10004 ||
      !Adc->GetChannel || !Adc->Read) {
    AsciiSPrint (mAdcReport, sizeof (mAdcReport), "protocol-%x", (UINT32)Status);
    return 0;
  }
  Status = Adc->GetChannel ("VBATT", sizeof ("VBATT"), &Channel);
  if (Status != EFI_SUCCESS || Channel.Device != 0 || Channel.Channel != 10) {
    AsciiSPrint (mAdcReport, sizeof (mAdcReport), "channel-%x", (UINT32)Status);
    return 0;
  }
  Status = Adc->Read (&Channel, &Result);
  AsciiSPrint (mAdcReport, sizeof (mAdcReport), "%u.%u-r%x-s%u-p%d-uv%u-c%u",
               Channel.Device, Channel.Channel, (UINT32)Status, Result.Status,
               Result.Physical, Result.Microvolts, Result.Code);
  Mv = Result.Microvolts / 1000U;
  if (Status != EFI_SUCCESS || Result.Status != 1 || !PablBatteryMvInRange (Mv) ||
      Mv == FixedPcdGet32 (PcdPablBatteryFallbackMv) ||
      Result.Code == 0 || Result.Code >= 0xffff ||
      (Result.Physical != (INT32)Mv && Result.Physical != (INT32)Mv + 1)) {
    return 0;
  }
  return Mv;
}

BOOLEAN
YupeiQueryPower (OUT UINT32 *Mv, OUT CONST CHAR8 **Source)
{
  BOOLEAN UsedAdc;
  EFI_CHARGER_EX_FLASH_INFO Info;
  PABL_BATTERY_RESULT Result = PablCheckBatteryWithSource (&Info, &UsedAdc);
  *Mv = Info.BattCurrVoltage;
  *Source = UsedAdc ? "vadc" : "chargerex";
  return Result == PablBatteryOk;
}

VOID
YupeiPowerSnapshot (VOID)
{
  EFI_CHARGER_EX_PROTOCOL *Charger = NULL;
  EFI_CHARGER_EX_FLASH_INFO Info = {0};
  BOOLEAN Present = FALSE;
  UINT32 Direct = 0;
  EFI_STATUS P = EFI_NOT_FOUND, V = EFI_NOT_FOUND, F = EFI_NOT_FOUND;
  EFI_STATUS S = gBS->LocateProtocol (&gChargerExProtocolGuid, NULL, (VOID **)&Charger);
  if (S == EFI_SUCCESS && Charger && Charger->Revision >= CHARGER_EX_REVISION) {
    if (Charger->GetBatteryPresence) P = Charger->GetBatteryPresence (&Present);
    if (Charger->GetBatteryVoltage) V = Charger->GetBatteryVoltage (&Direct);
    if (Charger->IsPowerOk) F = Charger->IsPowerOk (
        EFI_CHARGER_EX_POWER_FLASH_BATTERY_VOLTAGE_TYPE, &Info);
  }
  AsciiSPrint (mChargeReport, sizeof (mChargeReport), "l%x-p%x.%u-v%x.%u-f%x.%u.%u.%u",
               (UINT32)S, (UINT32)P, (UINT32)Present, (UINT32)V, Direct, (UINT32)F,
               Info.BattCurrVoltage, Info.BattRequiredVoltage, (UINT32)Info.bCanFlash);
  YupeiReadAdcMv ();
  DEBUG ((EFI_D_WARN, "YP: ADC %a ChargerEx %a\n", mAdcReport, mChargeReport));
}
#endif
