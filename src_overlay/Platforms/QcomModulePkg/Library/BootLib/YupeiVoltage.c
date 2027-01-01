// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
#ifdef YUPEI_VADC
#include <Library/YupeiVoltage.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include "PablBatteryCheck.h"

// OS4.0.12.0 only. See scripts/yupei/vadc_request.S.
// The pinned EXFG opens I2C without setting up the charge pump and rejects
// short transfers. The protocol must not be used with an arbitrary donor.
typedef struct {
  UINT64 Revision;
  EFI_STATUS (EFIAPI *Open) (IN BOOLEAN Usb);
  VOID *Reserved;
  EFI_STATUS (EFIAPI *ReadMv) (OUT UINT32 *Mv);
} YUPEI_GAUGE;

typedef struct {
  UINT64 Revision;
  VOID *Reserved[5];
  EFI_STATUS (EFIAPI *GetBatteryStatus) (IN UINT32 Index, OUT VOID *Data);
} YUPEI_GLINK;

STATIC EFI_GUID mExfg = {0x0a6063f5, 0x8fea, 0x4c48, {0x91,0x43,0x91,0x1c,0x2a,0x8e,0x7e,0xb6}};
STATIC EFI_GUID mI2c = {0xb27ae8b1, 0x3e10, 0x4d07, {0xab,0x5c,0xeb,0x9a,0x6d,0xc6,0xfa,0x8f}};
STATIC EFI_GUID mGlink = {0x7429eb07, 0xf2e3, 0x4a6b, {0xaa,0x96,0xc9,0x09,0xcd,0x95,0x6e,0xf7}};

UINT32
YupeiDisplayMv (IN BOOLEAN Init, OUT CONST CHAR8 **Source)
{
  STATIC BOOLEAN TriedOpen;
  STATIC BOOLEAN Busy;
  STATIC UINT64 LastMs;
  STATIC UINT32 LastMv;
  STATIC CONST CHAR8 *LastSource = "unavailable";
  UINT64 Now = GetTimerCountms ();
  YUPEI_GAUGE *Gauge = NULL;
  YUPEI_GLINK *Link = NULL;
  VOID *Bus = NULL;
  UINT32 Mv = 0;
  UINT32 Data[6] = {0};
  EFI_STATUS Status;
  CONST CHAR8 *Name = "no-exfg";

  if (Busy || (!Init && LastMs && Now >= LastMs && Now - LastMs < 1000)) {
    *Source = LastSource;
    return LastMv;
  }
  Busy = TRUE;
  if (gBS->LocateProtocol (&mExfg, NULL, (VOID **)&Gauge) == EFI_SUCCESS &&
      Gauge != NULL && Gauge->Revision == 1 && Gauge->ReadMv != NULL) {
    Status = Gauge->ReadMv (&Mv);
    // An unopened interface returns EFI_DEVICE_ERROR with the 3600 placeholder.
    // Open only from LinuxLoader entry at application TPL, never a timer callback.
    if (Init && !TriedOpen && Status == EFI_DEVICE_ERROR && Mv == 3600 &&
        Gauge->Open != NULL &&
        gBS->LocateProtocol (&mI2c, NULL, &Bus) == EFI_SUCCESS && Bus != NULL) {
      TriedOpen = TRUE;
      Mv = 0;
      Status = Gauge->Open (TRUE);
      if (Status == EFI_SUCCESS) {
        Status = Gauge->ReadMv (&Mv);
      }
    }
    if (Status == EFI_SUCCESS && PablBatteryMvInRange (Mv) &&
        Mv != FixedPcdGet32 (PcdPablBatteryFallbackMv)) {
      Name = "exfg";
    } else {
      Name = (Status == EFI_SUCCESS) ? "exfg-invalid" : "exfg-error";
      Mv = 0;
    }
  }
  if (!Mv && gBS->LocateProtocol (&mGlink, NULL, (VOID **)&Link) == EFI_SUCCESS &&
      Link != NULL && Link->Revision >= 0x1000b && Link->GetBatteryStatus != NULL &&
      Link->GetBatteryStatus (0, Data) == EFI_SUCCESS &&
      PablBatteryMvInRange (Data[2]) && Data[2] != FixedPcdGet32 (PcdPablBatteryFallbackMv)) {
    Mv = Data[2];
    Name = "pmicglink";
  }
  LastMv = Mv;
  LastSource = Name;
  LastMs = Now;
  Busy = FALSE;
  *Source = Name;
  return Mv;
}
#endif
