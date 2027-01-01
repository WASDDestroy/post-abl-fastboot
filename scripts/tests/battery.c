/* SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
 * Host fixture. Only battery functions and the pre-dispatch check are included.
 */
#include <assert.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <Library/PcdLib.h>
#undef SIM_PCD_PcdPablBatteryFallbackMv
#define SIM_PCD_PcdPablBatteryFallbackMv TEST_FALLBACK_MV
#define SimGetPcdBool_EnableBatteryVoltageCheck() TRUE
#include "PablBatteryCheck.h"

#define EFI_PROTOCOL_ERROR ENCODE_ERROR(24)
#define DEBUG(x) ((void)0)
#define BATT_MIN_VOLT 3200U /* legacy-only fixture value */
#define BGR_YELLOW 1
#define BGR_RED 2
#define BGR_GREEN 3
#define BGR_WHITE 4
#define PablStr(x) #x
#define AsciiStrnCmp strncmp
#define AsciiStrLen strlen
/* Capture the selected translation key and numbers, without rendering fonts. */
static UINT32 displayedMv, displayedThreshold;
static void AsciiSPrint(CHAR8 *buf, UINTN size, const CHAR8 *format, ...) {
  va_list args;
  va_start(args, format);
  displayedMv = displayedThreshold = 0;
  const char *key = format;
  if (!strcmp(format, "%a")) {
    key = va_arg(args, char *);
  } else if (!strcmp(format, "STR_BATT_MV_FMT") || !strcmp(format, "STR_BATT_BOOT_MV_FMT")) {
    displayedMv = va_arg(args, UINT32);
  } else if (!strcmp(format, "STR_BATT_FLASH_FMT")) {
    displayedMv = va_arg(args, UINT32);
    displayedThreshold = va_arg(args, UINT32);
    key = va_arg(args, char *);
  }
  snprintf(buf, size, "%s", key);
  va_end(args);
}
#define FastbootFail(msg) (rejected = TRUE)

static EFI_STATUS locateStatus, presenceStatus, queryStatus;
static BOOLEAN present = TRUE, nullInterface, rejected;
static EFI_CHARGER_EX_FLASH_INFO sample = {TRUE,4100,3200};
static unsigned calls, fallbackReads, cases;
static BOOLEAN omitPresence, omitThreshold;
EFI_GUID gChargerExProtocolGuid;

static EFI_STATUS presence(BOOLEAN *out) {
  if (!omitPresence) *out = present;
  return presenceStatus;
}
static EFI_STATUS query(EFI_CHARGER_EX_POWER_TYPE type, VOID *out) {
  assert(type == EFI_CHARGER_EX_POWER_FLASH_BATTERY_VOLTAGE_TYPE);
  ++calls;
  EFI_CHARGER_EX_FLASH_INFO *info = out;
  info->bCanFlash = sample.bCanFlash;
  info->BattCurrVoltage = sample.BattCurrVoltage;
  if (!omitThreshold) info->BattRequiredVoltage = sample.BattRequiredVoltage;
  return queryStatus;
}
static UINT32 directMv = TEST_FALLBACK_MV ? 3500 : 4100;
static EFI_STATUS getMv(UINT32 *out) {
  ++fallbackReads;
  *out = directMv;
  return EFI_SUCCESS;
}
static EFI_CHARGER_EX_PROTOCOL proto = {0x10004, NULL, presence, getMv, NULL, query};
static EFI_STATUS locate(EFI_GUID *guid, VOID *unused, VOID **out) {
  assert(guid == &gChargerExProtocolGuid);
  *out = nullInterface ? NULL : &proto;
  return locateStatus;
}
static EFI_BOOT_SERVICES services = {.LocateProtocol=locate};
EFI_BOOT_SERVICES *gBS = &services;

#ifdef YUPEI_VADC
static UINT32 bootMv, gaugeMv;
static UINT32 adcMv;
UINT32 YupeiReadAdcMv(void) { return adcMv; }
UINT32 YupeiBootMv(void) { return bootMv; }
UINT32 YupeiDisplayMv(BOOLEAN init, const CHAR8 **source) {
  assert(!init);
  *source = "exfg";
  return gaugeMv;
}
#define AsciiStrCatS(buf, size, text) strncat(buf, text, (size) - strlen(buf) - 1)
#endif

#include "battery_functions.inc"

static void check(UINT32 expectedColor, BOOLEAN expectedLow, BOOLEAN expectedAllow, UINT32 expectedMv) {
  UINT32 color = 0, mv = 9876;
  BOOLEAN low = !expectedLow;
  CHAR8 msg[160] = "stale";
  unsigned before = calls;
  PablUiFormatBatteryInfo(msg, sizeof(msg), &color, &low);
  assert(color == expectedColor && low == expectedLow);
  assert(TargetBatterySocOk(&mv) == expectedAllow);
  assert(mv == expectedMv);
  if (TEST_FALLBACK_MV) {
    const char *key = !expectedMv ? "STR_BATT_UNAVAIL" :
        expectedAllow ? "STR_BATT_OK" : expectedLow ? "STR_BATT_LOW_WARN" : "STR_OEM_VAL_UNAVAIL";
    assert(!strcmp(msg, key));
    assert(displayedMv == expectedMv);
    assert(displayedThreshold == (expectedMv ? sample.BattRequiredVoltage : 0));
    assert(calls - before <= 2);
    if (expectedMv) assert(calls - before == 2);
  }
  ++cases;
}

#define UNKNOWN() check(BGR_YELLOW,FALSE,FALSE,0)
int main(void) {
  check(BGR_GREEN,FALSE,TRUE,4100);
  assert(!TargetBatterySocOk(NULL));
  locateStatus = EFI_NOT_FOUND;
  if (!TEST_FALLBACK_MV) {
    check(BGR_YELLOW,FALSE,TRUE,0);
    locateStatus = EFI_SUCCESS;
    queryStatus = EFI_DEVICE_ERROR;
    check(BGR_WHITE,FALSE,TRUE,0);
    assert(fallbackReads == 1);
    puts("PASS default profile control cases");
    return 0;
  }
  UNKNOWN();
  rejected = FALSE;
  CheckBeforeDispatch("erase:mock");
  assert(rejected);
  locateStatus = EFI_DEVICE_ERROR; UNKNOWN();
  locateStatus = EFI_SUCCESS;
  nullInterface = TRUE; UNKNOWN();
  nullInterface = FALSE;
  proto.Revision = CHARGER_EX_REVISION - 1; UNKNOWN();
  proto.Revision = 0x10004;
  proto.IsPowerOk = NULL; UNKNOWN();
  proto.IsPowerOk = query;
  proto.GetBatteryPresence = NULL; UNKNOWN();
  proto.GetBatteryPresence = presence;
  present = FALSE; UNKNOWN();
  present = TRUE;
  presenceStatus = EFI_DEVICE_ERROR; UNKNOWN();
  presenceStatus = EFI_SUCCESS;
  assert(calls == 2);
  locateStatus = ENCODE_WARNING(1); UNKNOWN();
  locateStatus = EFI_SUCCESS;
  presenceStatus = ENCODE_WARNING(1); UNKNOWN();
  presenceStatus = EFI_SUCCESS;
  omitPresence = TRUE; UNKNOWN();
  omitPresence = FALSE;
  present = 2; UNKNOWN();
  present = TRUE;
  assert(calls == 2);
  proto.Revision = CHARGER_EX_REVISION;
  check(BGR_GREEN,FALSE,TRUE,4100);
  omitThreshold = TRUE; UNKNOWN();
  omitThreshold = FALSE;
  sample.bCanFlash = 2;
  check(BGR_RED,FALSE,FALSE,4100);
  sample.bCanFlash = TRUE;
  queryStatus = EFI_UNSUPPORTED; UNKNOWN();
  queryStatus = ENCODE_ERROR(18); UNKNOWN();
  queryStatus = EFI_DEVICE_ERROR; UNKNOWN();
  queryStatus = ENCODE_WARNING(1); UNKNOWN();
  queryStatus = EFI_SUCCESS;
  sample.BattCurrVoltage = 0; UNKNOWN();
  sample.BattCurrVoltage = 999; UNKNOWN();
  sample.BattCurrVoltage = 1000;
  check(BGR_RED,TRUE,FALSE,1000);
  sample.BattCurrVoltage = 4100000; UNKNOWN();
  sample.BattCurrVoltage = 5001; UNKNOWN();
  sample.BattCurrVoltage = 0xffffffffU; UNKNOWN();
  sample.BattCurrVoltage = 3500; UNKNOWN();
  EFI_CHARGER_EX_FLASH_INFO info = {TRUE, 4100, 3200};
  assert(PablCheckBattery(&info) == PablBatteryUnverified);
  assert(!info.bCanFlash && !info.BattCurrVoltage && !info.BattRequiredVoltage);
  sample.bCanFlash = FALSE; UNKNOWN();
  sample.BattCurrVoltage = 4100;
  check(BGR_RED,FALSE,FALSE,4100);
  sample.bCanFlash = TRUE;
  sample.BattRequiredVoltage = 0; UNKNOWN();
  sample.BattRequiredVoltage = 999; UNKNOWN();
  sample.BattRequiredVoltage = 5001; UNKNOWN();
  sample.BattRequiredVoltage = 0xffffffffU; UNKNOWN();
  sample.BattRequiredVoltage = 1000;
  check(BGR_GREEN,FALSE,TRUE,4100);
  sample.BattRequiredVoltage = 5000;
  sample.BattCurrVoltage = 5000;
  check(BGR_GREEN,FALSE,TRUE,5000);
  sample.BattRequiredVoltage = 3200;
  sample.BattCurrVoltage = 3000;
  check(BGR_RED,TRUE,FALSE,3000);
  sample.BattCurrVoltage = 3200;
  check(BGR_GREEN,FALSE,TRUE,3200);
  sample.bCanFlash = FALSE;
  check(BGR_RED,FALSE,FALSE,3200);
  sample.bCanFlash = TRUE;
  sample.BattCurrVoltage = 4100;
  check(BGR_GREEN,FALSE,TRUE,4100);
  rejected = FALSE;
  CheckBeforeDispatch("flash:mock");
  assert(!rejected);
  CheckBeforeDispatch("getvar:partition-type:mock");
  queryStatus = EFI_DEVICE_ERROR;
  CheckBeforeDispatch("flash:mock");
  assert(rejected);
  /* A later query must not reuse a prior UI result. */
  CHAR8 msg[160];
  UINT32 color, mv = 4100;
  queryStatus = EFI_SUCCESS;
  PablUiFormatBatteryInfo(msg, sizeof(msg), &color, NULL);
  assert(color == BGR_GREEN && !strcmp(msg, "STR_BATT_OK"));
  queryStatus = EFI_DEVICE_ERROR;
  assert(!TargetBatterySocOk(&mv) && mv == 0);
  PablUiFormatBatteryInfo(msg, sizeof(msg), &color, NULL);
  assert(color == BGR_YELLOW && !strcmp(msg, "STR_BATT_UNAVAIL"));
  assert(!displayedMv && !displayedThreshold && fallbackReads);
  directMv = 4030;
  PablUiFormatBatteryInfo(msg, sizeof(msg), &color, NULL);
  assert(color == BGR_YELLOW && !strcmp(msg, "STR_BATT_MV_FMT"));
  assert(displayedMv == directMv && !displayedThreshold);
  assert(!TargetBatterySocOk(&mv) && mv == 0);
  directMv = 4030000; UNKNOWN();
  proto.GetBatteryVoltage = NULL; UNKNOWN();
#ifdef YUPEI_VADC
  bootMv = 4217;
  PablUiFormatBatteryInfo(msg, sizeof(msg), &color, NULL);
  assert(color == BGR_YELLOW && !strcmp(msg, "STR_BATT_BOOT_MV_FMT"));
  assert(displayedMv == bootMv && !TargetBatterySocOk(&mv) && mv == 0);
  gaugeMv = 4166;
  PablUiFormatBatteryInfo(msg, sizeof(msg), &color, NULL);
  assert(displayedMv == gaugeMv && !strcmp(msg, "STR_BATT_MV_FMT  exfg"));
  adcMv = 4190;
  PablUiFormatBatteryInfo(msg, sizeof(msg), &color, NULL);
  assert(displayedMv == adcMv && !strcmp(msg, "STR_BATT_MV_FMT  vadc"));
  assert(!TargetBatterySocOk(&mv) && mv == 0);
  queryStatus = EFI_SUCCESS;
  sample.BattCurrVoltage = 3000;
  check(BGR_RED,TRUE,FALSE,3000);
  puts("PASS boot display, live priority and independent low battery denial");
  sample.BattCurrVoltage = 3500;
  BOOLEAN used = FALSE;
  assert(PablCheckBatteryWithSource(&info, &used) == PablBatteryOk && used);
  check(BGR_GREEN,FALSE,TRUE,4190);
  adcMv = 3199;
  check(BGR_RED,TRUE,FALSE,3199);
  adcMv = 3200;
  check(BGR_GREEN,FALSE,TRUE,3200);
  sample.bCanFlash = FALSE;
  check(BGR_RED,FALSE,FALSE,3200);
  sample.bCanFlash = TRUE;
  adcMv = 4360;
  present = FALSE; assert(!TargetBatterySocOk(&mv) && !mv);
  present = TRUE;
  omitThreshold = TRUE; assert(!TargetBatterySocOk(&mv) && !mv);
  omitThreshold = FALSE;
  queryStatus = EFI_DEVICE_ERROR; assert(!TargetBatterySocOk(&mv) && !mv);
  queryStatus = EFI_SUCCESS;
  rejected = FALSE;
  CheckBeforeDispatch("flash:mock");
  assert(!rejected);
  /* A second transfer starts with the host partition-type query. */
  CheckBeforeDispatch("getvar:partition-type:mock");
  adcMv = 0;
  CheckBeforeDispatch("flash:mock");
  assert(rejected);
  adcMv = 3500; assert(!TargetBatterySocOk(&mv) && !mv);
  adcMv = 4300000; assert(!TargetBatterySocOk(&mv) && !mv);
  puts("PASS fresh VBATT, failed conversion, threshold, presence and veto");
#endif
  printf("PASS %u strict battery cases and mock pre-dispatch checks\n",cases);
  return 0;
}
