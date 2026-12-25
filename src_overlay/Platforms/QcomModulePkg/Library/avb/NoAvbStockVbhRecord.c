/* Copyright (c) 2026 PABL-FB contributors. SPDX-License-Identifier: BSD-3-Clause */
#ifdef PABL_HOST_BUILD
typedef int INT32;
#endif
#include <Library/NoAvbStockVbhRecord.h>

static VOID
ZeroBytesLocal (
  VOID  *Dst,
  UINTN Len
  )
{
  UINT8 *p = (UINT8 *)Dst;
  UINTN i;
  for (i = 0; i < Len; i++) {
    p[i] = 0;
  }
}

static VOID
CopyBytesLocal (
  VOID       *Dst,
  CONST VOID *Src,
  UINTN      Len
  )
{
  UINT8       *d = (UINT8 *)Dst;
  CONST UINT8 *s = (CONST UINT8 *)Src;
  UINTN       i;
  for (i = 0; i < Len; i++) {
    d[i] = s[i];
  }
}

UINT32
PablNoAvbVbhCrc32 (
  UINT32     Initial,
  CONST VOID *Data,
  UINTN      Size
  )
{
  CONST UINT8 *p = (CONST UINT8 *)Data;
  UINT32 crc = ~Initial;
  UINTN i;
  unsigned bit;
  for (i = 0; i < Size; i++) {
    crc ^= p[i];
    for (bit = 0; bit < 8; bit++) {
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
  }
  return ~crc;
}

UINT8
PablNoAvbAlgIsSha512 (
  UINT32 AlgorithmType
  )
{
  return (AlgorithmType == PABL_AVB_ALG_SHA512_RSA2048 ||
          AlgorithmType == PABL_AVB_ALG_SHA512_RSA4096 ||
          AlgorithmType == PABL_AVB_ALG_SHA512_RSA8192) ? 1U : 0U;
}

CONST CHAR8 *
PablNoAvbAlgHashName (
  UINT32 AlgorithmType
  )
{
  return PablNoAvbAlgIsSha512 (AlgorithmType) ? (CONST CHAR8 *)"sha512"
                                              : (CONST CHAR8 *)"sha256";
}

CONST CHAR8 *
PablNoAvbVbhSlotName (
  UINT8 TargetSlot
  )
{
  return TargetSlot == 0 ? (CONST CHAR8 *)"a" :
         TargetSlot == 1 ? (CONST CHAR8 *)"b" :
         (CONST CHAR8 *)0;
}

CONST CHAR8 *
PablNoAvbVbhValidateSlotRecord (
  CONST PABL_NO_AVB_VBH_SLOT_RECORD *SlotRec,
  UINT8                             ExpectedSlot
  )
{
  UINT64 sum = 0;
  UINT32 i;
  UINT32 j;
  UINT8  root_nonzero = 0;
  UINT8  vbh_nonzero = 0;
  UINT8  cmd_nonzero = 0;
  UINT8  is_sha512;
  UINT8  flag_sha512;

  if (SlotRec == (CONST PABL_NO_AVB_VBH_SLOT_RECORD *)0) {
    return (CONST CHAR8 *)"null slot record";
  }
  if ((SlotRec->Flags & PABL_NO_AVB_VBH_FLAG_VALID) == 0U) {
    return (CONST CHAR8 *)"slot record not valid";
  }
  if ((SlotRec->Flags & ~PABL_NO_AVB_VBH_KNOWN_SLOT_FLAGS) != 0U) {
    return (CONST CHAR8 *)"unknown slot flags";
  }
  if (ExpectedSlot <= 1U && SlotRec->TargetSlot != ExpectedSlot) {
    return (CONST CHAR8 *)"slot index mismatch";
  }
  if (SlotRec->TargetSlot > 1U) {
    return (CONST CHAR8 *)"invalid target slot";
  }
  if (SlotRec->AlgorithmType > PABL_AVB_ALG_MAX) {
    return (CONST CHAR8 *)"invalid algorithm_type";
  }
  is_sha512 = PablNoAvbAlgIsSha512 (SlotRec->AlgorithmType);
  flag_sha512 = ((SlotRec->Flags & PABL_NO_AVB_VBH_FLAG_SHA512) != 0U) ? 1U : 0U;
  if (is_sha512 != flag_sha512) {
    return (CONST CHAR8 *)"algorithm/SHA512 flag mismatch";
  }
  if (SlotRec->OsVersion > 0x1fffffU) {
    return (CONST CHAR8 *)"invalid os_version";
  }
  if (SlotRec->SecurityPatch > 0xffffU) {
    return (CONST CHAR8 *)"invalid security_patch";
  }
  if (SlotRec->SliceCount == 0U || SlotRec->SliceCount > PABL_NO_AVB_VBH_MAX_SLICES) {
    return (CONST CHAR8 *)"invalid slice count";
  }
  if (SlotRec->VbhSize < 256U || SlotRec->VbhSize > PABL_NO_AVB_VBH_MAX_SIZE) {
    return (CONST CHAR8 *)"invalid vbh size";
  }
  if (SlotRec->CapturedUnixTime == 0ULL || SlotRec->CapturedUnixTime > PABL_NO_AVB_VBH_MAX_UNIX_TIME) {
    return (CONST CHAR8 *)"invalid captured time";
  }

  for (i = 0; i < 32U; i++) {
    if (SlotRec->RootDigest[i] != 0U) root_nonzero = 1U;
    if (SlotRec->VbhSha256[i] != 0U) vbh_nonzero = 1U;
  }
  for (i = 0; i < (is_sha512 ? 64U : 32U); i++) {
    if (SlotRec->CmdlineDigest[i] != 0U) cmd_nonzero = 1U;
  }
  if (!is_sha512) {
    for (i = 0; i < 32U; i++) {
      if (SlotRec->CmdlineDigest[i] != SlotRec->VbhSha256[i]) {
        return (CONST CHAR8 *)"sha256 cmdline digest differs from vbh_sha256";
      }
      if (SlotRec->CmdlineDigest[32U + i] != 0U) {
        return (CONST CHAR8 *)"sha256 cmdline digest tail not zero";
      }
    }
  }
  if (!root_nonzero) return (CONST CHAR8 *)"zero root digest";
  if (!vbh_nonzero) return (CONST CHAR8 *)"zero vbh_sha256";
  if (!cmd_nonzero) return (CONST CHAR8 *)"zero cmdline digest";

  for (i = 0; i < SlotRec->SliceCount; i++) {
    UINT32 size = SlotRec->SliceSizes[i];
    UINT8  terminated = 0U;
    if (size < 256U) return (CONST CHAR8 *)"slice size < 256";
    sum += size;
    for (j = 0; j < PABL_NO_AVB_VBH_SLICE_NAME_LEN; j++) {
      UINT8 c = (UINT8)SlotRec->SliceNames[i][j];
      if (c == 0U) {
        terminated = 1U;
        break;
      }
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-')) {
        return (CONST CHAR8 *)"invalid slice name";
      }
    }
    if (!terminated || j == 0U) {
      return (CONST CHAR8 *)"unterminated slice name";
    }
  }
  for (i = SlotRec->SliceCount; i < PABL_NO_AVB_VBH_MAX_SLICES; i++) {
    if (SlotRec->SliceSizes[i] != 0U) {
      return (CONST CHAR8 *)"unused slice size not zero";
    }
    for (j = 0; j < PABL_NO_AVB_VBH_SLICE_NAME_LEN; j++) {
      if (SlotRec->SliceNames[i][j] != 0) {
        return (CONST CHAR8 *)"unused slice name not zero";
      }
    }
  }
  if (sum != SlotRec->VbhSize) {
    return (CONST CHAR8 *)"slice sizes do not sum to vbh size";
  }
  return (CONST CHAR8 *)0;
}

VOID
PablNoAvbVbhSealStore (
  PABL_NO_AVB_VBH_STORE *Store
  )
{
  UINT16 sflags = 0U;
  if (Store == (PABL_NO_AVB_VBH_STORE *)0) return;
  if ((Store->Slots[0].Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U) {
    sflags |= PABL_NO_AVB_STORE_FLAG_SLOT_A;
  }
  if ((Store->Slots[1].Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U) {
    sflags |= PABL_NO_AVB_STORE_FLAG_SLOT_B;
  }
  Store->Magic = PABL_NO_AVB_VBH_STORE_MAGIC;
  Store->Version = PABL_NO_AVB_VBH_STORE_VERSION;
  Store->Flags = sflags;
  Store->Crc32 = PablNoAvbVbhCrc32 (0U, Store,
      (UINTN)((UINT8 *)&Store->Crc32 - (UINT8 *)Store));
}

CONST CHAR8 *
PablNoAvbVbhValidateStore (
  CONST PABL_NO_AVB_VBH_STORE *Store
  )
{
  UINT32 crc;
  UINT8  any_valid = 0U;
  UINT8  s;

  if (Store == (CONST PABL_NO_AVB_VBH_STORE *)0) {
    return (CONST CHAR8 *)"null store";
  }
  if (Store->Magic != PABL_NO_AVB_VBH_STORE_MAGIC) {
    return (CONST CHAR8 *)"bad store magic";
  }
  if (Store->Version != PABL_NO_AVB_VBH_STORE_VERSION) {
    return (CONST CHAR8 *)"unsupported store version";
  }
  if ((Store->Flags & ~(PABL_NO_AVB_STORE_FLAG_SLOT_A | PABL_NO_AVB_STORE_FLAG_SLOT_B)) != 0U) {
    return (CONST CHAR8 *)"unknown store flags";
  }
  if (Store->UpdatedUnixTime == 0ULL || Store->UpdatedUnixTime > PABL_NO_AVB_VBH_MAX_UNIX_TIME) {
    return (CONST CHAR8 *)"invalid updated time";
  }
  crc = PablNoAvbVbhCrc32 (0U, Store,
      (UINTN)((CONST UINT8 *)&Store->Crc32 - (CONST UINT8 *)Store));
  if (crc != Store->Crc32) {
    return (CONST CHAR8 *)"store crc mismatch";
  }

  for (s = 0U; s < 2U; s++) {
    UINT16 mask = (s == 0U) ? PABL_NO_AVB_STORE_FLAG_SLOT_A : PABL_NO_AVB_STORE_FLAG_SLOT_B;
    UINT8  slot_valid = ((Store->Slots[s].Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U) ? 1U : 0U;
    UINT8  mask_set = ((Store->Flags & mask) != 0U) ? 1U : 0U;
    if (slot_valid != mask_set) {
      return (CONST CHAR8 *)"store slot flag mismatch";
    }
    if (slot_valid) {
      CONST CHAR8 *why = PablNoAvbVbhValidateSlotRecord (&Store->Slots[s], s);
      if (why != (CONST CHAR8 *)0) {
        return why;
      }
      any_valid = 1U;
    }
  }
  if (!any_valid) {
    return (CONST CHAR8 *)"store has no valid slot records";
  }
  return (CONST CHAR8 *)0;
}

static CONST CHAR8 *
ValidateAndUpgradeV1 (
  CONST PABL_NO_AVB_VBH_RECORD_V1 *V1,
  PABL_NO_AVB_VBH_STORE           *OutStore
  )
{
  UINT32                      crc;
  UINT32                      i;
  PABL_NO_AVB_VBH_SLOT_RECORD *dst;

  if (V1->Version != PABL_NO_AVB_VBH_RECORD_V1_VERSION) {
    return (CONST CHAR8 *)"unsupported v1 version";
  }
  if (V1->Flags != PABL_NO_AVB_VBH_FLAG_VALID) {
    return (CONST CHAR8 *)"invalid v1 flags";
  }
  if (V1->TargetSlot > 1U) {
    return (CONST CHAR8 *)"invalid v1 target slot";
  }
  if (V1->SliceCount == 0U || V1->SliceCount > PABL_NO_AVB_VBH_V1_MAX_SLICES) {
    return (CONST CHAR8 *)"invalid v1 slice count";
  }
  crc = PablNoAvbVbhCrc32 (0U, V1,
      (UINTN)((CONST UINT8 *)&V1->Crc32 - (CONST UINT8 *)V1));
  if (crc != V1->Crc32) {
    return (CONST CHAR8 *)"v1 crc mismatch";
  }

  ZeroBytesLocal (OutStore, sizeof (*OutStore));
  OutStore->UpdatedUnixTime = V1->CapturedUnixTime;
  dst = &OutStore->Slots[V1->TargetSlot];
  dst->Flags = PABL_NO_AVB_VBH_FLAG_VALID | PABL_NO_AVB_VBH_FLAG_CHAIN_OK;
  dst->TargetSlot = V1->TargetSlot;
  dst->AlgorithmType = PABL_AVB_ALG_SHA256_RSA4096;
  dst->TopVbmetaFlags = 0U;
  dst->OsVersion = V1->OsVersion;
  dst->SecurityPatch = V1->SecurityPatch;
  dst->SliceCount = V1->SliceCount;
  dst->VbhSize = V1->VbhSize;
  dst->CapturedUnixTime = V1->CapturedUnixTime;
  CopyBytesLocal (dst->VbhSha256, V1->VbhDigest, 32U);
  CopyBytesLocal (dst->CmdlineDigest, V1->VbhDigest, 32U);
  CopyBytesLocal (dst->RootDigest, V1->RootDigest, 32U);
  for (i = 0; i < V1->SliceCount; i++) {
    dst->SliceSizes[i] = V1->SliceSizes[i];
    CopyBytesLocal (dst->SliceNames[i], V1->SliceNames[i], PABL_NO_AVB_VBH_V1_SLICE_NAME_LEN);
    dst->SliceNames[i][PABL_NO_AVB_VBH_V1_SLICE_NAME_LEN - 1U] = '\0';
  }
  PablNoAvbVbhSealStore (OutStore);
  return PablNoAvbVbhValidateStore (OutStore);
}

INT32
PablNoAvbVbhParseBlock (
  CONST UINT8           *Block,
  UINTN                 BlockLen,
  PABL_NO_AVB_VBH_STORE *OutStore,
  CONST CHAR8           **OutWhy
  )
{
  UINTN       i;
  UINTN       check_len;
  UINT8       all_zero = 1U;
  UINT32      magic;
  CONST CHAR8 *why;

  if (OutWhy != (CONST CHAR8 **)0) {
    *OutWhy = (CONST CHAR8 *)0;
  }
  if (OutStore == (PABL_NO_AVB_VBH_STORE *)0 || Block == (CONST UINT8 *)0 ||
      BlockLen < sizeof (PABL_NO_AVB_VBH_STORE)) {
    if (OutWhy != (CONST CHAR8 **)0) *OutWhy = (CONST CHAR8 *)"short block buffer";
    return PABL_NO_AVB_VBH_STATE_CORRUPT;
  }
  ZeroBytesLocal (OutStore, sizeof (*OutStore));

  check_len = (BlockLen < PABL_NO_AVB_VBH_MISC_BLOCK_SIZE)
                  ? BlockLen
                  : PABL_NO_AVB_VBH_MISC_BLOCK_SIZE;
  for (i = 0; i < check_len; i++) {
    if (Block[i] != 0U) {
      all_zero = 0U;
      break;
    }
  }
  if (all_zero) {
    return PABL_NO_AVB_VBH_STATE_EMPTY;
  }

  magic = ((UINT32)Block[0]) |
          ((UINT32)Block[1] << 8) |
          ((UINT32)Block[2] << 16) |
          ((UINT32)Block[3] << 24);

  if (magic == PABL_NO_AVB_VBH_STORE_MAGIC) {
    CopyBytesLocal (OutStore, Block, sizeof (*OutStore));
    why = PablNoAvbVbhValidateStore (OutStore);
    if (why != (CONST CHAR8 *)0) {
      ZeroBytesLocal (OutStore, sizeof (*OutStore));
      if (OutWhy != (CONST CHAR8 **)0) *OutWhy = why;
      return PABL_NO_AVB_VBH_STATE_CORRUPT;
    }
    return PABL_NO_AVB_VBH_STATE_VALID;
  }

  if (magic == PABL_NO_AVB_VBH_RECORD_V1_MAGIC) {
    PABL_NO_AVB_VBH_RECORD_V1 v1;
    CopyBytesLocal (&v1, Block, sizeof (v1));
    why = ValidateAndUpgradeV1 (&v1, OutStore);
    if (why != (CONST CHAR8 *)0) {
      ZeroBytesLocal (OutStore, sizeof (*OutStore));
      if (OutWhy != (CONST CHAR8 **)0) *OutWhy = why;
      return PABL_NO_AVB_VBH_STATE_CORRUPT;
    }
    return PABL_NO_AVB_VBH_STATE_VALID;
  }

  if (OutWhy != (CONST CHAR8 **)0) *OutWhy = (CONST CHAR8 *)"unrecognized magic";
  return PABL_NO_AVB_VBH_STATE_CORRUPT;
}
