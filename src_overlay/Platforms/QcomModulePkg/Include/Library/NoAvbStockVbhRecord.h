/* Copyright (c) 2026 PABL-FB contributors. SPDX-License-Identifier: BSD-3-Clause */
#ifndef __NO_AVB_STOCK_VBH_RECORD_H__
#define __NO_AVB_STOCK_VBH_RECORD_H__

#ifdef PABL_HOST_BUILD
#include <stdint.h>
#include <stddef.h>
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef char CHAR8;
#define CONST const
#define VOID void
#else
#include <Uefi.h>
#endif

#define PABL_NO_AVB_VBH_RECORD_MAGIC       0x31485650U /* "PVH1" in little-endian memory */
#define PABL_NO_AVB_VBH_RECORD_VERSION     1U
#define PABL_NO_AVB_VBH_FLAG_VALID         0x0001U
#define PABL_NO_AVB_VBH_MAX_SLICES         8U
#define PABL_NO_AVB_VBH_SLICE_NAME_LEN     24U
#define PABL_NO_AVB_VBH_MISC_OFFSET        0x3000ULL
#define PABL_NO_AVB_VBH_MISC_BLOCK_SIZE    4096U
#define PABL_NO_AVB_VBH_MAX_SIZE           (4U * 1024U * 1024U)
#define PABL_NO_AVB_VBH_MAX_UNIX_TIME      4102444800ULL /* 2100-01-01 */

#pragma pack(1)
typedef struct {
  UINT32 Magic;
  UINT16 Version;
  UINT16 Flags;
  UINT8  TargetSlot;
  UINT8  Reserved0[3];
  UINT32 OsVersion;
  UINT32 SecurityPatch;
  UINT32 SliceCount;
  UINT32 VbhSize;
  UINT64 CapturedUnixTime;
  UINT8  VbhDigest[32];
  UINT8  RootDigest[32];
  UINT32 SliceSizes[PABL_NO_AVB_VBH_MAX_SLICES];
  CHAR8  SliceNames[PABL_NO_AVB_VBH_MAX_SLICES][PABL_NO_AVB_VBH_SLICE_NAME_LEN];
  UINT32 Crc32;
} PABL_NO_AVB_VBH_RECORD;
#pragma pack()

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(PABL_NO_AVB_VBH_RECORD) == 328, "VBH record size mismatch");
_Static_assert(__builtin_offsetof(PABL_NO_AVB_VBH_RECORD, Crc32) == 324, "VBH record CRC offset mismatch");
#endif

/* Record state returned by the firmware misc reader. */
#define PABL_NO_AVB_VBH_STATE_EMPTY  0
#define PABL_NO_AVB_VBH_STATE_VALID  1

UINT32 PablNoAvbVbhCrc32 (UINT32 Initial, CONST VOID *Data, UINTN Size);
VOID PablNoAvbVbhSealRecord (PABL_NO_AVB_VBH_RECORD *Record);
CONST CHAR8 *PablNoAvbVbhValidateRecord (CONST PABL_NO_AVB_VBH_RECORD *Record);
CONST CHAR8 *PablNoAvbVbhSlotName (UINT8 TargetSlot);
#endif
