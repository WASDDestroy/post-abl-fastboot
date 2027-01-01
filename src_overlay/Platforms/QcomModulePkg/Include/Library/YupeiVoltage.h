// SPDX-License-Identifier: LicenseRef-PABL-FB-NonCommercial
#pragma once
#include <Uefi.h>

// Display telemetry only. Never use this result for erase/flash admission.
UINT32 YupeiDisplayMv (IN BOOLEAN Init, OUT CONST CHAR8 **Source);

// Startup sample only. Zero means no complete, credible XBL record.
VOID YupeiCaptureBootVoltage (VOID);
UINT32 YupeiBootMv (VOID);
// Fresh single-cell VBATT conversion. Zero on error, no cached samples.
UINT32 YupeiReadAdcMv (VOID);
BOOLEAN YupeiQueryPower (OUT UINT32 *Mv, OUT CONST CHAR8 **Source);
VOID YupeiPowerSnapshot (VOID);
CONST CHAR8 *YupeiAdcReport (VOID);
CONST CHAR8 *YupeiChargeReport (VOID);
