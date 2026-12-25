/* Copyright (c) 2026 PABL-FB contributors. SPDX-License-Identifier: BSD-3-Clause */
#include <Library/NoAvbStockVbhRecord.h>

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

VOID
PablNoAvbVbhSealRecord (
  PABL_NO_AVB_VBH_RECORD *Record
  )
{
  if (Record == (PABL_NO_AVB_VBH_RECORD *)0) return;
  Record->Magic = PABL_NO_AVB_VBH_RECORD_MAGIC;
  Record->Version = PABL_NO_AVB_VBH_RECORD_VERSION;
  Record->Flags = PABL_NO_AVB_VBH_FLAG_VALID;
  Record->Crc32 = PablNoAvbVbhCrc32 (0U, Record,
      (UINTN)((UINT8 *)&Record->Crc32 - (UINT8 *)Record));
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
PablNoAvbVbhValidateRecord (
  CONST PABL_NO_AVB_VBH_RECORD *Record
  )
{
  UINT64 sum = 0;
  UINT32 i;
  UINT32 j;
  UINT32 k;
  UINT32 checked = 0;
  UINT32 crc;
  UINT64 time;
  UINT8 root_nonzero = 0;
  UINT8 digest_nonzero = 0;
  if (Record == (CONST PABL_NO_AVB_VBH_RECORD *)0) return (CONST CHAR8 *)"null record";
  if (Record->Magic != PABL_NO_AVB_VBH_RECORD_MAGIC) return (CONST CHAR8 *)"bad magic";
  if (Record->Version != PABL_NO_AVB_VBH_RECORD_VERSION) return (CONST CHAR8 *)"unsupported version";
  if (Record->Flags != PABL_NO_AVB_VBH_FLAG_VALID) return (CONST CHAR8 *)"invalid flags";
  if (Record->TargetSlot > 1) return (CONST CHAR8 *)"invalid target slot";
  if (Record->OsVersion == 0 || Record->OsVersion > 0x1fffffU) return (CONST CHAR8 *)"invalid os_version";
  if (Record->SecurityPatch == 0 || Record->SecurityPatch > 0xffffU) return (CONST CHAR8 *)"invalid security_patch";
  if (Record->SliceCount == 0 || Record->SliceCount > PABL_NO_AVB_VBH_MAX_SLICES) return (CONST CHAR8 *)"invalid slice count";
  if (Record->VbhSize == 0 || Record->VbhSize > PABL_NO_AVB_VBH_MAX_SIZE) return (CONST CHAR8 *)"invalid vbh size";
  time = Record->CapturedUnixTime;
  if (time == 0 || time > PABL_NO_AVB_VBH_MAX_UNIX_TIME) return (CONST CHAR8 *)"invalid captured time";
  crc = PablNoAvbVbhCrc32 (0U, Record,
      (UINTN)((CONST UINT8 *)&Record->Crc32 - (CONST UINT8 *)Record));
  if (crc != Record->Crc32) return (CONST CHAR8 *)"crc mismatch";
  for (i = 0; i < 32; i++) {
    if (Record->RootDigest[i] != 0) root_nonzero = 1;
    if (Record->VbhDigest[i] != 0) digest_nonzero = 1;
  }
  if (!root_nonzero) return (CONST CHAR8 *)"zero root digest";
  if (!digest_nonzero) return (CONST CHAR8 *)"zero vbh digest";
  for (i = 0; i < Record->SliceCount; i++) {
    UINT32 size = Record->SliceSizes[i];
    UINT8 terminated = 0;
    if (size == 0) return (CONST CHAR8 *)"zero slice size";
    sum += size;
    for (j = 0; j < PABL_NO_AVB_VBH_SLICE_NAME_LEN; j++) {
      UINT8 c = (UINT8)Record->SliceNames[i][j];
      if (c == 0) { terminated = 1; break; }
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '_' || c == '-')) {
        return (CONST CHAR8 *)"invalid slice name";
      }
    }
    if (!terminated || j == 0) return (CONST CHAR8 *)"unterminated slice name";
    for (k = 0; k < i; k++) {
      UINT32 n = 0;
      while (n < PABL_NO_AVB_VBH_SLICE_NAME_LEN &&
             Record->SliceNames[k][n] != 0 && Record->SliceNames[k][n] == Record->SliceNames[i][n]) n++;
      if (n < PABL_NO_AVB_VBH_SLICE_NAME_LEN && Record->SliceNames[k][n] == Record->SliceNames[i][n]) {
        return (CONST CHAR8 *)"duplicate slice name";
      }
    }
  }
  for (i = Record->SliceCount; i < PABL_NO_AVB_VBH_MAX_SLICES; i++) {
    if (Record->SliceSizes[i] != 0) return (CONST CHAR8 *)"unused slice size not zero";
    for (j = 0; j < PABL_NO_AVB_VBH_SLICE_NAME_LEN; j++) {
      if (Record->SliceNames[i][j] != 0) return (CONST CHAR8 *)"unused slice name not zero";
    }
  }
  if (sum != Record->VbhSize) return (CONST CHAR8 *)"slice sizes do not sum to vbh size";
  checked = 1;
  (VOID)checked;
  return (CONST CHAR8 *)0;
}
