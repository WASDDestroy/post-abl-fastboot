// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
#include <assert.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <Library/PcdLib.h>
#undef SIM_PCD_PcdPablBatteryFallbackMv
#define SIM_PCD_PcdPablBatteryFallbackMv 3500U
#include "YupeiAdc.c"

static EFI_STATUS readStatus, locateStatus, channelStatus;
static YUPEI_ADC_RESULT sample = {1, 4367, 0, 4367234, 18200};
static unsigned reads, indexVBatt = 10;
EFI_GUID gChargerExProtocolGuid;
void SimDebugPrint(UINTN level, const CHAR8 *format, ...) {}
UINTN AsciiSPrint(CHAR8 *buf, UINTN n, const CHAR8 *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  int size = vsnprintf(buf, n, fmt, args);
  va_end(args);
  return size;
}
static EFI_STATUS EFIAPI channel(const CHAR8 *name, UINT32 n, YUPEI_ADC_CHANNEL *c) {
  assert(!strcmp(name, "VBATT") && n == 6);
  c->Channel = indexVBatt;
  return channelStatus;
}
static EFI_STATUS EFIAPI read_adc(YUPEI_ADC_CHANNEL *c, YUPEI_ADC_RESULT *r) {
  assert(c->Channel == 10);
  reads++;
  *r = sample;
  return readStatus;
}
static YUPEI_ADC_PROTOCOL adc = {0x10004, channel, read_adc};
static EFI_STATUS EFIAPI locate(EFI_GUID *id, VOID *unused, VOID **out) {
  if (id != &mAdcGuid) return EFI_NOT_FOUND;
  *out = &adc;
  return locateStatus;
}
static EFI_BOOT_SERVICES services = {.LocateProtocol = locate};
EFI_BOOT_SERVICES *gBS = &services;
int main(void) {
  assert(YupeiReadAdcMv() == 4367);
  sample.Microvolts = 4217999;
  sample.Physical = 4218;
  assert(YupeiReadAdcMv() == 4217 && reads == 2);
  sample.Physical = 4300; assert(!YupeiReadAdcMv());
  sample.Physical = 4218;
  indexVBatt = 7; assert(!YupeiReadAdcMv());
  indexVBatt = 10;
  sample.Status = 2; assert(!YupeiReadAdcMv());
  sample.Status = 1;
  sample.Physical = 3500; sample.Microvolts = 3500000; assert(!YupeiReadAdcMv());
  sample.Microvolts = 4000; assert(!YupeiReadAdcMv());
  sample.Microvolts = 5001000; assert(!YupeiReadAdcMv());
  sample.Physical = 4321; sample.Microvolts = 4321000;
  sample.Code = 0xffff; assert(!YupeiReadAdcMv());
  sample.Code = 0; assert(!YupeiReadAdcMv());
  sample.Code = 17000; readStatus = EFI_DEVICE_ERROR; assert(!YupeiReadAdcMv());
  unsigned before = reads;
  readStatus = EFI_SUCCESS; channelStatus = EFI_NOT_FOUND; assert(!YupeiReadAdcMv());
  channelStatus = EFI_SUCCESS; adc.Revision = 0; assert(!YupeiReadAdcMv());
  adc.Revision = 0x10004; locateStatus = EFI_NOT_FOUND; assert(!YupeiReadAdcMv());
  assert(reads == before);
  puts("PASS VBATT protocol, fresh reads and invalid samples");
}
