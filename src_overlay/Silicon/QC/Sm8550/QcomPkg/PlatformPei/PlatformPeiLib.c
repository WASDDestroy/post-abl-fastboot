/** @file

  Copyright (c) 2011-2014, ARM Limited. All rights reserved.
  Copyright (c) 2014, Linaro Limited. All rights reserved.
  Copyright (c) 2023, DuoWoA Authors. All rights reserved.

  SPDX-License-Identifier: BSD-2-Clause-Patent


  NOTICE:
    Some Addresses, Protocols, Functions and Guids are got from decompile tools.

**/

#include <PiPei.h>

#include <Library/DebugLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PcdLib.h>
#include <Library/SecProtocolFinderLib.h>
#include "PlatformPeiLibInternal.h"

STATIC
EFI_STATUS
CfgGetMemInfoByName(
    CHAR8 *RegionName, ARM_MEMORY_REGION_DESCRIPTOR_EX *MemRegions)
{
  return LocateMemoryMapAreaByName(RegionName, MemRegions);
}

STATIC
EFI_STATUS
CfgGetMemInfoByAddress(
    UINT64 RegionBaseAddress, ARM_MEMORY_REGION_DESCRIPTOR_EX *MemRegions)
{
  return LocateMemoryMapAreaByAddress(RegionBaseAddress, MemRegions);
}

STATIC
EFI_STATUS
CfgGetCfgInfoString(CHAR8 *Key, CHAR8 *Value, UINTN *ValBuffSize)
{
  if (AsciiStriCmp(Key, "OsTypeString") == 0) {
    AsciiStrCpyS(Value, *ValBuffSize, "WP");
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

STATIC
EFI_STATUS
CfgGetCfgInfoVal(CHAR8 *Key, UINT32 *Value)
{
  return LocateConfigurationMapUINT32ByName(Key, Value);
}

STATIC
EFI_STATUS
CfgGetCfgInfoVal64(CHAR8 *Key, UINT64 *Value)
{
  return LocateConfigurationMapUINT64ByName(Key, Value);
}

STATIC
UINTN
SFlush(VOID) { return EFI_SUCCESS; }

STATIC
UINTN
SControl(IN UINTN Arg, IN UINTN Param) { return EFI_SUCCESS; }

STATIC
BOOLEAN
SPoll(VOID) { return TRUE; }

STATIC
UINTN
SDrain(VOID) { return EFI_SUCCESS; }

STATIC
EFI_STATUS
ShInstallLib(IN CHAR8 *LibName, IN UINT32 LibVersion, IN VOID *LibIntf)
{
  return EFI_SUCCESS;
}

UefiCfgLibType ConfigLib = {0x00010002,          CfgGetMemInfoByName,
                            CfgGetCfgInfoString, CfgGetCfgInfoVal,
                            CfgGetCfgInfoVal64,  CfgGetMemInfoByAddress};

SioPortLibType SioLib = {
    0x00010001, SerialPortRead, SerialPortWrite, SPoll,
    SDrain,     SFlush,         SControl,        SerialPortSetAttributes,
};

STATIC
EFI_STATUS
ShLoadLib(CHAR8 *LibName, UINT32 LibVersion, VOID **LibIntf)
{
  if (LibIntf == NULL)
    return EFI_NOT_FOUND;

  if (AsciiStriCmp(LibName, "UEFI Config Lib") == 0) {
    *LibIntf = &ConfigLib;
    return EFI_SUCCESS;
  }

  if (AsciiStriCmp(LibName, "SerialPort Lib") == 0) {
    *LibIntf = &SioLib;
    return EFI_SUCCESS;
  }

  return EFI_NOT_FOUND;
}

ShLibLoaderType ShLib = {0x00010001, ShInstallLib, ShLoadLib};

STATIC
VOID
ScreenLine (IN CONST CHAR8 *Msg)
{
  UINTN Len;
  for (Len = 0; Msg[Len] != '\0'; Len++) {
  }
  SerialPortWrite ((UINT8 *)Msg, Len);
}

STATIC
EFI_STATUS
BuildMemHobForFv (IN UINT16 Type)
{
  ARM_MEMORY_REGION_DESCRIPTOR_EX  Heap;
  EFI_HOB_HANDOFF_INFO_TABLE       *Handoff;
  EFI_HOB_GENERIC_HEADER           *Header;
  EFI_HOB_FIRMWARE_VOLUME2         *Fv;
  EFI_STATUS                       Status;
  UINTN Start, End, Cursor, Length, Pass, FvCount, FreeBytes;
  UINT64 HeapEnd, Rounded;

  if (Type != EFI_HOB_TYPE_FV2) {
    return EFI_INVALID_PARAMETER;
  }
  Status = LocateMemoryMapAreaByName ("DXE Heap", &Heap);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (Heap.Address == 0 || Heap.Length < sizeof (*Handoff) + 8 ||
      Heap.Address > MAX_UINTN || Heap.Length > MAX_UINTN - Heap.Address) {
    return EFI_COMPROMISED_DATA;
  }
  HeapEnd = Heap.Address + Heap.Length;
  Start = (UINTN)GetHobList ();
  if ((Start & 7U) != 0U || Start < Heap.Address ||
      Start > HeapEnd - sizeof (*Handoff)) {
    return EFI_COMPROMISED_DATA;
  }

  Handoff = (EFI_HOB_HANDOFF_INFO_TABLE *)Start;
  if (Handoff->Header.HobType != EFI_HOB_TYPE_HANDOFF ||
      Handoff->Header.HobLength != sizeof (*Handoff) ||
      Handoff->Version != EFI_HOB_HANDOFF_TABLE_VERSION ||
      Handoff->EfiMemoryBottom != Heap.Address || Handoff->EfiMemoryTop != HeapEnd) {
    return EFI_COMPROMISED_DATA;
  }
  if (Handoff->EfiEndOfHobList < Start + sizeof (*Handoff) ||
      Handoff->EfiEndOfHobList > HeapEnd - 8 ||
      (Handoff->EfiEndOfHobList & 7U) != 0U ||
      Handoff->EfiFreeMemoryBottom != Handoff->EfiEndOfHobList + sizeof (EFI_HOB_GENERIC_HEADER) ||
      Handoff->EfiFreeMemoryBottom > Handoff->EfiFreeMemoryTop ||
      Handoff->EfiFreeMemoryTop > HeapEnd) {
    return EFI_COMPROMISED_DATA;
  }

  /* Snapshot original end; appended memory allocation HOBs are never rescanned. */
  End = (UINTN)Handoff->EfiEndOfHobList;
  Header = (EFI_HOB_GENERIC_HEADER *)End;
  if (Header->HobType != EFI_HOB_TYPE_END_OF_HOB_LIST ||
      Header->HobLength != sizeof (*Header) || Header->Reserved != 0U) {
    return EFI_COMPROMISED_DATA;
  }

  FvCount = 0;
  for (Pass = 0; Pass < 2; Pass++) {
    Cursor = Start;
    while (Cursor < End) {
      if (End - Cursor < sizeof (*Header)) {
        return EFI_COMPROMISED_DATA;
      }
      Header = (EFI_HOB_GENERIC_HEADER *)Cursor;
      Length = Header->HobLength;
      if (Length < sizeof (*Header) || (Length & 7U) != 0U || Length > End - Cursor ||
          Header->Reserved != 0U || Header->HobType == EFI_HOB_TYPE_END_OF_HOB_LIST ||
          (Cursor != Start && Header->HobType == EFI_HOB_TYPE_HANDOFF)) {
        return EFI_COMPROMISED_DATA;
      }

      if (Header->HobType == Type) {
        if (Length < sizeof (*Fv)) {
          return EFI_COMPROMISED_DATA;
        }
        Fv = (EFI_HOB_FIRMWARE_VOLUME2 *)Cursor;
        if (Fv->Length == 0 || (Fv->BaseAddress & (EFI_PAGE_SIZE - 1U)) != 0U ||
            Fv->Length > MAX_UINT64 - (EFI_PAGE_SIZE - 1U)) {
          return EFI_COMPROMISED_DATA;
        }
        Rounded = ALIGN_VALUE (Fv->Length, EFI_PAGE_SIZE);
        if (Fv->BaseAddress > MAX_UINT64 - Rounded) {
          return EFI_COMPROMISED_DATA;
        }
        if (Pass == 0) {
          FvCount++;
        } else {
          UINT64 AllocationEnd = Handoff->EfiEndOfHobList;

          FreeBytes = Handoff->EfiFreeMemoryTop - Handoff->EfiFreeMemoryBottom;
          if (FreeBytes < sizeof (EFI_HOB_MEMORY_ALLOCATION)) {
            return EFI_OUT_OF_RESOURCES;
          }
          BuildMemoryAllocationHob (Fv->BaseAddress, Rounded, EfiBootServicesData);
          if (Handoff->EfiEndOfHobList != AllocationEnd + sizeof (EFI_HOB_MEMORY_ALLOCATION) ||
              Handoff->EfiFreeMemoryBottom != Handoff->EfiEndOfHobList + sizeof (*Header)) {
            return EFI_OUT_OF_RESOURCES;
          }
        }
      }
      Cursor += Length;
    }

    if (Pass == 0) {
      FreeBytes = Handoff->EfiFreeMemoryTop - Handoff->EfiFreeMemoryBottom;
      if (FvCount > FreeBytes / sizeof (EFI_HOB_MEMORY_ALLOCATION)) {
        return EFI_OUT_OF_RESOURCES;
      }
    }
  }
  return EFI_SUCCESS;
}

STATIC GUID gEfiInfoBlkHobGuid   = EFI_INFORMATION_BLOCK_GUID;
STATIC GUID gFvDecompressHobGuid = EFI_FV_DECOMPRESS_GUID;
STATIC GUID gEfiShLibHobGuid     = EFI_SHIM_LIBRARY_GUID;

STATIC
EFI_STATUS
InstallPlatformHob (VOID)
{
  static int initialized = 0;
  EFI_STATUS Status;

  if (!initialized) {
    ARM_MEMORY_REGION_DESCRIPTOR_EX InfoBlk;
    Status = LocateMemoryMapAreaByName("Info Blk", &InfoBlk);
    if (EFI_ERROR (Status)) {
      return Status;
    }
    UINTN Data3 = 0xC7CC0000; // FV2 Address
    UINTN InfoBlkAddress = InfoBlk.Address;
    UINTN ShLibAddress   = (UINTN)&ShLib;
    UINTN SchedIntf=0;
    UINTN DTBExtnProtocol=0;

    InitProtocolFinder(&SchedIntf, &DTBExtnProtocol);
    Status = BuildMemHobForFv(EFI_HOB_TYPE_FV2);
    if (EFI_ERROR (Status)) {
      ScreenLine ("PlatformPeim: HOB BAD\r\n");
      return Status;
    }
    ScreenLine ("PlatformPeim: HOB OK\r\n");
    BuildGuidDataHob(
        &gEfiInfoBlkHobGuid, &InfoBlkAddress, sizeof(InfoBlkAddress));
    BuildGuidDataHob(&gEfiShLibHobGuid, &ShLibAddress, sizeof(ShLibAddress));
    BuildGuidDataHob(&gFvDecompressHobGuid, &Data3, sizeof(Data3));
    BuildGuidDataHob(&gEfiSchedIntfGuid, &SchedIntf, sizeof(SchedIntf));
    BuildGuidDataHob(&gEfiSecDtbGuid, &DTBExtnProtocol, sizeof(DTBExtnProtocol));

    initialized = 1;
  }
  return EFI_SUCCESS;
}

EFI_STATUS
EFIAPI
PlatformPeim(VOID)
{

  BuildFvHob(PcdGet64(PcdFvBaseAddress), PcdGet32(PcdFvSize));

  return InstallPlatformHob();
}
