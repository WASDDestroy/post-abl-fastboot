// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
#include <assert.h>
#include <string.h>
#include <Library/PcdLib.h>
#undef SIM_PCD_PcdPablBatteryFallbackMv
#define SIM_PCD_PcdPablBatteryFallbackMv 3500U
#include "YupeiVoltage.c"

void SimDebugPrint(UINTN level, const CHAR8 *format, ...) {
  (void)level;
  (void)format;
}

static UINT64 now = 1;
static unsigned opens, reads;
static UINT32 voltage = 4173, linkMv = 3500;
UINT64 GetTimerCountms(VOID) { return now; }
static EFI_STATUS EFIAPI openBus(BOOLEAN usb) {
  assert(usb && !opens);
  opens++;
  return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI readGauge(UINT32 *mv) {
  reads++;
  *mv = opens ? voltage : 3600;
  return opens && voltage ? EFI_SUCCESS : EFI_DEVICE_ERROR;
}
static EFI_STATUS EFIAPI readLink(UINT32 index, VOID *buf) {
  assert(index == 0);
  ((UINT32 *)buf)[2] = linkMv;
  return EFI_SUCCESS;
}
static YUPEI_GAUGE gauge = {1, openBus, NULL, readGauge};
static YUPEI_GLINK linkProtocol = {0x1000b, {0}, readLink};
static EFI_STATUS EFIAPI locate(EFI_GUID *guid, VOID *registration, VOID **out) {
  if (guid == &mExfg) *out = &gauge;
  else if (guid == &mI2c) *out = &mI2c;
  else if (guid == &mGlink) *out = &linkProtocol;
  else return EFI_NOT_FOUND;
  return EFI_SUCCESS;
}
static EFI_BOOT_SERVICES services = {.LocateProtocol=locate};
EFI_BOOT_SERVICES *gBS = &services;
int main(void) {
  const CHAR8 *source;
  assert(!YupeiDisplayMv(FALSE, &source) && !opens);
  assert(YupeiDisplayMv(TRUE, &source) == 4173 && !strcmp(source, "exfg"));
  assert(YupeiDisplayMv(FALSE, &source) == 4173 && reads == 3 && opens == 1);
  now += 1000; voltage = 0;
  assert(!YupeiDisplayMv(FALSE, &source) && !strcmp(source, "exfg-error"));
  now += 1000; voltage = 3500;
  assert(!YupeiDisplayMv(FALSE, &source) && !strcmp(source, "exfg-invalid"));
  now += 1000; voltage = 4173000; linkMv = 4117;
  assert(YupeiDisplayMv(FALSE, &source) == 4117 && !strcmp(source, "pmicglink"));
  now += 1000; gauge.Revision = 2; linkProtocol.Revision = 0;
  assert(!YupeiDisplayMv(FALSE, &source) && opens == 1);
  return 0;
}
