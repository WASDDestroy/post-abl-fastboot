/* Copyright (c) 2026 PABL-FB contributors. SPDX-License-Identifier: BSD-3-Clause */
#ifndef __NO_AVB_STOCK_VBH_RECORD_H__
#define __NO_AVB_STOCK_VBH_RECORD_H__

#ifdef PABL_HOST_BUILD
#include <stdint.h>
#include <stddef.h>
typedef uint8_t UINT8;
typedef uint16_t UINT16;
typedef int32_t INT32;
typedef uint32_t UINT32;
typedef uint64_t UINT64;
typedef size_t UINTN;
typedef char CHAR8;
#define CONST const
#define VOID void
#else
#include <Uefi.h>
#endif

/* Legacy v1 single-slot record ("PVH1") kept for seamless upgrade/read compatibility */
#define PABL_NO_AVB_VBH_RECORD_V1_MAGIC     0x31485650U /* "PVH1" */
#define PABL_NO_AVB_VBH_RECORD_V1_VERSION   1U
#define PABL_NO_AVB_VBH_V1_MAX_SLICES       8U
#define PABL_NO_AVB_VBH_V1_SLICE_NAME_LEN   24U

/* Standard AOSP libavb v2 dual-slot store ("PVH2") at misc+0x3000 */
#define PABL_NO_AVB_VBH_STORE_MAGIC         0x32485650U /* "PVH2" */
#define PABL_NO_AVB_VBH_STORE_VERSION       2U
#define PABL_NO_AVB_VBH_MAX_SLICES          16U
#define PABL_NO_AVB_VBH_SLICE_NAME_LEN      32U
#define PABL_NO_AVB_VBH_MISC_OFFSET         0x3000ULL
#define PABL_NO_AVB_VBH_MISC_BLOCK_SIZE     4096U
#define PABL_NO_AVB_VBH_MAX_SIZE            (4U * 1024U * 1024U)
#define PABL_NO_AVB_VBH_MAX_UNIX_TIME       4102444800ULL /* 2100-01-01 */

/* Per-slot flags */
#define PABL_NO_AVB_VBH_FLAG_VALID          0x0001U
#define PABL_NO_AVB_VBH_FLAG_SHA512         0x0002U /* CmdlineDigest holds 64-byte SHA-512 */
#define PABL_NO_AVB_VBH_FLAG_CHAIN_OK       0x0004U /* All chained pubkeys & AVB0 hashes verified */
#define PABL_NO_AVB_VBH_FLAG_HT_DISABLED    0x0008U /* AVB_VBMETA_IMAGE_FLAGS_HASHTREE_DISABLED */
#define PABL_NO_AVB_VBH_FLAG_VER_DISABLED   0x0010U /* AVB_VBMETA_IMAGE_FLAGS_VERIFICATION_DISABLED */
#define PABL_NO_AVB_VBH_FLAG_STOCK_OVR      0x0020U /* Used stock/ archive for >=1 modified partition */
#define PABL_NO_AVB_VBH_KNOWN_SLOT_FLAGS    0x003FU

/* Store-level slot presence flags */
#define PABL_NO_AVB_STORE_FLAG_SLOT_A       0x0001U
#define PABL_NO_AVB_STORE_FLAG_SLOT_B       0x0002U

/* AOSP libavb algorithm_type values */
#define PABL_AVB_ALG_NONE                   0U
#define PABL_AVB_ALG_SHA256_RSA2048         1U
#define PABL_AVB_ALG_SHA256_RSA4096         2U
#define PABL_AVB_ALG_SHA256_RSA8192         3U
#define PABL_AVB_ALG_SHA512_RSA2048         4U
#define PABL_AVB_ALG_SHA512_RSA4096         5U
#define PABL_AVB_ALG_SHA512_RSA8192         6U
#define PABL_AVB_ALG_MAX                    6U

/* AOSP libavb top-level vbmeta & chain descriptor flags */
#define PABL_AVB_VBMETA_FLAG_HASHTREE_DISABLED     (1U << 0)
#define PABL_AVB_VBMETA_FLAG_VERIFICATION_DISABLED (1U << 1)
#define PABL_AVB_CHAIN_FLAG_DO_NOT_USE_AB          (1U << 0)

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
  UINT32 SliceSizes[PABL_NO_AVB_VBH_V1_MAX_SLICES];
  CHAR8  SliceNames[PABL_NO_AVB_VBH_V1_MAX_SLICES][PABL_NO_AVB_VBH_V1_SLICE_NAME_LEN];
  UINT32 Crc32;
} PABL_NO_AVB_VBH_RECORD_V1;

typedef struct {
  UINT16 Flags;
  UINT8  TargetSlot;          /* 0 = _a, 1 = _b */
  UINT8  AlgorithmType;       /* Top-level AvbAlgorithmType (0..6) */
  UINT32 TopVbmetaFlags;      /* Top-level AvbVBMetaImageFlags */
  UINT32 OsVersion;           /* Parsed AVB/boot os_version (0 if unspecified) */
  UINT32 SecurityPatch;       /* Parsed AVB/boot security_patch (0 if unspecified) */
  UINT32 SliceCount;          /* 1 .. PABL_NO_AVB_VBH_MAX_SLICES */
  UINT32 VbhSize;             /* Exact sum of vbmeta_size across all slices */
  UINT64 CapturedUnixTime;
  UINT64 VbmetaHoleFirstLba;  /* Optional LUN4 hole first LBA hint (0 if GPT partition) */
  UINT32 VbmetaHoleNumLbas;
  UINT32 Reserved0;
  UINT8  VbhSha256[32];       /* Always 32B SHA-256 for KeyMint SetVerifiedBootHash */
  UINT8  CmdlineDigest[64];   /* 32B SHA-256 (zero-padded) or 64B SHA-512 for androidboot.vbmeta.digest */
  UINT8  RootDigest[32];      /* SHA-256 of top-level vbmeta slice (anti-stale binding) */
  UINT8  OemPkSha256[32];     /* SHA-256 of top-level vbmeta OEM public key */
  UINT32 SliceSizes[PABL_NO_AVB_VBH_MAX_SLICES];
  CHAR8  SliceNames[PABL_NO_AVB_VBH_MAX_SLICES][PABL_NO_AVB_VBH_SLICE_NAME_LEN];
} PABL_NO_AVB_VBH_SLOT_RECORD;

typedef struct {
  UINT32                      Magic;
  UINT16                      Version;
  UINT16                      Flags;
  UINT64                      UpdatedUnixTime;
  PABL_NO_AVB_VBH_SLOT_RECORD Slots[2];
  UINT32                      Crc32;
} PABL_NO_AVB_VBH_STORE;
#pragma pack()

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(PABL_NO_AVB_VBH_RECORD_V1) == 328, "VBH v1 record size mismatch");
_Static_assert(sizeof(PABL_NO_AVB_VBH_SLOT_RECORD) == 784, "VBH v2 slot record size mismatch");
_Static_assert(sizeof(PABL_NO_AVB_VBH_STORE) == 1588, "VBH v2 store size mismatch");
_Static_assert(__builtin_offsetof(PABL_NO_AVB_VBH_STORE, Crc32) == 1584, "VBH v2 store CRC offset mismatch");
#endif

#define PABL_NO_AVB_VBH_STATE_CORRUPT (-1)
#define PABL_NO_AVB_VBH_STATE_EMPTY   0
#define PABL_NO_AVB_VBH_STATE_VALID   1

UINT32       PablNoAvbVbhCrc32 (UINT32 Initial, CONST VOID *Data, UINTN Size);
UINT8        PablNoAvbAlgIsSha512 (UINT32 AlgorithmType);
CONST CHAR8 *PablNoAvbAlgHashName (UINT32 AlgorithmType);
CONST CHAR8 *PablNoAvbVbhSlotName (UINT8 TargetSlot);

CONST CHAR8 *PablNoAvbVbhValidateSlotRecord (CONST PABL_NO_AVB_VBH_SLOT_RECORD *SlotRec,
                                             UINT8 ExpectedSlot);
VOID         PablNoAvbVbhSealStore (PABL_NO_AVB_VBH_STORE *Store);
CONST CHAR8 *PablNoAvbVbhValidateStore (CONST PABL_NO_AVB_VBH_STORE *Store);
INT32        PablNoAvbVbhParseBlock (CONST UINT8 *Block, UINTN BlockLen,
                                     PABL_NO_AVB_VBH_STORE *OutStore,
                                     CONST CHAR8 **OutWhy);
#endif
