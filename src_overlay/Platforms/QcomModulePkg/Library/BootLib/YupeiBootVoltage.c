// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
#ifdef YUPEI_VADC
#include <Library/YupeiVoltage.h>
#include <Library/DebugLib.h>
#include <Library/PcdLib.h>

// The .12 XBL memory map reserves UEFI_Log at 0x81ce4000 (64 KiB).
// Only inspect the current RAM log, never an older rotated logfs file.
// Use byte accesses and bounded lines: the buffer is not a C string.
STATIC UINT32 mBootMv;

STATIC BOOLEAN
TakeText (CONST CHAR8 **Cursor, CONST CHAR8 *Text)
{
  CONST CHAR8 *P = *Cursor;
  while (*Text != 0) {
    if (*P++ != *Text++) {
      return FALSE;
    }
  }
  *Cursor = P;
  return TRUE;
}

STATIC BOOLEAN
TakeNumber (CONST CHAR8 **Cursor, BOOLEAN Signed, UINT32 *Number)
{
  CONST CHAR8 *P = *Cursor;
  UINT32 Value = 0;
  if (Signed && *P == '-') {
    ++P;
  }
  if (*P < '0' || *P > '9') {
    return FALSE;
  }
  while (*P >= '0' && *P <= '9') {
    UINT32 Digit = *P++ - '0';
    if (Value > (0xFFFFFFFFU - Digit) / 10U) {
      return FALSE;
    }
    Value = Value * 10U + Digit;
  }
  *Number = Value;
  *Cursor = P;
  return TRUE;
}

STATIC UINT32
ParseXblVoltage (CONST volatile UINT8 *Log, UINTN Size)
{
  CHAR8 Line[160];
  UINTN I, Used = 0;
  BOOLEAN Header = FALSE;
  UINT32 Mv = 0;
  for (I = 0; I < Size; ++I) {
    UINT8 Ch = Log[I];
    CONST CHAR8 *P = Line;
    UINT32 Value;
    if (Ch == 0) {
      break;
    }
    if (Ch != '\n') {
      if (Used < sizeof (Line)) {
        Line[Used++] = (CHAR8)Ch;
      }
      continue;
    }
    if (Used == sizeof (Line)) {
      if (!Header) {
        return 0;
      }
      Used = 0;
      continue;
    }
    if (Used && Line[Used - 1] == '\r') {
      --Used;
    }
    Line[Used] = 0;
    Used = 0;
    if (!Header) {
      if (!TakeText (&P, "Format: Log Type - Time(microsec) - Message - Optional Info") || *P) {
        return 0;
      }
      Header = TRUE;
      continue;
    }
    if (TakeText (&P, "UEFI Start ")) {
      return Mv;
    }
    if (!TakeText (&P, "B - ")) {
      continue;
    }
    while (*P == ' ') {
      ++P;
    }
    if (!TakeNumber (&P, FALSE, &Value) || !TakeText (&P, " - PM: VBAT: ")) {
      continue;
    }
    if (Mv || !TakeNumber (&P, FALSE, &Mv) || Mv < 1000U || Mv > 5000U ||
        Mv == FixedPcdGet32 (PcdPablBatteryFallbackMv) ||
        !TakeText (&P, "mV IBAT: ") || !TakeNumber (&P, TRUE, &Value) ||
        !TakeText (&P, "mA T: ") || !TakeNumber (&P, TRUE, &Value) ||
        !TakeText (&P, "C") || *P) {
      return 0;
    }
  }
  return 0;
}

VOID
YupeiCaptureBootVoltage (VOID)
{
  mBootMv = ParseXblVoltage ((CONST volatile UINT8 *)(UINTN)0x81CE4000U, 0x10000U);
  DEBUG ((EFI_D_WARN, "YP: XBL boot sample=%u mV (0=unavailable, display only)\n", mBootMv));
}

UINT32
YupeiBootMv (VOID)
{
  return mBootMv;
}
#endif
