#ifndef _SIM_PCD_LIB_H_
#define _SIM_PCD_LIB_H_

#include <Uefi.h>

UINT32 SimGetPcd32_PcdPablTopSafeAreaPx (VOID);

#define SIM_PCD_PcdMipiFrameBufferWidth     4096U
#define SIM_PCD_PcdMipiFrameBufferHeight    4096U
#define SIM_PCD_PcdMipiFrameBufferPixelBpp  32U
#define SIM_PCD_PcdPablBatteryFallbackMv    0U
#define SIM_PCD_PcdPablDefaultUiProfile     2U
#define SIM_PCD_PcdPablUiProfileMask        0x00000003U
#define SIM_PCD_PcdPablTopSafeAreaPx        SimGetPcd32_PcdPablTopSafeAreaPx()

#define FixedPcdGet8(Token)  ((UINT8)(SIM_PCD_##Token))
#define FixedPcdGet32(Token) SIM_PCD_##Token

CONST VOID *SimGetPcdPtr_PcdSmbiosSystemModel (VOID);
CONST VOID *SimGetPcdPtr_PcdABLProduct (VOID);
CONST VOID *SimGetPcdPtr_PcdPablSuperRequiredPartitions (VOID);
CONST VOID *SimGetPcdPtr_PcdPablDeclinedRestoreTargets (VOID);

BOOLEAN SimGetPcdBool_PcdOemLenovoHasOemOwnInfo (VOID);
BOOLEAN SimGetPcdBool_PcdOemLenovoHasRpmbRegion (VOID);
BOOLEAN SimGetPcdBool_PcdOemLenovoHasBoardIdDxe (VOID);
BOOLEAN SimGetPcdBool_PcdOemLenovoHasBlUnlockSn (VOID);
BOOLEAN SimGetPcdBool_PcdOemReportWifiOnlyNoImei (VOID);
BOOLEAN SimGetPcdBool_PcdBootHwWdogGuard (VOID);
BOOLEAN SimGetPcdBool_PcdPablNoAvbSupported (VOID);

#define FixedPcdGetPtr(Token)  SimGetPcdPtr_##Token()
#define FixedPcdGetBool(Token) SimGetPcdBool_##Token()

#endif /* _SIM_PCD_LIB_H_ */
