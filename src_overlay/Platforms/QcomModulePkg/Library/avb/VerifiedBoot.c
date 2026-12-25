/* Copyright (c) 2017-2021, The Linux Foundation. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 * * Redistributions of source code must retain the above copyright
 *  notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above
 * copyright notice, this list of conditions and the following
 * disclaimer in the documentation and/or other materials provided
 *  with the distribution.
 *   * Neither the name of The Linux Foundation nor the names of its
 * contributors may be used to endorse or promote products derived
 * from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED "AS IS" AND ANY EXPRESS OR IMPLIED
 * WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS
 * BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
 * CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
 * SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR
 * BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
 * WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE
 * OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN
 * IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/*
 * Changes from Qualcomm Innovation Center, Inc. are provided
 * under the following license:
 * Copyright (c) 2022-2025 Qualcomm Innovation Center, Inc. All rights reserved.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include "VerifiedBoot.h"
#include "BootLinux.h"
#include "BootImage.h"
#include "KeymasterClient.h"
#include "libavb/libavb.h"
#include <FastbootLib/FastbootCmds.h>
#include <Library/FastbootMenu.h>
#include <Library/MenuKeysDetection.h>
#include <Library/PcdLib.h>
#include <Library/TrailingBoot.h>
#include <Library/VerifiedBootMenu.h>
#include <Library/LEOEMCertificate.h>
#include "AvbPopulateBccParams.h"
#include "NoAvbStockVbh.h"
#include <Library/NoAvbStockVbhRecord.h>

/* Keep this local: PartitionInfo.h conflicts with PartitionTableUpdate.h's
 * legacy PARTITION_TYPE_GPT/MBR_SIGNATURE macros in this compilation unit. */
#pragma pack(1)
typedef struct {
  EFI_GUID PartitionTypeGUID;
  EFI_GUID UniquePartitionGUID;
  EFI_LBA  StartingLBA;
  EFI_LBA  EndingLBA;
  UINT64   Attributes;
  CHAR16   PartitionName[36];
} PABL_GPT_PARTITION_ENTRY;

typedef struct {
  UINT32 Revision;
  UINT32 Type;
  UINT8  System;
  UINT8  Reserved[7];
  union {
    PABL_GPT_PARTITION_ENTRY Gpt;
    UINT8                   Raw[128];
  } Info;
} PABL_PARTITION_INFO_PROTOCOL;
#pragma pack()

#define PABL_PARTITION_INFO_TYPE_GPT 2U
STATIC EFI_GUID mPablPartitionInfoProtocolGuid = {
  0x8cf2f62c, 0xbc9b, 0x4821, { 0x80, 0x8d, 0xec, 0x9e, 0xc4, 0x21, 0xa1, 0xa0 }
};

STATIC CONST CHAR8 *VerityMode = " androidboot.veritymode=";
STATIC CONST CHAR8 *VerifiedState = " androidboot.verifiedbootstate=";
STATIC CONST CHAR8 *KeymasterLoadState = " androidboot.keymaster=1";
STATIC CONST CHAR8 *DmVerityCmd = " root=/dev/dm-0 dm=\"system none ro,0 1 "
                                    "android-verity";
STATIC CONST CHAR8 *Space = " ";
extern UINT64 FlashlessBootImageAddr;

STATIC BOOLEAN KeymasterEnabled = TRUE;

#define MAX_NUM_REQ_PARTITION    8
#define MAX_PROPERTY_SIZE        10

static CHAR8 *avb_verify_partition_name[] = {
     "boot",
     "dtbo",
     "vbmeta",
     "recovery",
     "vendor_boot",
     "init_boot",
     "pvmfw"
};

STATIC struct verified_boot_verity_mode VbVm[] = {
    {FALSE, "logging"},
    {TRUE, "enforcing"},
};

STATIC struct verified_boot_state_name VbSn[] = {
    {GREEN, "green"},
    {ORANGE, "orange"},
    {YELLOW, "yellow"},
    {RED, "red"},
};

struct boolean_string {
  BOOLEAN value;
  CHAR8 *name;
};

STATIC struct boolean_string BooleanString[] = {
    {FALSE, "false"},
    {TRUE, "true"}
};

typedef struct {
  AvbOps *Ops;
  AvbSlotVerifyData *SlotData;
} VB2Data;

BOOLEAN Is_VERIFIED_BOOT_2 (VOID)
{
  UINT32 PtnCount = 0;
  INT32 PtnIdx;
  INT32 PtnIdx_a;
  GetPartitionCount (&PtnCount);
  PtnIdx_a = GetPartitionIndex ((CHAR16 *)L"vbmeta_a");

  if (PtnIdx_a != INVALID_PTN &&
      (UINT32)PtnIdx_a < PtnCount) {
    return TRUE;
  } else {
    PtnIdx = GetPartitionIndex ((CHAR16 *)L"vbmeta");
    if (PtnIdx != INVALID_PTN &&
        (UINT32)PtnIdx < PtnCount) {
      return TRUE;
    }
  }
  return FALSE;
}

UINT32
GetAVBVersion ()
{
  if (Is_VERIFIED_BOOT_2 ()) {
    return AVB_2;
  } else {
#if VERIFIED_BOOT_LE
  return AVB_LE;
#else
  return NO_AVB;
#endif
  }
}

BOOLEAN
VerifiedBootEnbled ()
{
  return (GetAVBVersion () > NO_AVB);
}

BOOLEAN
IsAvb2ModeDetected (VOID)
{
  return (GetAVBVersion () == AVB_2);
}

BOOLEAN
IsAvb2PassthroughActive (VOID)
{
  return IsAvb2ModeDetected () && IsAvb2PassthroughEnabled ();
}

BOOLEAN
IsNoAvbRealOrangeEligible (VOID)
{
  DEVICE_INFO_SOURCE Src;

  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return FALSE;
  }
  Src = GetDeviceInfoSource ();
  return (GetAVBVersion () == NO_AVB) &&
         IsUnlocked () &&
         ((Src == DEVICE_INFO_SOURCE_RPMB) ||
          (Src == DEVICE_INFO_SOURCE_DEVINFO_PART));
}

BOOLEAN
IsNoAvbRealOrangeActive (VOID)
{
  return IsNoAvbRealOrangeEligible () && IsNoAvbOrangeModeEnabled ();
}

CONST CHAR8 *
GetEffectiveVerifiedBootModeName (VOID)
{
  if (IsAvb2ModeDetected ()) {
    return IsAvb2PassthroughEnabled () ? "avb2-passthrough" : "avb2-blocked";
  }
  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return "noavb-unsupported";
  }
  if (IsNoAvbRealOrangeActive ()) {
    return "noavb-orange";
  }
  return "noavb-green";
}

STATIC EFI_STATUS
AppendVBCmdLine (BootInfo *Info, CONST CHAR8 *Src)
{
  EFI_STATUS Status = EFI_SUCCESS;
  INT32 SrcLen = AsciiStrLen (Src);
  CHAR8 *Dst = Info->VBCmdLine + Info->VBCmdLineFilledLen;
  INT32 DstLen = Info->VBCmdLineLen - Info->VBCmdLineFilledLen;

  GUARD (AsciiStrnCatS (Dst, DstLen, Src, SrcLen));
  Info->VBCmdLineFilledLen += SrcLen;

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
AppendVBCommonCmdLine (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;

  if (Info->VbIntf->Revision >= QCOM_VERIFIEDBOOT_PROTOCOL_REVISION) {
    GUARD (AppendVBCmdLine (Info, VerifiedState));
    GUARD (AppendVBCmdLine (Info, VbSn[Info->BootState].name));
  }
  GUARD (AppendVBCmdLine (Info, KeymasterLoadState));
  GUARD (AppendVBCmdLine (Info, Space));
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
NoAVBLoadReqImage (BootInfo *Info, VOID **DtboImage,
        UINT32 *DtboSize, CHAR16 *Pname, CHAR16 *RequestedPartition,
        UINT32 MaxReadSize)
{
  EFI_STATUS Status = EFI_SUCCESS;
  Slot CurrentSlot = {{0}};
  CHAR8 *AsciiPname = NULL;
  UINT64 PartSize = 0;
  AvbIOResult AvbStatus;
  AvbOpsUserData *UserData = NULL;
  AvbOps *Ops = NULL;

  GUARD ( StrnCpyS (Pname,
              (UINTN)MAX_GPT_NAME_SIZE,
              (CONST CHAR16 *)RequestedPartition,
              StrLen (RequestedPartition)));

  if (Info->MultiSlotBoot) {
      CurrentSlot = GetCurrentSlotSuffix ();
      GUARD ( StrnCatS (Pname, MAX_GPT_NAME_SIZE,
                  CurrentSlot.Suffix, StrLen (CurrentSlot.Suffix)));
  }
  if (GetPartitionIndex (Pname) == INVALID_PTN) {
    Status = EFI_NO_MEDIA;
    goto out;
  }

  /* Get Partition size & compare with MAX supported size
   * If Partition size > DTBO_MAX_SIZE_ALLOWED return
   * Allocate Partition size memory otherwise
   */
  UserData = avb_calloc (sizeof (AvbOpsUserData));
  if (UserData == NULL) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to allocate AvbOpsUserData\n"));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }
  Ops = AvbOpsNew (UserData);
  if (Ops == NULL) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to allocate AvbOps\n"));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }
  AsciiPname = avb_calloc (MAX_GPT_NAME_SIZE);
  if (AsciiPname == NULL) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to allocate AsciiPname\n"));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }
  UnicodeStrToAsciiStrS (Pname, AsciiPname, MAX_GPT_NAME_SIZE);

  AvbStatus = Ops->get_size_of_partition (Ops,
                                          AsciiPname,
                                          &PartSize);
  if (AvbStatus != AVB_IO_RESULT_OK ||
      PartSize == 0) {
    DEBUG ((EFI_D_ERROR, "VB: Failed to get partition size "
                         "(or) DTBO size is too big: 0x%x\n", PartSize));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }

  if ((AsciiStrStr (AsciiPname, "dtbo")) &&
      (PartSize > DTBO_MAX_SIZE_ALLOWED)) {
    DEBUG ((EFI_D_ERROR, "DTBO size is too big: 0x%x\n", PartSize));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }

  DEBUG ((EFI_D_VERBOSE, "VB: Trying to allocate memory "
                         "for DTBO: 0x%x\n", PartSize));
  *DtboSize = (UINT32) PartSize;
  if ((MaxReadSize > 0U) && ((UINT64)MaxReadSize < PartSize)) {
    UINT32 Aligned = ROUND_TO_PAGE (MaxReadSize, ALIGNMENT_MASK_4KB);
    if ((Aligned > 0U) && ((UINT64)Aligned <= PartSize)) {
      *DtboSize = Aligned;
    }
  }
  *DtboImage = AllocatePool (*DtboSize);

  if (*DtboImage == NULL) {
    DEBUG ((EFI_D_ERROR, "VB: Unable to allocate memory for %s\n", Pname));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }
  Status = LoadImageFromPartition (*DtboImage, DtboSize, Pname);

out:
  if (Ops != NULL) {
    AvbOpsFree (Ops);
  }
  if (UserData != NULL) {
    avb_free (UserData);
  }
  if (AsciiPname != NULL) {
    avb_free (AsciiPname);
  }
  return Status;
}

STATIC EFI_STATUS
VBCommonInit (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;

  Info->BootState = RED;

  Status = gBS->LocateProtocol (&gEfiQcomVerifiedBootProtocolGuid, NULL,
                                (VOID **)&(Info->VbIntf));
  if (Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "Unable to locate VB protocol: %r\n", Status));
    return Status;
  }

  return Status;
}

/*
 * Ensure Info->Pname is already updated before this function is called.
 * If Command line already has "root=", return TRUE, else FALSE.
 */
STATIC EFI_STATUS
VBAllocateCmdLine (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;

  /* allocate VB command line*/
  Info->VBCmdLine = AllocateZeroPool (DTB_PAD_SIZE);
  if (Info->VBCmdLine == NULL) {
    DEBUG ((EFI_D_ERROR, "VB CmdLine allocation failed!\n"));
    Status = EFI_OUT_OF_RESOURCES;
    return Status;
  }
  Info->VBCmdLineLen = DTB_PAD_SIZE;
  Info->VBCmdLineFilledLen = 0;
  Info->VBCmdLine[Info->VBCmdLineFilledLen] = '\0';

  return Status;
}

STATIC
BOOLEAN
IsRootCmdLineUpdated (BootInfo *Info)
{
  CHAR8* ImageCmdLine = NULL;

  ImageCmdLine =
    (CHAR8*) & (((boot_img_hdr*) (Info->Images[0].ImageBuffer))->cmdline[0]);

  ImageCmdLine[BOOT_ARGS_SIZE - 1] = '\0';
  if (AsciiStrStr (ImageCmdLine, "root=")) {
    return TRUE;
  } else {
    return FALSE;
  }
}

STATIC EFI_STATUS
LocateImageNoAuth (BootInfo *Info, UINT32 *PageSize)
{
  EFI_STATUS Status = EFI_SUCCESS;
  UINT32 ImageHdrSize = BOOT_IMG_MAX_PAGE_SIZE;

  Info->Images[0].ImageBuffer = (VOID *)FlashlessBootImageAddr;
  Status = CheckImageHeader (Info->Images[0].ImageBuffer, ImageHdrSize,
                             NULL, 0, (UINT32 *)&(Info->Images[0].ImageSize),
                             PageSize, FALSE, NULL);
  if (Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "Unable to locate image in memory\n"));
    return Status;
  }

  Info->NumLoadedImages = 1;
  Info->Images[0].Name = AllocateZeroPool (StrLen (Info->Pname) + 1);
  if (!Info->Images[0].Name) {
    DEBUG ((EFI_D_ERROR, "Out of memory for image name\n"));
    return EFI_OUT_OF_RESOURCES;
  }

  /* Flow ahead searches for Images.Name to find "boot" so we make it as "boot"
   * as if we loaded from the boot partition */
  UnicodeStrToAsciiStrS (Info->Pname, Info->Images[0].Name, StrLen (Info->Pname) + 1);
  return Status;
}

/**
  Load Partition Boot image if the boot image is v3
**/
STATIC EFI_STATUS
NoAVBLoadPartitionImage (BootInfo *Info, CHAR16 *PartName, UINT32 MaxReadSize)
{
  EFI_STATUS Status;
  CHAR16 Pname[MAX_GPT_NAME_SIZE];
  UINT8 ImgIdx = Info->NumLoadedImages;

  Status = NoAVBLoadReqImage (Info,
           (VOID **)&(Info->Images[ImgIdx].ImageBuffer),
           (UINT32 *)&(Info->Images[ImgIdx].ImageSize),
           Pname, PartName, MaxReadSize);
  if (Status == EFI_NO_MEDIA) {
      DEBUG ((EFI_D_INFO, "No %s partition is found, Skipping\n", PartName));
      if (Info->Images[ImgIdx].ImageBuffer != NULL) {
        FreePool (Info->Images[ImgIdx].ImageBuffer);
      }
      return EFI_SUCCESS;
  }
  else if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR,
             "ERROR: Failed to load %s from partition: %r\n", PartName,
             Status));
      if (Info->Images[ImgIdx].ImageBuffer != NULL) {
        goto Err;
      }
  }

  Info-> Images[ImgIdx].Name = AllocateZeroPool (StrLen (Pname) + 1);
  if (!Info-> Images[ImgIdx].Name) {
    Status = EFI_OUT_OF_RESOURCES;
    goto Err;
  }

  UnicodeStrToAsciiStrS (Pname, Info->Images[ImgIdx].Name, StrLen (Pname) + 1);
  Info-> NumLoadedImages++;

  return EFI_SUCCESS;

Err:
  FreePool (Info->Images[ImgIdx].ImageBuffer);
  return Status;
}

STATIC EFI_STATUS
LoadPartitionImageHeader (BootInfo *Info, CHAR16 *PartName,
                          VOID **ImageHdrBuffer, UINT32 *ImageHdrSize)
{
  EFI_STATUS Status = EFI_SUCCESS;
  CHAR16 Pname[MAX_GPT_NAME_SIZE] = {0};

  GUARD (StrnCpyS (Pname, ARRAY_SIZE (Pname),
                   PartName, StrLen (PartName)));

  if (Info->MultiSlotBoot) {
    GUARD (StrnCatS (Pname, ARRAY_SIZE (Pname),
                     GetCurrentSlotSuffix ().Suffix,
                     StrLen (GetCurrentSlotSuffix ().Suffix)));
  }

  return LoadImageHeader (Pname, ImageHdrBuffer, ImageHdrSize);
}

STATIC EFI_STATUS
LoadBootImageHeader (BootInfo *Info,
                          VOID **BootImageHdrBuffer,
                          UINT32 *BootImageHdrSize)
{
  EFI_STATUS Status = EFI_SUCCESS;
  CHAR16 Pname[MAX_GPT_NAME_SIZE] = {0};

  StrnCpyS (Pname, ARRAY_SIZE (Pname),
            (CHAR16 *)L"boot", StrLen ((CHAR16 *)L"boot"));

  if (Info->MultiSlotBoot) {
    GUARD (StrnCatS (Pname, ARRAY_SIZE (Pname),
                     GetCurrentSlotSuffix ().Suffix,
                     StrLen (GetCurrentSlotSuffix ().Suffix)));
  }

  return LoadImageHeader (Pname, BootImageHdrBuffer, BootImageHdrSize);
}


STATIC UINT32
CalcVendorBootActualSize (CONST VOID *HdrBuf, UINT32 HdrVer)
{
  CONST vendor_boot_img_hdr_v3 *V3 = (CONST vendor_boot_img_hdr_v3 *)HdrBuf;
  CONST vendor_boot_img_hdr_v4 *V4 = (CONST vendor_boot_img_hdr_v4 *)HdrBuf;
  UINT32 Pg, Mask, Total, Part;

  if (HdrBuf == NULL || HdrVer < BOOT_HEADER_VERSION_THREE) {
    return 0U;
  }
  Pg = V3->page_size;
  if (Pg == 0U || Pg > BOOT_IMG_MAX_PAGE_SIZE || (Pg & (Pg - 1U)) != 0U) {
    return 0U;
  }
  Mask = Pg - 1U;
  Total = Pg;
  Part = ROUND_TO_PAGE (V3->vendor_ramdisk_size, Mask);
  if ((V3->vendor_ramdisk_size && !Part) || (Total > MAX_UINT32 - Part)) {
    return 0U;
  }
  Total += Part;
  Part = ROUND_TO_PAGE (V3->dtb_size, Mask);
  if ((V3->dtb_size && !Part) || (Total > MAX_UINT32 - Part)) {
    return 0U;
  }
  Total += Part;
  if (HdrVer >= BOOT_HEADER_VERSION_FOUR) {
    Part = ROUND_TO_PAGE (V4->VendorRamdiskTableSize, Mask);
    if ((V4->VendorRamdiskTableSize && !Part) || (Total > MAX_UINT32 - Part)) {
      return 0U;
    }
    Total += Part;
    Part = ROUND_TO_PAGE (V4->VendorBootconfigSize, Mask);
    if ((V4->VendorBootconfigSize && !Part) || (Total > MAX_UINT32 - Part)) {
      return 0U;
    }
    Total += Part;
  }
  return Total;
}

STATIC EFI_STATUS
LoadBootImageNoAuth (BootInfo *Info, UINT32 *PageSize, BOOLEAN *FastbootPath)
{
  EFI_STATUS Status = EFI_SUCCESS;
  VOID *ImageHdrBuffer = NULL;
  UINT32 ImageHdrSize = 0;
  UINT32 ImageSizeActual = 0;
  VOID *VendorImageHdrBuffer = NULL;
  UINT32 VendorImageHdrSize = 0;
  BOOLEAN BootIntoRecovery = FALSE;
  VOID *RecoveryImageHdrBuffer = NULL;
  UINT32 RecoveryImageHdrSize = 0;
  BOOLEAN BootImageLoaded = FALSE;
  /* In case of flashless LE devices images are already loaded and verified
   * by previous bootloaders, so just fill the BootInfo structure with
   * required parameters
   */
  if (Info->FlashlessBoot) {
    GUARD (LocateImageNoAuth (Info, PageSize));
    goto SkipImageVerification;
  }


  /** The Images[0].ImageBuffer would have been loaded with the boot image
   *  already if we are coming from fastboot boot path. Ignore loading it
   *  again.
   **/
  BootImageLoaded = (Info->Images[0].ImageBuffer != NULL) &&
                    (Info->Images[0].ImageSize > 0);
  *FastbootPath = BootImageLoaded;

  if (BootImageLoaded) {
    ImageHdrBuffer = Info->Images[0].ImageBuffer;
    ImageHdrSize = BOOT_IMG_MAX_PAGE_SIZE;
    if (!IsBootDevImage ()) {
      BootIntoRecovery = Info->BootIntoRecovery;
    }
  } else {
    Status = LoadImageHeader (Info->Pname, &ImageHdrBuffer, &ImageHdrSize);
    if (Status != EFI_SUCCESS ||
        ImageHdrBuffer ==  NULL) {
      DEBUG ((EFI_D_ERROR, "ERROR: Failed to load image header: %r\n", Status));
      return Status;
    } else if (ImageHdrSize < sizeof (boot_img_hdr)) {
      DEBUG ((EFI_D_ERROR,
              "ERROR: Invalid image header size: %u\n", ImageHdrSize));
      Status =  EFI_BAD_BUFFER_SIZE;
      goto ErrV3;
    }

    BootIntoRecovery = Info->BootIntoRecovery;
  }

  Info->HeaderVersion = ((boot_img_hdr *)(ImageHdrBuffer))->header_version;

  /* Additional vendor_boot image header needs be loaded for header
   * versions than 3. Consider both the headers for validation.
   */
  if (Info->HeaderVersion >= BOOT_HEADER_VERSION_THREE) {
    Status = LoadPartitionImageHeader (Info, (CHAR16 *)L"vendor_boot",
                                &VendorImageHdrBuffer, &VendorImageHdrSize);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
               "ERROR: Failed to load vendor_boot Image header: %r\n", Status));
        goto ErrV3;
    }
  }

  if (BootIntoRecovery &&
      IsRecoveryHasNoKernel ()) {
    Status = LoadPartitionImageHeader (Info, (CHAR16 *)L"recovery",
                      &RecoveryImageHdrBuffer, &RecoveryImageHdrSize);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR,
              "ERROR: Failed to load recovery image header: %r\n", Status));
      goto ErrRecV3;
    }
}

  /* Add check for boot image header, kernel page size,
   * and ensure kernel command line is terminate.
   */
  Status = CheckImageHeader (ImageHdrBuffer, ImageHdrSize,
                             VendorImageHdrBuffer, VendorImageHdrSize,
                             &ImageSizeActual, PageSize, BootIntoRecovery,
                             RecoveryImageHdrBuffer);
  if (Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "Invalid boot image header:%r\n", Status));
    goto Err;
  }

  if (!BootImageLoaded) {
    Status = LoadImage (Info->Pname, (VOID **)&(Info->Images[0].ImageBuffer),
                        ImageSizeActual, *PageSize);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR, "ERROR: Failed to load image from partition: %r\n",
              Status));
      goto Err;
    }

    Info->Images[0].Name = AllocateZeroPool (StrLen (Info->Pname) + 1);
    if (!Info->Images[0].Name) {
      Status = EFI_OUT_OF_RESOURCES;
      goto ErrImg;
    }
    UnicodeStrToAsciiStrS (Info->Pname, Info->Images[0].Name, StrLen (Info->Pname) + 1);
    Info->NumLoadedImages = 1;
  }

  Info->Images[0].ImageSize = ImageSizeActual;

SkipImageVerification:
  if (Info->HeaderVersion >= BOOT_HEADER_VERSION_THREE) {
    UINT64 TVb = GetTimerCountms ();
    UINT32 VbActual = CalcVendorBootActualSize (VendorImageHdrBuffer,
                                                Info->HeaderVersion);
    Status = NoAVBLoadPartitionImage (Info, (CHAR16 *)L"vendor_boot", VbActual);
    DEBUG ((EFI_D_WARN, "[PABL-TIME] vb=%lu\n", GetTimerCountms () - TVb));
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
               "ERROR: Failed to load vendor_boot Image : %r\n", Status));
      goto ErrImgName;
    }

    if (BootIntoRecovery &&
        IsRecoveryHasNoKernel ()) {
      Status = NoAVBLoadPartitionImage (Info, (CHAR16 *)L"recovery", 0U);

      if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
                "ERROR: Failed to load recovery Image: %r\n", Status));
        goto ErrRecImgName;
      }
    }
  }

  if ((Info->HasBootInitRamdisk) &&
     (Info->HeaderVersion >= BOOT_HEADER_VERSION_FOUR)) {
    UINT64 TIb = GetTimerCountms ();
    Status = NoAVBLoadPartitionImage (Info, (CHAR16 *)L"init_boot",
                                      Info->InitBootImageSizeActual);
    DEBUG ((EFI_D_WARN, "[PABL-TIME] ib=%lu\n", GetTimerCountms () - TIb));
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
               "ERROR: Failed to load init boot Image : %r\n", Status));
    }
  }

  return EFI_SUCCESS;

ErrRecImgName:
  if (Info->Images[1].Name) {
    FreePool (Info->Images[1].Name);
  }

  if (Info->Images[1].ImageBuffer) {
    FreePool (Info->Images[1].ImageBuffer);
  }
ErrImgName:
  if (!BootImageLoaded &&
      Info->Images[0].Name) {
    FreePool (Info->Images[0].Name);
  }
ErrImg:
  if (!BootImageLoaded &&
      Info->Images[0].ImageBuffer) {
    UINT32 ImageSize =
      ADD_OF (ROUND_TO_PAGE (ImageSizeActual, (*PageSize - 1)), *PageSize);
    FreePages (Info->Images[0].ImageBuffer,
               ALIGN_PAGES (ImageSize, ALIGNMENT_MASK_4KB));
  }
Err:
  if (RecoveryImageHdrBuffer) {
    FreePages (RecoveryImageHdrBuffer,
               ALIGN_PAGES (BOOT_IMG_MAX_PAGE_SIZE, ALIGNMENT_MASK_4KB));
  }
ErrRecV3:
  if (VendorImageHdrBuffer) {
    FreePages (VendorImageHdrBuffer,
               ALIGN_PAGES (BOOT_IMG_MAX_PAGE_SIZE, ALIGNMENT_MASK_4KB));
  }
ErrV3:
  if (!BootImageLoaded &&
      ImageHdrBuffer) {
    FreePages (ImageHdrBuffer,
               ALIGN_PAGES (BOOT_IMG_MAX_PAGE_SIZE, ALIGNMENT_MASK_4KB));
  }

  return Status;
}

STATIC EFI_STATUS
LoadImageNoAuth (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;
  CHAR16 Pname[MAX_GPT_NAME_SIZE];
  UINTN *ImgIdx = &Info->NumLoadedImages;
  UINT32 PageSize = 0;
  BOOLEAN FastbootPath;

  Status = LoadBootImageNoAuth (Info, &PageSize, &FastbootPath);
  if (Status != EFI_SUCCESS) {
    return Status;
  }

  /*load dt overlay when avb is disabled (skip if StockABL FDT supersedes it)*/
  if (!HasStockAblFdt ()) {
    UINT64 TDtbo = GetTimerCountms ();
    Status = NoAVBLoadReqImage (Info,
                   (VOID **)&(Info->Images[*ImgIdx].ImageBuffer),
                   (UINT32 *)&(Info->Images[*ImgIdx].ImageSize),
                   Pname, (CHAR16 *)L"dtbo", 0U);
    DEBUG ((EFI_D_WARN, "[PABL-TIME] dtbo=%lu\n", GetTimerCountms () - TDtbo));
  } else {
    DEBUG ((EFI_D_WARN, "[PABL-TIME] dtbo=0\n"));
    return EFI_SUCCESS;
  }
  if (Status == EFI_NO_MEDIA) {
      DEBUG ((EFI_D_INFO, "No dtbo partition is found, Skip dtbo\n"));
      if (Info->Images[*ImgIdx].ImageBuffer != NULL) {
        FreePool (Info->Images[*ImgIdx].ImageBuffer);
      }
  }
  else if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR,
                  "ERROR: Failed to load dtbo from partition: %r\n", Status));
      Status = EFI_LOAD_ERROR;
      goto Err;
  } else { /* EFI_SUCCESS */
    Info-> Images[*ImgIdx].Name = AllocateZeroPool (StrLen (Pname) + 1);
    if (!Info->Images[*ImgIdx].Name) {
      Status = EFI_OUT_OF_RESOURCES;
      goto Err;
    }

    UnicodeStrToAsciiStrS (Pname, Info->Images[*ImgIdx].Name, StrLen (Pname) + 1);
    ++(*ImgIdx);
  }

  return EFI_SUCCESS;

Err:
  /* Free all the Images' memory that was allocated */
  for (--(*ImgIdx); *ImgIdx; --(*ImgIdx)) {
    if (Info->Images[*ImgIdx].ImageBuffer != NULL) {
      FreePool (Info->Images[*ImgIdx].ImageBuffer);
    }
    if (Info->Images[*ImgIdx].Name != NULL) {
      FreePool (Info->Images[*ImgIdx].Name);
    }
  }

  /* Images[0] needs to be freed in a special way as it was allocated
   * using AllocPages(). Although, ignore if we are coming from a
   * fastboot boot path.
   */
  if (FastbootPath)
    goto err_out;

  if (Info->Images[0].ImageBuffer) {
    UINT32 ImageSize =
      ADD_OF (ROUND_TO_PAGE (Info->Images[0].ImageSize,
                             (PageSize - 1)), PageSize);

    FreePages (Info->Images[0].ImageBuffer,
               ALIGN_PAGES (ImageSize, ALIGNMENT_MASK_4KB));
  }

  if (Info->Images[0].Name) {
    FreePool (Info->Images[0].Name);
  }

err_out:
  return Status;
}

static UINT32 ParseFooterOsVersion (CONST CHAR8 *Ptr, UINTN Size);
static UINT32 ParseFooterSecPatch (CONST CHAR8 *Ptr, UINTN Size);

STATIC UINT32
ReadBe32 (CONST UINT8 *Buf)
{
  return ((UINT32)Buf[0] << 24) | ((UINT32)Buf[1] << 16) |
         ((UINT32)Buf[2] << 8)  | ((UINT32)Buf[3]);
}

STATIC UINT64
ReadBe64 (CONST UINT8 *Buf)
{
  return ((UINT64)Buf[0] << 56) | ((UINT64)Buf[1] << 48) |
         ((UINT64)Buf[2] << 40) | ((UINT64)Buf[3] << 32) |
         ((UINT64)Buf[4] << 24) | ((UINT64)Buf[5] << 16) |
         ((UINT64)Buf[6] << 8)  | ((UINT64)Buf[7]);
}

STATIC UINT32
ReadLe32 (CONST UINT8 *Buf)
{
  return ((UINT32)Buf[0])       | ((UINT32)Buf[1] << 8) |
         ((UINT32)Buf[2] << 16) | ((UINT32)Buf[3] << 24);
}

STATIC UINT64
ReadLe64 (CONST UINT8 *Buf)
{
  return (UINT64)ReadLe32 (Buf) | ((UINT64)ReadLe32 (Buf + 4U) << 32);
}

STATIC UINT8   mNoAvbVbhDigest[AVB_SHA256_DIGEST_SIZE];
STATIC UINT8   mNoAvbCmdlineDigest[AVB_SHA512_DIGEST_SIZE];
STATIC UINT32  mNoAvbCmdlineDigestLen = 0;
STATIC UINT32  mNoAvbVbmetaSize = 0;
STATIC UINT8   mNoAvbAlgorithmType = PABL_AVB_ALG_SHA256_RSA4096;
STATIC BOOLEAN mNoAvbHashtreeDisabled = FALSE;
STATIC BOOLEAN mNoAvbVerificationDisabled = FALSE;
STATIC BOOLEAN mNoAvbVbhValid = FALSE;

#define NO_AVB_OEM_DEFAULT_OS_VER   (15U << 14)
#define NO_AVB_OEM_DEFAULT_SPL      ((5U << 11) | ((2025U - 2000U) << 4) | 6U)
#define NO_AVB_VBMETA_READ_SIZE     (128U * 1024U)
#define NO_AVB_TAIL_READ_SIZE       (64U * 1024U)
#define NO_AVB_MAX_GPT_INTERVALS    512U
#define NO_AVB_MAX_LUN_GAP_BYTES    (2ULL * 1024ULL * 1024ULL)

typedef struct {
  UINT32  TotalSize;
  UINT64  AuthSize;
  UINT64  AuxSize;
  UINT32  AlgorithmType;
  UINT32  Flags;
  UINT64  HashOff;
  UINT64  HashSize;
  UINT64  PkAbsOff;
  UINT32  PkSize;
  UINT64  DescriptorsAbsOff;
  UINT64  DescriptorsSize;
  BOOLEAN HashOk;
} NO_AVB_AVB0_SLICE_HDR;

typedef struct {
  UINT64 FirstLba;
  UINT64 LastLba;
} NO_AVB_LBA_INTERVAL;

typedef struct {
  BOOLEAN Valid;
  BOOLEAN AllChainKeysMatch;
  BOOLEAN HashtreeDisabled;
  BOOLEAN VerificationDisabled;
  UINT8   AlgorithmType;
  UINT32  SliceCount;
  UINT32  TotalVbmetaSize;
  UINT32  CmdlineDigestLen;
  UINT32  ChainOsVersion;
  UINT32  ChainSecurityPatch;
  UINT8   VbhSha256[AVB_SHA256_DIGEST_SIZE];
  UINT8   CmdlineDigest[AVB_SHA512_DIGEST_SIZE];
  UINT8   RootDigest[AVB_SHA256_DIGEST_SIZE];
  CHAR8   SourceName[NO_AVB_ROT_SRC_MAX_LEN];
} NO_AVB_VBH_CALC_RESULT;

STATIC VOID
BytesToHexLower (
  IN  CONST UINT8 *In,
  IN  UINTN       InLen,
  OUT CHAR8       *Out,
  IN  UINTN       OutSize
  )
{
  STATIC CONST CHAR8 HexDigits[] = "0123456789abcdef";
  UINTN Idx;

  if ((Out == NULL) || (OutSize == 0)) {
    return;
  }

  Out[0] = '\0';
  if ((In == NULL) || (OutSize < ((InLen * 2U) + 1U))) {
    return;
  }

  for (Idx = 0; Idx < InLen; Idx++) {
    Out[Idx * 2U] = HexDigits[(In[Idx] >> 4) & 0x0FU];
    Out[Idx * 2U + 1U] = HexDigits[In[Idx] & 0x0FU];
  }
  Out[InLen * 2U] = '\0';
}

STATIC EFI_STATUS
ExtractAvb0PublicKey (
  IN  CONST UINT8 *Vbm,
  IN  UINTN       VbmSize,
  OUT CONST UINT8 **OutPkPtr,
  OUT UINT32      *OutPkLen
  )
{
  UINT64 AuthSize;
  UINT64 AuxSize;
  UINT64 PkOff;
  UINT64 PkSize;
  UINT64 AuxStart;

  if ((Vbm == NULL) || (OutPkPtr == NULL) || (OutPkLen == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  *OutPkPtr = NULL;
  *OutPkLen = 0;

  if ((VbmSize < 256U) || (CompareMem (Vbm, "AVB0", 4) != 0)) {
    return EFI_NOT_FOUND;
  }

  AuthSize = ReadBe64 (Vbm + 12);
  AuxSize = ReadBe64 (Vbm + 20);
  PkOff = ReadBe64 (Vbm + 64);
  PkSize = ReadBe64 (Vbm + 72);

  if (AuthSize > (UINT64)(VbmSize - 256U)) {
    return EFI_COMPROMISED_DATA;
  }
  AuxStart = 256ULL + AuthSize;
  if ((AuxStart > (UINT64)VbmSize) ||
      (AuxSize > ((UINT64)VbmSize - AuxStart)) ||
      (PkOff > AuxSize) ||
      (PkSize > (AuxSize - PkOff)) ||
      (PkSize == 0ULL) ||
      (PkSize > (UINT64)NO_AVB_MAX_OEM_PK_SIZE)) {
    return EFI_NOT_FOUND;
  }

  *OutPkPtr = Vbm + AuxStart + PkOff;
  *OutPkLen = (UINT32)PkSize;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
ReadPartitionRangeSafe (
  IN  CONST CHAR16 *PartName,
  IN  UINT64       Offset,
  IN  UINT32       ReqSize,
  OUT UINT8        *OutBuf,
  OUT UINT32       *OutReadBytes
  )
{
  EFI_STATUS            Status;
  PartiSelectFilter     HandleFilter;
  HandleInfo            HandleInfoList[2];
  UINT32                MaxHandles;
  UINT32                BlkIOAttrib;
  EFI_BLOCK_IO_PROTOCOL *BlkIo;
  UINT32                BlockSize;
  UINT64                PartBytes;
  UINT64                Avail;
  UINT32                ToRead;

  if ((PartName == NULL) || (PartName[0] == L'\0') ||
      (ReqSize == 0) || (OutBuf == NULL) || (OutReadBytes == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  *OutReadBytes = 0;

  BlkIOAttrib = BLK_IO_SEL_PARTITIONED_MBR |
                BLK_IO_SEL_PARTITIONED_GPT |
                BLK_IO_SEL_MEDIA_TYPE_NON_REMOVABLE |
                BLK_IO_SEL_MATCH_PARTITION_LABEL;
  ZeroMem (&HandleFilter, sizeof (HandleFilter));
  HandleFilter.PartitionLabel = (CHAR16 *)PartName;
  MaxHandles = ARRAY_SIZE (HandleInfoList);

  Status = GetBlkIOHandles (BlkIOAttrib, &HandleFilter, HandleInfoList, &MaxHandles);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (MaxHandles == 0) {
    return EFI_NOT_FOUND;
  }
  if (MaxHandles != 1) {
    return EFI_LOAD_ERROR;
  }

  BlkIo = HandleInfoList[0].BlkIo;
  if ((BlkIo == NULL) || (BlkIo->Media == NULL) || (BlkIo->Media->BlockSize == 0)) {
    return EFI_VOLUME_CORRUPTED;
  }

  BlockSize = BlkIo->Media->BlockSize;
  if (BlkIo->Media->LastBlock > (MAX_UINT64 / (UINT64)BlockSize) - 1ULL) {
    return EFI_BAD_BUFFER_SIZE;
  }
  PartBytes = (BlkIo->Media->LastBlock + 1ULL) * (UINT64)BlockSize;
  if ((Offset >= PartBytes) || ((Offset % BlockSize) != 0)) {
    return EFI_INVALID_PARAMETER;
  }

  Avail = PartBytes - Offset;
  ToRead = (Avail < (UINT64)ReqSize) ? (UINT32)Avail : ReqSize;
  ToRead = (ToRead / BlockSize) * BlockSize;
  if (ToRead < BlockSize) {
    return EFI_BAD_BUFFER_SIZE;
  }

  Status = BlkIo->ReadBlocks (BlkIo,
                              BlkIo->Media->MediaId,
                              Offset / BlockSize,
                              ToRead,
                              OutBuf);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  *OutReadBytes = ToRead;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
ParseAndVerifyAvb0Slice (
  IN  CONST UINT8           *Vbm,
  IN  UINTN                 VbmBufLen,
  OUT NO_AVB_AVB0_SLICE_HDR *OutHdr
  )
{
  UINT32 ReqVerMajor;
  UINT64 AuthSize;
  UINT64 AuxSize;
  UINT32 AlgType;
  UINT64 HashOff;
  UINT64 HashSize;
  UINT64 SigOff;
  UINT64 SigSize;
  UINT64 PkOff;
  UINT64 PkSize;
  UINT64 DescOff;
  UINT64 DescSize;
  UINT32 Flags;
  UINT64 TotalSize;
  UINT64 AuxStart;

  if ((Vbm == NULL) || (OutHdr == NULL) || (VbmBufLen < 256U)) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (OutHdr, sizeof (*OutHdr));

  if (CompareMem (Vbm, "AVB0", 4) != 0) {
    return EFI_NOT_FOUND;
  }

  ReqVerMajor = ReadBe32 (Vbm + 4U);
  if (ReqVerMajor != 1U) {
    return EFI_UNSUPPORTED;
  }

  AuthSize = ReadBe64 (Vbm + 12U);
  AuxSize  = ReadBe64 (Vbm + 20U);
  AlgType  = ReadBe32 (Vbm + 28U);
  HashOff  = ReadBe64 (Vbm + 32U);
  HashSize = ReadBe64 (Vbm + 40U);
  SigOff   = ReadBe64 (Vbm + 48U);
  SigSize  = ReadBe64 (Vbm + 56U);
  PkOff    = ReadBe64 (Vbm + 64U);
  PkSize   = ReadBe64 (Vbm + 72U);
  DescOff  = ReadBe64 (Vbm + 96U);
  DescSize = ReadBe64 (Vbm + 104U);
  Flags    = ReadBe32 (Vbm + 120U);

  if (((AuthSize & 63ULL) != 0ULL) || ((AuxSize & 63ULL) != 0ULL) ||
      (AuthSize > (UINT64)PABL_NO_AVB_VBH_MAX_SIZE) ||
      (AuxSize > (UINT64)PABL_NO_AVB_VBH_MAX_SIZE) ||
      (AlgType > PABL_AVB_ALG_MAX)) {
    return EFI_COMPROMISED_DATA;
  }

  AuxStart  = 256ULL + AuthSize;
  TotalSize = AuxStart + AuxSize;
  if ((TotalSize > (UINT64)VbmBufLen) ||
      (TotalSize > (UINT64)PABL_NO_AVB_VBH_MAX_SIZE) ||
      (HashOff > AuthSize) || (HashSize > (AuthSize - HashOff)) ||
      (SigOff > AuthSize) || (SigSize > (AuthSize - SigOff)) ||
      (PkOff > AuxSize) || (PkSize > (AuxSize - PkOff)) ||
      (PkSize > (UINT64)NO_AVB_MAX_OEM_PK_SIZE) ||
      (DescOff > AuxSize) || (DescSize > (AuxSize - DescOff))) {
    return EFI_COMPROMISED_DATA;
  }

  OutHdr->TotalSize         = (UINT32)TotalSize;
  OutHdr->AuthSize          = AuthSize;
  OutHdr->AuxSize           = AuxSize;
  OutHdr->AlgorithmType     = AlgType;
  OutHdr->Flags             = Flags;
  OutHdr->HashOff           = HashOff;
  OutHdr->HashSize          = HashSize;
  OutHdr->PkAbsOff          = AuxStart + PkOff;
  OutHdr->PkSize            = (UINT32)PkSize;
  OutHdr->DescriptorsAbsOff = AuxStart + DescOff;
  OutHdr->DescriptorsSize   = DescSize;

  if (AlgType == PABL_AVB_ALG_NONE) {
    OutHdr->HashOk = (HashSize == 0ULL) && (SigSize == 0ULL);
  } else if (!PablNoAvbAlgIsSha512 (AlgType)) {
    if (HashSize == AVB_SHA256_DIGEST_SIZE) {
      AvbSHA256Ctx Ctx;
      avb_sha256_init (&Ctx);
      avb_sha256_update (&Ctx, (CONST uint8_t *)Vbm, 256U);
      if (AuxSize > 0ULL) {
        avb_sha256_update (&Ctx, (CONST uint8_t *)(Vbm + AuxStart), (uint32_t)AuxSize);
      }
      OutHdr->HashOk =
        (CompareMem (avb_sha256_final (&Ctx), Vbm + 256ULL + HashOff,
                     AVB_SHA256_DIGEST_SIZE) == 0);
    }
  } else {
    if (HashSize == AVB_SHA512_DIGEST_SIZE) {
      AvbSHA512Ctx Ctx512;
      avb_sha512_init (&Ctx512);
      avb_sha512_update (&Ctx512, (CONST uint8_t *)Vbm, 256U);
      if (AuxSize > 0ULL) {
        avb_sha512_update (&Ctx512, (CONST uint8_t *)(Vbm + AuxStart), (uint32_t)AuxSize);
      }
      OutHdr->HashOk =
        (CompareMem (avb_sha512_final (&Ctx512), Vbm + 256ULL + HashOff,
                     AVB_SHA512_DIGEST_SIZE) == 0);
    }
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS
GetPartitionBlockIoAndSize (
  IN  CONST CHAR16          *PartName,
  OUT EFI_BLOCK_IO_PROTOCOL **OutBlkIo,
  OUT UINT64                *OutPartBytes
  )
{
  EFI_STATUS            Status;
  PartiSelectFilter     HandleFilter;
  HandleInfo            HandleInfoList[2];
  UINT32                MaxHandles;
  UINT32                BlkIOAttrib;
  EFI_BLOCK_IO_PROTOCOL *BlkIo;
  UINT32                BlockSize;

  if ((PartName == NULL) || (PartName[0] == L'\0') ||
      (OutBlkIo == NULL) || (OutPartBytes == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  *OutBlkIo = NULL;
  *OutPartBytes = 0;

  BlkIOAttrib = BLK_IO_SEL_PARTITIONED_MBR |
                BLK_IO_SEL_PARTITIONED_GPT |
                BLK_IO_SEL_MEDIA_TYPE_NON_REMOVABLE |
                BLK_IO_SEL_MATCH_PARTITION_LABEL;
  ZeroMem (&HandleFilter, sizeof (HandleFilter));
  HandleFilter.PartitionLabel = (CHAR16 *)PartName;
  MaxHandles = ARRAY_SIZE (HandleInfoList);

  Status = GetBlkIOHandles (BlkIOAttrib, &HandleFilter, HandleInfoList, &MaxHandles);
  if (EFI_ERROR (Status)) {
    return Status;
  }
  if (MaxHandles == 0) {
    return EFI_NOT_FOUND;
  }
  if (MaxHandles != 1) {
    return EFI_LOAD_ERROR;
  }

  BlkIo = HandleInfoList[0].BlkIo;
  if ((BlkIo == NULL) || (BlkIo->Media == NULL) ||
      (BlkIo->ReadBlocks == NULL) || (BlkIo->Media->BlockSize == 0)) {
    return EFI_VOLUME_CORRUPTED;
  }

  BlockSize = BlkIo->Media->BlockSize;
  if (BlkIo->Media->LastBlock > (MAX_UINT64 / (UINT64)BlockSize) - 1ULL) {
    return EFI_BAD_BUFFER_SIZE;
  }

  *OutBlkIo = BlkIo;
  *OutPartBytes = (BlkIo->Media->LastBlock + 1ULL) * (UINT64)BlockSize;
  return EFI_SUCCESS;
}

STATIC EFI_STATUS
ReadBlockIoBytesUnaligned (
  IN  EFI_BLOCK_IO_PROTOCOL *BlkIo,
  IN  UINT64                Offset,
  IN  UINT32                ReqSize,
  OUT UINT8                 *OutBuf
  )
{
  UINT32     BlockSize;
  UINT64     MediaBytes;
  UINT64     AlignedStart;
  UINT32     Lead;
  UINT64     AlignedBytes64;
  UINT32     AlignedBytes;
  UINT8      *Tmp;
  EFI_STATUS Status;

  if ((BlkIo == NULL) || (BlkIo->Media == NULL) || (BlkIo->ReadBlocks == NULL) ||
      (ReqSize == 0) || (OutBuf == NULL)) {
    return EFI_INVALID_PARAMETER;
  }

  BlockSize = BlkIo->Media->BlockSize;
  if ((BlockSize == 0) ||
      (BlkIo->Media->LastBlock > (MAX_UINT64 / (UINT64)BlockSize) - 1ULL)) {
    return EFI_VOLUME_CORRUPTED;
  }

  MediaBytes = (BlkIo->Media->LastBlock + 1ULL) * (UINT64)BlockSize;
  if ((Offset >= MediaBytes) || ((UINT64)ReqSize > (MediaBytes - Offset))) {
    return EFI_INVALID_PARAMETER;
  }

  AlignedStart = (Offset / (UINT64)BlockSize) * (UINT64)BlockSize;
  Lead = (UINT32)(Offset - AlignedStart);
  AlignedBytes64 = (((UINT64)Lead + (UINT64)ReqSize + (UINT64)BlockSize - 1ULL) /
                    (UINT64)BlockSize) * (UINT64)BlockSize;
  if ((AlignedBytes64 == 0ULL) ||
      (AlignedBytes64 > ((UINT64)PABL_NO_AVB_VBH_MAX_SIZE + (2ULL * (UINT64)BlockSize)))) {
    return EFI_BAD_BUFFER_SIZE;
  }
  AlignedBytes = (UINT32)AlignedBytes64;

  if ((Lead == 0U) && (AlignedBytes == ReqSize)) {
    return BlkIo->ReadBlocks (BlkIo,
                              BlkIo->Media->MediaId,
                              (EFI_LBA)(AlignedStart / (UINT64)BlockSize),
                              AlignedBytes,
                              OutBuf);
  }

  Tmp = AllocatePool (AlignedBytes);
  if (Tmp == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = BlkIo->ReadBlocks (BlkIo,
                              BlkIo->Media->MediaId,
                              (EFI_LBA)(AlignedStart / (UINT64)BlockSize),
                              AlignedBytes,
                              Tmp);
  if (!EFI_ERROR (Status)) {
    CopyMem (OutBuf, Tmp + Lead, ReqSize);
  }
  FreePool (Tmp);
  return Status;
}

STATIC BOOLEAN
GptEntryUtf16EqualsAscii (
  IN CONST UINT8 *Utf16LeBytes,
  IN UINTN       MaxChars,
  IN CONST CHAR8 *AsciiTarget
  )
{
  UINTN Idx;

  for (Idx = 0; Idx < MaxChars; Idx++) {
    UINT16 Ch = (UINT16)Utf16LeBytes[Idx * 2U] |
                ((UINT16)Utf16LeBytes[Idx * 2U + 1U] << 8);
    UINT8  Tc = (UINT8)AsciiTarget[Idx];
    if (Tc == 0U) {
      return (Ch == 0U);
    }
    if (Ch != (UINT16)Tc) {
      return FALSE;
    }
  }
  return (AsciiTarget[MaxChars] == '\0');
}

STATIC BOOLEAN
LbaRangeOverlapsAny (
  IN CONST NO_AVB_LBA_INTERVAL *Intervals,
  IN UINTN                     Count,
  IN UINT64                    FirstLba,
  IN UINT64                    LastLba
  )
{
  UINTN Idx;

  for (Idx = 0; Idx < Count; Idx++) {
    if ((FirstLba <= Intervals[Idx].LastLba) &&
        (LastLba >= Intervals[Idx].FirstLba)) {
      return TRUE;
    }
  }
  return FALSE;
}

/*
 * Dynamically locate a hidden top-level vbmeta image (such as vbmeta_a removed
 * from LUN4's GPT entry table to enter StockABL NO_AVB mode) by scanning
 * unallocated GPT LBA gaps on the whole-disk LUN containing boot_a/boot_b.
 */
STATIC EFI_STATUS
ReadTopLevelVbmetaFromLunGap (
  IN  UINT64                HintFirstLba,
  IN  CONST UINT8           *RefPk OPTIONAL,
  IN  UINT32                RefPkLen,
  OUT UINT8                 *OutBuf,
  IN  UINTN                 OutBufMax,
  OUT NO_AVB_AVB0_SLICE_HDR *OutHdr
  )
{
  EFI_HANDLE            *Handles = NULL;
  UINTN                 HandleCount = 0;
  UINTN                 HIdx;
  EFI_STATUS            Status;
  NO_AVB_LBA_INTERVAL   *Intervals = NULL;
  UINT8                 *FallbackBuf = NULL;
  NO_AVB_AVB0_SLICE_HDR FallbackHdr;
  BOOLEAN               HaveFallback = FALSE;
  BOOLEAN               FoundExact = FALSE;

  if ((OutBuf == NULL) || (OutHdr == NULL) || (OutBufMax < 4096U) ||
      (gBS == NULL) || (gBS->LocateHandleBuffer == NULL) ||
      (gBS->HandleProtocol == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (OutHdr, sizeof (*OutHdr));
  ZeroMem (&FallbackHdr, sizeof (FallbackHdr));

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid,
                                    NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL) || (HandleCount == 0)) {
    return EFI_NOT_FOUND;
  }

  Intervals = AllocateZeroPool (sizeof (NO_AVB_LBA_INTERVAL) * NO_AVB_MAX_GPT_INTERVALS);
  FallbackBuf = AllocateZeroPool (OutBufMax);
  if ((Intervals == NULL) || (FallbackBuf == NULL)) {
    if (Intervals != NULL) {
      FreePool (Intervals);
    }
    if (FallbackBuf != NULL) {
      FreePool (FallbackBuf);
    }
    FreePool (Handles);
    return EFI_OUT_OF_RESOURCES;
  }

  for (HIdx = 0; HIdx < HandleCount && !FoundExact; HIdx++) {
    EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
    UINT32                BlockSize;
    UINT8                 GptHdr[96];
    UINT64                FirstUsableLba;
    UINT64                LastUsableLba;
    UINT64                EntryLba;
    UINT32                NumEntries;
    UINT32                EntrySize;
    UINT64                EntriesBytes64;
    UINT8                 *EntriesBuf;
    UINTN                 UsedCount = 0;
    BOOLEAN               HasBootLunMarker = FALSE;
    UINT32                EIdx;

    if (EFI_ERROR (gBS->HandleProtocol (Handles[HIdx], &gEfiBlockIoProtocolGuid,
                                        (VOID **)&BlkIo)) ||
        (BlkIo == NULL) || (BlkIo->Media == NULL) ||
        (BlkIo->ReadBlocks == NULL) || BlkIo->Media->LogicalPartition) {
      continue;
    }

    BlockSize = BlkIo->Media->BlockSize;
    if ((BlockSize < 512U) || (BlockSize > 65536U) ||
        ((BlockSize & (BlockSize - 1U)) != 0U) ||
        (BlkIo->Media->LastBlock < 64ULL)) {
      continue;
    }

    if (EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo, (UINT64)BlockSize,
                                              sizeof (GptHdr), GptHdr)) ||
        (CompareMem (GptHdr, "EFI PART", 8) != 0)) {
      continue;
    }

    FirstUsableLba = ReadLe64 (GptHdr + 40U);
    LastUsableLba  = ReadLe64 (GptHdr + 48U);
    EntryLba       = ReadLe64 (GptHdr + 72U);
    NumEntries     = ReadLe32 (GptHdr + 80U);
    EntrySize      = ReadLe32 (GptHdr + 84U);

    if ((FirstUsableLba <= 1ULL) || (LastUsableLba < FirstUsableLba) ||
        (LastUsableLba > (UINT64)BlkIo->Media->LastBlock) ||
        (NumEntries == 0U) || (NumEntries > NO_AVB_MAX_GPT_INTERVALS) ||
        (EntrySize < 128U) || (EntrySize > 1024U) || ((EntrySize & 7U) != 0U)) {
      continue;
    }

    EntriesBytes64 = (UINT64)NumEntries * (UINT64)EntrySize;
    if (EntriesBytes64 > (512ULL * 1024ULL)) {
      continue;
    }

    EntriesBuf = AllocatePool ((UINTN)EntriesBytes64);
    if (EntriesBuf == NULL) {
      continue;
    }
    if (EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo,
                                              EntryLba * (UINT64)BlockSize,
                                              (UINT32)EntriesBytes64,
                                              EntriesBuf))) {
      FreePool (EntriesBuf);
      continue;
    }

    for (EIdx = 0; EIdx < NumEntries; EIdx++) {
      CONST UINT8 *Ent = EntriesBuf + ((UINTN)EIdx * (UINTN)EntrySize);
      BOOLEAN     TypeNonZero = FALSE;
      UINTN       BIdx;
      UINT64      PartFirst;
      UINT64      PartLast;

      for (BIdx = 0; BIdx < 16U; BIdx++) {
        if (Ent[BIdx] != 0U) {
          TypeNonZero = TRUE;
          break;
        }
      }
      if (!TypeNonZero) {
        continue;
      }

      PartFirst = ReadLe64 (Ent + 32U);
      PartLast  = ReadLe64 (Ent + 40U);
      if ((PartFirst == 0ULL) || (PartLast < PartFirst)) {
        continue;
      }

      if (GptEntryUtf16EqualsAscii (Ent + 56U, 36U, "boot_a") ||
          GptEntryUtf16EqualsAscii (Ent + 56U, 36U, "boot_b") ||
          GptEntryUtf16EqualsAscii (Ent + 56U, 36U, "vbmeta_b")) {
        HasBootLunMarker = TRUE;
      }

      if (UsedCount < NO_AVB_MAX_GPT_INTERVALS) {
        Intervals[UsedCount].FirstLba = PartFirst;
        Intervals[UsedCount].LastLba  = PartLast;
        UsedCount++;
      }
    }
    FreePool (EntriesBuf);

    if (!HasBootLunMarker || (UsedCount == 0U)) {
      continue;
    }

    /* Insertion-sort active GPT intervals by FirstLba ascending and merge. */
    {
      UINTN I, J, Merged = 0;
      for (I = 1; I < UsedCount; I++) {
        NO_AVB_LBA_INTERVAL Key = Intervals[I];
        J = I;
        while ((J > 0) && (Intervals[J - 1U].FirstLba > Key.FirstLba)) {
          Intervals[J] = Intervals[J - 1U];
          J--;
        }
        Intervals[J] = Key;
      }
      for (I = 0; I < UsedCount; I++) {
        if ((Merged == 0U) || (Intervals[I].FirstLba > (Intervals[Merged - 1U].LastLba + 1ULL))) {
          Intervals[Merged++] = Intervals[I];
        } else if (Intervals[I].LastLba > Intervals[Merged - 1U].LastLba) {
          Intervals[Merged - 1U].LastLba = Intervals[I].LastLba;
        }
      }
      UsedCount = Merged;
    }

    /* Check optional hint LBA from misc+0x3000 first if unallocated. */
    if ((HintFirstLba >= FirstUsableLba) && (HintFirstLba <= LastUsableLba)) {
      UINT64 HintBlocks = (4096U + BlockSize - 1U) / BlockSize;
      if (((HintFirstLba + HintBlocks - 1ULL) <= LastUsableLba) &&
          !LbaRangeOverlapsAny (Intervals, UsedCount, HintFirstLba,
                                HintFirstLba + HintBlocks - 1ULL)) {
        UINT64 AvailBytes = (LastUsableLba - HintFirstLba + 1ULL) * (UINT64)BlockSize;
        UINT32 ProbeBytes = (AvailBytes < (UINT64)OutBufMax) ? (UINT32)AvailBytes : (UINT32)OutBufMax;
        NO_AVB_AVB0_SLICE_HDR CandHdr;
        if (!EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo,
                                                   HintFirstLba * (UINT64)BlockSize,
                                                   ProbeBytes, OutBuf)) &&
            !EFI_ERROR (ParseAndVerifyAvb0Slice (OutBuf, ProbeBytes, &CandHdr)) &&
            CandHdr.HashOk && (CandHdr.PkSize > 0U) &&
            !LbaRangeOverlapsAny (Intervals, UsedCount, HintFirstLba,
                                  HintFirstLba + (((UINT64)CandHdr.TotalSize + BlockSize - 1ULL) / BlockSize) - 1ULL)) {
          if ((RefPk == NULL) || (RefPkLen == 0U) ||
              ((CandHdr.PkSize == RefPkLen) &&
               (CompareMem (OutBuf + CandHdr.PkAbsOff, RefPk, RefPkLen) == 0))) {
            *OutHdr = CandHdr;
            FoundExact = TRUE;
            break;
          }
          if (!HaveFallback) {
            CopyMem (FallbackBuf, OutBuf, CandHdr.TotalSize);
            FallbackHdr = CandHdr;
            HaveFallback = TRUE;
          }
        }
      }
    }

    /* Scan unallocated GPT gaps (4 KiB .. 2 MiB) on LUN4 for top-level AVB0. */
    {
      UINT64 Cursor = FirstUsableLba;
      UINTN  GIdx;
      for (GIdx = 0; GIdx <= UsedCount; GIdx++) {
        UINT64 GapStart = Cursor;
        UINT64 GapEnd = (GIdx < UsedCount)
                          ? ((Intervals[GIdx].FirstLba > 0ULL) ? (Intervals[GIdx].FirstLba - 1ULL) : 0ULL)
                          : LastUsableLba;
        if ((GIdx < UsedCount) && (Intervals[GIdx].FirstLba <= Cursor)) {
          if (Intervals[GIdx].LastLba >= Cursor) {
            Cursor = Intervals[GIdx].LastLba + 1ULL;
          }
          continue;
        }
        if ((GapEnd >= GapStart) && (GapStart >= FirstUsableLba) && (GapEnd <= LastUsableLba)) {
          UINT64 GapBytes = (GapEnd - GapStart + 1ULL) * (UINT64)BlockSize;
          if ((GapBytes >= 4096ULL) && (GapBytes <= NO_AVB_MAX_LUN_GAP_BYTES)) {
            UINT32 ProbeBytes = (GapBytes < (UINT64)OutBufMax) ? (UINT32)GapBytes : (UINT32)OutBufMax;
            NO_AVB_AVB0_SLICE_HDR CandHdr;
            if (!EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo,
                                                       GapStart * (UINT64)BlockSize,
                                                       ProbeBytes, OutBuf)) &&
                (CompareMem (OutBuf, "AVB0", 4) == 0) &&
                !EFI_ERROR (ParseAndVerifyAvb0Slice (OutBuf, ProbeBytes, &CandHdr)) &&
                CandHdr.HashOk && (CandHdr.PkSize > 0U)) {
              if ((RefPk != NULL) && (RefPkLen > 0U) &&
                  (CandHdr.PkSize == RefPkLen) &&
                  (CompareMem (OutBuf + CandHdr.PkAbsOff, RefPk, RefPkLen) == 0)) {
                *OutHdr = CandHdr;
                FoundExact = TRUE;
                break;
              }
              if (!HaveFallback) {
                CopyMem (FallbackBuf, OutBuf, CandHdr.TotalSize);
                FallbackHdr = CandHdr;
                HaveFallback = TRUE;
              }
            }
          }
        }
        if (GIdx < UsedCount) {
          Cursor = Intervals[GIdx].LastLba + 1ULL;
        }
      }
    }
  }

  if (!FoundExact && HaveFallback) {
    CopyMem (OutBuf, FallbackBuf, FallbackHdr.TotalSize);
    *OutHdr = FallbackHdr;
    FoundExact = TRUE;
  }

  FreePool (FallbackBuf);
  FreePool (Intervals);
  FreePool (Handles);
  return FoundExact ? EFI_SUCCESS : EFI_NOT_FOUND;
}

STATIC EFI_STATUS
ReadTopLevelVbmetaForSlot (
  IN  UINT8                 SlotIndex,
  IN  UINT64                HoleHintLba,
  OUT UINT8                 *OutBuf,
  IN  UINTN                 OutBufMax,
  OUT NO_AVB_AVB0_SLICE_HDR *OutHdr,
  OUT BOOLEAN               *OutFromLunHole OPTIONAL
  )
{
  CONST CHAR16          *PartName;
  EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
  UINT64                PartBytes = 0;

  if ((OutBuf == NULL) || (OutHdr == NULL) || (OutBufMax < 4096U)) {
    return EFI_INVALID_PARAMETER;
  }
  if (OutFromLunHole != NULL) {
    *OutFromLunHole = FALSE;
  }

  PartName = (SlotIndex == 0U) ? L"vbmeta_a"
           : (SlotIndex == 1U) ? L"vbmeta_b"
                               : L"vbmeta";

  if (!EFI_ERROR (GetPartitionBlockIoAndSize (PartName, &BlkIo, &PartBytes)) &&
      (PartBytes >= 256ULL)) {
    UINT32 ToRead = (PartBytes < (UINT64)OutBufMax) ? (UINT32)PartBytes : (UINT32)OutBufMax;
    if (!EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo, 0ULL, ToRead, OutBuf)) &&
        !EFI_ERROR (ParseAndVerifyAvb0Slice (OutBuf, ToRead, OutHdr)) &&
        OutHdr->HashOk) {
      return EFI_SUCCESS;
    }
  }

  if (SlotIndex == 0U) {
    UINT8                 *RefBuf = AllocateZeroPool (NO_AVB_VBMETA_READ_SIZE);
    NO_AVB_AVB0_SLICE_HDR RefHdr;
    CONST UINT8           *RefPk = NULL;
    UINT32                RefPkLen = 0;
    EFI_STATUS            GapStatus;

    ZeroMem (&RefHdr, sizeof (RefHdr));
    if (RefBuf != NULL) {
      EFI_BLOCK_IO_PROTOCOL *RefBlkIo = NULL;
      UINT64                RefPartBytes = 0;
      if (!EFI_ERROR (GetPartitionBlockIoAndSize (L"vbmeta_b", &RefBlkIo, &RefPartBytes)) &&
          (RefPartBytes >= 256ULL)) {
        UINT32 RefRead = (RefPartBytes < (UINT64)NO_AVB_VBMETA_READ_SIZE)
                           ? (UINT32)RefPartBytes
                           : (UINT32)NO_AVB_VBMETA_READ_SIZE;
        if (!EFI_ERROR (ReadBlockIoBytesUnaligned (RefBlkIo, 0ULL, RefRead, RefBuf)) &&
            !EFI_ERROR (ParseAndVerifyAvb0Slice (RefBuf, RefRead, &RefHdr)) &&
            RefHdr.HashOk && (RefHdr.PkSize > 0U)) {
          RefPk = RefBuf + RefHdr.PkAbsOff;
          RefPkLen = RefHdr.PkSize;
        }
      }
    }

    GapStatus = ReadTopLevelVbmetaFromLunGap (HoleHintLba, RefPk, RefPkLen,
                                              OutBuf, OutBufMax, OutHdr);
    if (RefBuf != NULL) {
      FreePool (RefBuf);
    }
    if (!EFI_ERROR (GapStatus)) {
      if (OutFromLunHole != NULL) {
        *OutFromLunHole = TRUE;
      }
      return EFI_SUCCESS;
    }
  }

  return EFI_NOT_FOUND;
}

EFI_STATUS
ResolveNoAvbOemPublicKey (
  OUT UINT8   *OutPkBuf OPTIONAL,
  IN  UINTN   OutPkBufSize,
  OUT UINT32  *OutPkLen,
  OUT CHAR8   *OutSourceName,
  IN  UINTN   OutSourceNameSize
  )
{
  STATIC CONST CHAR16 * CONST FallbackSlotA[] = {
    L"vbmeta_system_a",
    L"vbmeta_system_b",
    L"vbmeta",
    L"vbmeta_system",
  };
  STATIC CONST CHAR16 * CONST FallbackSlotB[] = {
    L"vbmeta_system_b",
    L"vbmeta_system_a",
    L"vbmeta",
    L"vbmeta_system",
  };
  STATIC CONST CHAR16 * CONST FallbackSingle[] = {
    L"vbmeta",
    L"vbmeta_system",
    L"vbmeta_b",
    L"vbmeta_a",
    L"vbmeta_system_a",
    L"vbmeta_system_b",
  };
  CONST CHAR16 * CONST *Candidates = FallbackSingle;
  UINTN        CandidateCount = ARRAY_SIZE (FallbackSingle);
  Slot         CurSlot;
  UINT8        PrimarySlot = 0xFFU;
  UINT8        SecondarySlot = 0xFFU;
  UINT8        *Buf;
  UINTN        Idx;
  EFI_STATUS   Status;

  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return EFI_UNSUPPORTED;
  }
  if (OutPkLen == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *OutPkLen = 0;
  if ((OutSourceName != NULL) && (OutSourceNameSize > 0)) {
    OutSourceName[0] = '\0';
  }

  CurSlot = GetCurrentSlotSuffix ();
  if (StrCmp (CurSlot.Suffix, L"_a") == 0) {
    PrimarySlot = 0U;
    SecondarySlot = 1U;
    Candidates = FallbackSlotA;
    CandidateCount = ARRAY_SIZE (FallbackSlotA);
  } else if (StrCmp (CurSlot.Suffix, L"_b") == 0) {
    PrimarySlot = 1U;
    SecondarySlot = 0U;
    Candidates = FallbackSlotB;
    CandidateCount = ARRAY_SIZE (FallbackSlotB);
  }

  Buf = AllocateZeroPool (NO_AVB_VBMETA_READ_SIZE);
  if (Buf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  /* Prioritize top-level vbmeta_<active> then vbmeta_<other> (including LUN4 GPT hole)
   * so verifiedBootKey matches AOSP libavb top-level validate_vbmeta_public_key(). */
  if (PrimarySlot < 2U) {
    UINT8 TrySlots[2];
    UINTN SIdx;

    TrySlots[0] = PrimarySlot;
    TrySlots[1] = SecondarySlot;
    for (SIdx = 0; SIdx < 2U; SIdx++) {
      NO_AVB_AVB0_SLICE_HDR TopHdr;
      BOOLEAN               FromHole = FALSE;

      if (!EFI_ERROR (ReadTopLevelVbmetaForSlot (TrySlots[SIdx], 0ULL, Buf,
                                                 NO_AVB_VBMETA_READ_SIZE,
                                                 &TopHdr, &FromHole)) &&
          (TopHdr.PkSize > 0U)) {
        if (OutPkBuf != NULL) {
          if (OutPkBufSize < (UINTN)TopHdr.PkSize) {
            FreePool (Buf);
            return EFI_BUFFER_TOO_SMALL;
          }
          CopyMem (OutPkBuf, Buf + TopHdr.PkAbsOff, TopHdr.PkSize);
        }
        *OutPkLen = TopHdr.PkSize;
        if ((OutSourceName != NULL) && (OutSourceNameSize > 0)) {
          CONST CHAR8 *Src = (TrySlots[SIdx] == 0U)
                               ? (FromHole ? "vbmeta_a(lun4-hole)" : "vbmeta_a")
                               : "vbmeta_b";
          AsciiStrCpyS (OutSourceName, OutSourceNameSize, Src);
        }
        FreePool (Buf);
        return EFI_SUCCESS;
      }
    }
  }

  Status = EFI_NOT_FOUND;
  for (Idx = 0; Idx < CandidateCount; Idx++) {
    UINT32      ReadBytes = 0;
    CONST UINT8 *PkPtr = NULL;
    UINT32      PkLen = 0;

    if (EFI_ERROR (ReadPartitionRangeSafe (Candidates[Idx], 0,
                                           NO_AVB_VBMETA_READ_SIZE,
                                           Buf, &ReadBytes))) {
      continue;
    }

    if (EFI_ERROR (ExtractAvb0PublicKey (Buf, ReadBytes, &PkPtr, &PkLen))) {
      continue;
    }

    if (OutPkBuf != NULL) {
      if (OutPkBufSize < (UINTN)PkLen) {
        Status = EFI_BUFFER_TOO_SMALL;
        break;
      }
      CopyMem (OutPkBuf, PkPtr, PkLen);
    }

    *OutPkLen = PkLen;
    if ((OutSourceName != NULL) && (OutSourceNameSize > 0)) {
      UnicodeStrToAsciiStrS (Candidates[Idx], OutSourceName, OutSourceNameSize);
    }
    Status = EFI_SUCCESS;
    break;
  }

  FreePool (Buf);
  return Status;
}

STATIC VOID
ComputePublicKeyAndRotSha256 (
  IN  CONST UINT8 *PkPtr,
  IN  UINT32      PkLen,
  OUT UINT8       *OutPkSha256,
  OUT UINT8       *OutRotSha256
  )
{
  AvbSHA256Ctx Ctx;
  UINT8        UnlockedFlag = 0;

  if ((PkPtr == NULL) || (PkLen == 0)) {
    if (OutPkSha256 != NULL) {
      ZeroMem (OutPkSha256, AVB_SHA256_DIGEST_SIZE);
    }
    if (OutRotSha256 != NULL) {
      ZeroMem (OutRotSha256, AVB_SHA256_DIGEST_SIZE);
    }
    return;
  }

  if (OutPkSha256 != NULL) {
    avb_sha256_init (&Ctx);
    avb_sha256_update (&Ctx, (CONST uint8_t *)PkPtr, (size_t)PkLen);
    CopyMem (OutPkSha256, avb_sha256_final (&Ctx), AVB_SHA256_DIGEST_SIZE);
  }

  if (OutRotSha256 != NULL) {
    avb_sha256_init (&Ctx);
    avb_sha256_update (&Ctx, (CONST uint8_t *)PkPtr, (size_t)PkLen);
    avb_sha256_update (&Ctx, &UnlockedFlag, sizeof (UnlockedFlag));
    CopyMem (OutRotSha256, avb_sha256_final (&Ctx), AVB_SHA256_DIGEST_SIZE);
  }
}

STATIC VOID
ParseAvb0MetadataFromSlice (
  IN  CONST UINT8 *Vbm,
  IN  UINTN       VbmSize,
  OUT UINT8       *OutPkBuf OPTIONAL,
  IN  UINTN       OutPkBufSize,
  OUT UINT32      *OutPkLen OPTIONAL,
  OUT UINT8       *OutPkSha256 OPTIONAL,
  OUT UINT32      *OutOsVer OPTIONAL,
  OUT UINT32      *OutSpl OPTIONAL,
  OUT UINT8       *OutVbhDigest OPTIONAL,
  OUT UINT32      *OutVbmetaSize OPTIONAL
  )
{
  CONST UINT8 *PkPtr = NULL;
  UINT32      PkLen = 0;
  CONST CHAR8 *PropVal = NULL;
  size_t      PropSize = 0;

  if ((Vbm == NULL) || (VbmSize < 256U) || (CompareMem (Vbm, "AVB0", 4) != 0)) {
    return;
  }

  if (!EFI_ERROR (ExtractAvb0PublicKey (Vbm, VbmSize, &PkPtr, &PkLen))) {
    if ((OutPkBuf != NULL) && (OutPkBufSize >= (UINTN)PkLen)) {
      CopyMem (OutPkBuf, PkPtr, PkLen);
    }
    if (OutPkLen != NULL) {
      *OutPkLen = PkLen;
    }
    if (OutPkSha256 != NULL) {
      ComputePublicKeyAndRotSha256 (PkPtr, PkLen, OutPkSha256, NULL);
    }
  }

  PropVal = avb_property_lookup ((CONST uint8_t *)Vbm,
                                 (size_t)VbmSize,
                                 "com.android.build.boot.os_version",
                                 0,
                                 &PropSize);
  if ((PropVal != NULL) && (PropSize > 0) && (OutOsVer != NULL)) {
    *OutOsVer = ParseFooterOsVersion (PropVal, PropSize);
  }

  PropVal = avb_property_lookup ((CONST uint8_t *)Vbm,
                                 (size_t)VbmSize,
                                 "com.android.build.boot.security_patch",
                                 0,
                                 &PropSize);
  if ((PropVal != NULL) && (PropSize > 0) && (OutSpl != NULL)) {
    *OutSpl = ParseFooterSecPatch (PropVal, PropSize);
  }

  if (OutVbhDigest != NULL) {
    AvbSHA256Ctx VbhCtx;
    avb_sha256_init (&VbhCtx);
    avb_sha256_update (&VbhCtx, (CONST uint8_t *)Vbm, (size_t)VbmSize);
    CopyMem (OutVbhDigest, avb_sha256_final (&VbhCtx), AVB_SHA256_DIGEST_SIZE);
  }
  if (OutVbmetaSize != NULL) {
    *OutVbmetaSize = (UINT32)VbmSize;
  }
}

STATIC VOID
InspectBootBufferAvb (
  IN  CONST VOID  *BootBuf,
  IN  UINTN       BootSize,
  OUT BOOLEAN     *OutHasAvbFtr,
  OUT UINT8       *OutBootPkBuf OPTIONAL,
  IN  UINTN       OutBootPkBufSize,
  OUT UINT32      *OutBootPkLen,
  OUT UINT8       *OutBootPkSha256,
  OUT UINT32      *OutFtrOsVer,
  OUT UINT32      *OutFtrSpl,
  OUT UINT32      *OutHdrOsVer,
  OUT UINT32      *OutHdrSpl,
  OUT UINT8       *OutVbhDigest OPTIONAL,
  OUT UINT32      *OutVbmetaSize OPTIONAL
  )
{
  CONST UINT8 *Bytes = (CONST UINT8 *)BootBuf;

  *OutHasAvbFtr = FALSE;
  *OutBootPkLen = 0;
  ZeroMem (OutBootPkSha256, AVB_SHA256_DIGEST_SIZE);
  *OutFtrOsVer = 0;
  *OutFtrSpl = 0;
  *OutHdrOsVer = 0;
  *OutHdrSpl = 0;

  if ((Bytes == NULL) || (BootSize == 0)) {
    return;
  }

  if ((BootSize >= sizeof (boot_img_hdr_v3)) &&
      (((CONST boot_img_hdr *)Bytes)->header_version >= BOOT_HEADER_VERSION_THREE)) {
    UINT32 OsVerRaw = ((CONST boot_img_hdr_v3 *)Bytes)->os_version;
    if (OsVerRaw != 0) {
      *OutHdrOsVer = (OsVerRaw >> 11) & 0x1FFFFFU;
      *OutHdrSpl = OsVerRaw & 0x7FFU;
    }
  }

  if (BootSize >= 64U) {
    CONST UINT8 *Footer = Bytes + BootSize - 64U;
    if (CompareMem (Footer, "AVBf", 4) == 0) {
      UINT64 VbmetaOff = ReadBe64 (Footer + 20);
      UINT64 VbmetaSize = ReadBe64 (Footer + 28);
      if ((VbmetaOff < (UINT64)BootSize) &&
          (VbmetaSize >= 256ULL) &&
          (VbmetaSize <= ((UINT64)BootSize - VbmetaOff))) {
        CONST UINT8 *Vbm = Bytes + VbmetaOff;
        if (CompareMem (Vbm, "AVB0", 4) == 0) {
          *OutHasAvbFtr = TRUE;
          ParseAvb0MetadataFromSlice (Vbm,
                                      (UINTN)VbmetaSize,
                                      OutBootPkBuf,
                                      OutBootPkBufSize,
                                      OutBootPkLen,
                                      OutBootPkSha256,
                                      OutFtrOsVer,
                                      OutFtrSpl,
                                      OutVbhDigest,
                                      OutVbmetaSize);
        }
      }
    }
  }
}

STATIC VOID
ComputeStandardAvb2VbhForNoAvb (
  IN  CONST BootInfo         *Info OPTIONAL,
  IN  CONST VOID             *OrigBootBuf OPTIONAL,
  IN  UINTN                  OrigBootSize,
  IN  BOOLEAN                UseRealOrange,
  IN  BOOLEAN                HaveBootAvbFtr,
  IN  CONST UINT8            *BootAvbDigest32 OPTIONAL,
  IN  UINT32                 BootAvbSize,
  IN  UINT32                 FallbackOsVer,
  IN  UINT32                 FallbackSpl,
  OUT NO_AVB_VBH_CALC_RESULT *OutRes
  );

STATIC VOID
InspectTrailingBootAvbOnDisk (
  OUT BOOLEAN *OutHasAvbFtr,
  OUT UINT8   *OutBootPkBuf OPTIONAL,
  IN  UINTN   OutBootPkBufSize,
  OUT UINT32  *OutBootPkLen,
  OUT UINT8   *OutBootPkSha256,
  OUT UINT32  *OutFtrOsVer,
  OUT UINT32  *OutFtrSpl,
  OUT UINT32  *OutHdrOsVer,
  OUT UINT32  *OutHdrSpl,
  OUT UINT8   *OutVbhDigest OPTIONAL,
  OUT UINT32  *OutVbmetaSize OPTIONAL
  )
{
  CHAR16                  BootPartName[MAX_GPT_NAME_SIZE];
  PABL_TRAILING_BOOT_META Meta;
  UINT8                   *Buf;
  UINT32                  ReadBytes = 0;
  UINT64                  TailWinStart;
  UINT64                  TailWinEnd;
  UINT64                  PayloadEnd;
  UINT64                  FooterRelOff;

  *OutHasAvbFtr = FALSE;
  *OutBootPkLen = 0;
  ZeroMem (OutBootPkSha256, AVB_SHA256_DIGEST_SIZE);
  *OutFtrOsVer = 0;
  *OutFtrSpl = 0;
  *OutHdrOsVer = 0;
  *OutHdrSpl = 0;
  if (OutVbmetaSize != NULL) {
    *OutVbmetaSize = 0;
  }

  ZeroMem (BootPartName, sizeof (BootPartName));
  if (EFI_ERROR (ResolveBootPartitionForSlot (NULL, BootPartName,
                                              ARRAY_SIZE (BootPartName))) ||
      EFI_ERROR (ReadTrailingBootMeta (BootPartName, &Meta)) ||
      (Meta.PayloadSize < BOOT_IMG_MAX_PAGE_SIZE)) {
    return;
  }

  Buf = AllocateZeroPool (NO_AVB_TAIL_READ_SIZE);
  if (Buf == NULL) {
    return;
  }

  if (!EFI_ERROR (ReadPartitionRangeSafe (BootPartName, Meta.PayloadOffset,
                                          BOOT_IMG_MAX_PAGE_SIZE,
                                          Buf, &ReadBytes)) &&
      (ReadBytes >= sizeof (boot_img_hdr_v3)) &&
      (((CONST boot_img_hdr *)Buf)->header_version >= BOOT_HEADER_VERSION_THREE)) {
    UINT32 OsVerRaw = ((CONST boot_img_hdr_v3 *)Buf)->os_version;
    if (OsVerRaw != 0) {
      *OutHdrOsVer = (OsVerRaw >> 11) & 0x1FFFFFU;
      *OutHdrSpl = OsVerRaw & 0x7FFU;
    }
  }

  PayloadEnd = Meta.PayloadOffset + Meta.PayloadSize;
  TailWinEnd = (PayloadEnd + (UINT64)BOOT_IMG_MAX_PAGE_SIZE - 1ULL) &
               ~((UINT64)BOOT_IMG_MAX_PAGE_SIZE - 1ULL);
  TailWinStart = (TailWinEnd > (UINT64)NO_AVB_TAIL_READ_SIZE)
                     ? (TailWinEnd - (UINT64)NO_AVB_TAIL_READ_SIZE)
                     : Meta.PayloadOffset;
  TailWinStart &= ~((UINT64)BOOT_IMG_MAX_PAGE_SIZE - 1ULL);
  if (TailWinStart < Meta.PayloadOffset) {
    TailWinStart = Meta.PayloadOffset;
  }

  if (!EFI_ERROR (ReadPartitionRangeSafe (BootPartName, TailWinStart,
                                          NO_AVB_TAIL_READ_SIZE,
                                          Buf, &ReadBytes))) {
    FooterRelOff = PayloadEnd - 64ULL - TailWinStart;
    if ((FooterRelOff + 64ULL) <= (UINT64)ReadBytes) {
      CONST UINT8 *Footer = Buf + FooterRelOff;
      if (CompareMem (Footer, "AVBf", 4) == 0) {
        UINT64 VbmetaOff = ReadBe64 (Footer + 20);
        UINT64 VbmetaSize = ReadBe64 (Footer + 28);
        if ((VbmetaOff < Meta.PayloadSize) &&
            (VbmetaSize >= 256ULL) &&
            (VbmetaSize <= (Meta.PayloadSize - VbmetaOff)) &&
            (VbmetaSize <= (UINT64)NO_AVB_TAIL_READ_SIZE)) {
          UINT64 VbmAbs = Meta.PayloadOffset + VbmetaOff;
          if ((VbmAbs >= TailWinStart) &&
              ((VbmAbs - TailWinStart + VbmetaSize) <= (UINT64)ReadBytes)) {
            CONST UINT8 *Vbm = Buf + (VbmAbs - TailWinStart);
            if (CompareMem (Vbm, "AVB0", 4) == 0) {
              *OutHasAvbFtr = TRUE;
              ParseAvb0MetadataFromSlice (Vbm,
                                          (UINTN)VbmetaSize,
                                          OutBootPkBuf,
                                          OutBootPkBufSize,
                                          OutBootPkLen,
                                          OutBootPkSha256,
                                          OutFtrOsVer,
                                          OutFtrSpl,
                                          OutVbhDigest,
                                          OutVbmetaSize);
            }
          } else {
            UINT64 VbmAligned = VbmAbs & ~((UINT64)BOOT_IMG_MAX_PAGE_SIZE - 1ULL);
            UINT64 Shift = VbmAbs - VbmAligned;
            UINT32 Need = (UINT32)MIN ((UINT64)NO_AVB_TAIL_READ_SIZE,
                                       ((Shift + VbmetaSize + 4095ULL) & ~4095ULL));
            if (!EFI_ERROR (ReadPartitionRangeSafe (BootPartName, VbmAligned,
                                                    Need, Buf, &ReadBytes)) &&
                ((Shift + VbmetaSize) <= (UINT64)ReadBytes)) {
              CONST UINT8 *Vbm = Buf + Shift;
              if (CompareMem (Vbm, "AVB0", 4) == 0) {
                *OutHasAvbFtr = TRUE;
                ParseAvb0MetadataFromSlice (Vbm,
                                            (UINTN)VbmetaSize,
                                            OutBootPkBuf,
                                            OutBootPkBufSize,
                                            OutBootPkLen,
                                            OutBootPkSha256,
                                            OutFtrOsVer,
                                            OutFtrSpl,
                                            OutVbhDigest,
                                            OutVbmetaSize);
              }
            }
          }
        }
      }
    }
  }

  FreePool (Buf);
}

STATIC VOID
SelectNoAvbOsVerAndSpl (
  IN  BOOLEAN FromOemPartition,
  IN  BOOLEAN BootPkMatchesOem,
  IN  UINT32  FtrOsVer,
  IN  UINT32  FtrSpl,
  IN  UINT32  HdrOsVer,
  IN  UINT32  HdrSpl,
  OUT UINT32  *OutOsVer,
  OUT UINT32  *OutSpl
  )
{
  UINT32 OsVer = FtrOsVer;
  UINT32 Spl = FtrSpl;

  if ((OsVer == 0) || (Spl == 0)) {
    if (!FromOemPartition || BootPkMatchesOem) {
      if (OsVer == 0) {
        OsVer = HdrOsVer;
      }
      if (Spl == 0) {
        Spl = HdrSpl;
      }
    }
    if (OsVer == 0) {
      OsVer = NO_AVB_OEM_DEFAULT_OS_VER;
    }
    if (Spl == 0) {
      Spl = NO_AVB_OEM_DEFAULT_SPL;
    }
  }

  *OutOsVer = OsVer;
  *OutSpl = Spl;
}

EFI_STATUS
InspectNoAvbOemRot (
  IN  CONST VOID          *BootBuf OPTIONAL,
  IN  UINTN               BootSize,
  OUT NO_AVB_OEM_ROT_INFO *OutInfo
  )
{
  STATIC CONST UINT8 FallbackPk[32] = {
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A
  };
  UINT8                  *OemPkBuf;
  UINT8                  *BootPkBuf;
  UINT32                 OemPkLen = 0;
  UINT32                 BootPkLen = 0;
  UINT8                  BootPkSha256[32];
  UINT8                  BootAvbDigest[32];
  UINT32                 BootVbmSize = 0;
  BOOLEAN                HasAvbFtr = FALSE;
  UINT32                 FtrOsVer = 0;
  UINT32                 FtrSpl = 0;
  UINT32                 HdrOsVer = 0;
  UINT32                 HdrSpl = 0;
  NO_AVB_VBH_CALC_RESULT VbhRes;

  if (OutInfo == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  ZeroMem (OutInfo, sizeof (*OutInfo));
  ZeroMem (BootAvbDigest, sizeof (BootAvbDigest));
  ZeroMem (&VbhRes, sizeof (VbhRes));
  OutInfo->IsUnlocked = IsUnlocked ();
  OutInfo->Avb2Mode = IsAvb2ModeDetected ();
  OutInfo->Avb2PassthroughActive = IsAvb2PassthroughActive ();
  OutInfo->NoAvbOrangeActive = IsNoAvbRealOrangeActive ();

  if (OutInfo->Avb2Mode) {
    AsciiStrCpyS (OutInfo->SourceName, sizeof (OutInfo->SourceName),
                  "stock-abl-avb2");
    return EFI_SUCCESS;
  }
  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    AsciiStrCpyS (OutInfo->SourceName, sizeof (OutInfo->SourceName),
                  "noavb-unsupported");
    return EFI_SUCCESS;
  }

  OemPkBuf = AllocateZeroPool (NO_AVB_MAX_OEM_PK_SIZE);
  BootPkBuf = AllocateZeroPool (NO_AVB_MAX_OEM_PK_SIZE);
  if ((OemPkBuf == NULL) || (BootPkBuf == NULL)) {
    if (OemPkBuf != NULL) {
      FreePool (OemPkBuf);
    }
    if (BootPkBuf != NULL) {
      FreePool (BootPkBuf);
    }
    return EFI_OUT_OF_RESOURCES;
  }

  if (OutInfo->NoAvbOrangeActive) {
    UINT8        UnlockedFlag = 1U;
    AvbSHA256Ctx RotCtx;

    OutInfo->FromOemPartition = FALSE;
    OutInfo->HasPublicKey = TRUE;
    OutInfo->PublicKeyLen = 0;
    ZeroMem (OutInfo->PublicKeySha256, sizeof (OutInfo->PublicKeySha256));
    AsciiStrCpyS (OutInfo->SourceName, sizeof (OutInfo->SourceName),
                  "orange-unlocked");
    avb_sha256_init (&RotCtx);
    avb_sha256_update (&RotCtx, &UnlockedFlag, sizeof (UnlockedFlag));
    CopyMem (OutInfo->RotDigestSha256, avb_sha256_final (&RotCtx),
             AVB_SHA256_DIGEST_SIZE);
  } else if (!EFI_ERROR (ResolveNoAvbOemPublicKey (OemPkBuf, NO_AVB_MAX_OEM_PK_SIZE,
                                                   &OemPkLen, OutInfo->SourceName,
                                                   sizeof (OutInfo->SourceName))) &&
             (OemPkLen > 0)) {
    OutInfo->FromOemPartition = TRUE;
    OutInfo->HasPublicKey = TRUE;
    OutInfo->PublicKeyLen = OemPkLen;
    ComputePublicKeyAndRotSha256 (OemPkBuf, OemPkLen,
                                  OutInfo->PublicKeySha256,
                                  OutInfo->RotDigestSha256);
  }

  if ((BootBuf != NULL) && (BootSize > 0)) {
    InspectBootBufferAvb (BootBuf, BootSize, &HasAvbFtr,
                          BootPkBuf, NO_AVB_MAX_OEM_PK_SIZE, &BootPkLen,
                          BootPkSha256, &FtrOsVer, &FtrSpl,
                          &HdrOsVer, &HdrSpl, BootAvbDigest, &BootVbmSize);
  } else {
    InspectTrailingBootAvbOnDisk (&HasAvbFtr,
                                  BootPkBuf, NO_AVB_MAX_OEM_PK_SIZE, &BootPkLen,
                                  BootPkSha256, &FtrOsVer, &FtrSpl,
                                  &HdrOsVer, &HdrSpl, BootAvbDigest, &BootVbmSize);
  }

  OutInfo->HasTrailingBootAvb = HasAvbFtr;
  OutInfo->TrailingBootPkLen = BootPkLen;
  CopyMem (OutInfo->TrailingBootPkSha256, BootPkSha256, sizeof (BootPkSha256));

  if (OutInfo->FromOemPartition && (BootPkLen > 0) &&
      (CompareMem (OutInfo->PublicKeySha256, BootPkSha256, 32) == 0)) {
    OutInfo->TrailingBootPkMatchesOem = TRUE;
  }

  if (!OutInfo->HasPublicKey && !OutInfo->NoAvbOrangeActive) {
    if (BootPkLen > 0) {
      OutInfo->HasPublicKey = TRUE;
      OutInfo->PublicKeyLen = BootPkLen;
      AsciiStrCpyS (OutInfo->SourceName, sizeof (OutInfo->SourceName),
                    "boot-fallback");
      ComputePublicKeyAndRotSha256 (BootPkBuf, BootPkLen,
                                    OutInfo->PublicKeySha256,
                                    OutInfo->RotDigestSha256);
    } else {
      OutInfo->HasPublicKey = TRUE;
      OutInfo->PublicKeyLen = sizeof (FallbackPk);
      AsciiStrCpyS (OutInfo->SourceName, sizeof (OutInfo->SourceName),
                    "static-fallback");
      ComputePublicKeyAndRotSha256 (FallbackPk, sizeof (FallbackPk),
                                    OutInfo->PublicKeySha256,
                                    OutInfo->RotDigestSha256);
    }
  }

  SelectNoAvbOsVerAndSpl (OutInfo->FromOemPartition,
                          OutInfo->TrailingBootPkMatchesOem,
                          FtrOsVer, FtrSpl, HdrOsVer, HdrSpl,
                          &OutInfo->SystemVersion,
                          &OutInfo->SystemSecurityLevel);

  ComputeStandardAvb2VbhForNoAvb (NULL,
                                  BootBuf,
                                  BootSize,
                                  OutInfo->NoAvbOrangeActive,
                                  HasAvbFtr,
                                  BootAvbDigest,
                                  BootVbmSize,
                                  OutInfo->SystemVersion,
                                  OutInfo->SystemSecurityLevel,
                                  &VbhRes);
  if ((FtrOsVer == 0U || FtrSpl == 0U) &&
      (VbhRes.ChainOsVersion != 0U || VbhRes.ChainSecurityPatch != 0U)) {
    SelectNoAvbOsVerAndSpl (OutInfo->FromOemPartition,
                            TRUE,
                            (FtrOsVer != 0U) ? FtrOsVer : VbhRes.ChainOsVersion,
                            (FtrSpl != 0U)   ? FtrSpl   : VbhRes.ChainSecurityPatch,
                            HdrOsVer, HdrSpl,
                            &OutInfo->SystemVersion,
                            &OutInfo->SystemSecurityLevel);
  }
  if (VbhRes.Valid) {
    OutInfo->HasVbh                  = TRUE;
    OutInfo->VbhAllChainKeysMatch    = VbhRes.AllChainKeysMatch;
    OutInfo->VbhHashtreeDisabled     = VbhRes.HashtreeDisabled;
    OutInfo->VbhVerificationDisabled = VbhRes.VerificationDisabled;
    OutInfo->VbhAlgorithmType        = VbhRes.AlgorithmType;
    OutInfo->VbhSliceCount           = VbhRes.SliceCount;
    OutInfo->VbhTotalSize            = VbhRes.TotalVbmetaSize;
    OutInfo->VbhCmdlineDigestLen     = VbhRes.CmdlineDigestLen;
    CopyMem (OutInfo->VbhSha256, VbhRes.VbhSha256, sizeof (OutInfo->VbhSha256));
    CopyMem (OutInfo->VbhCmdlineDigest, VbhRes.CmdlineDigest, VbhRes.CmdlineDigestLen);
    AsciiStrCpyS (OutInfo->VbhSourceName, sizeof (OutInfo->VbhSourceName),
                  VbhRes.SourceName);
  }

  {
    DeviceInfo *DevInfoPtr = NULL;
    GetDevInfo (&DevInfoPtr);
    if (DevInfoPtr != NULL) {
      OutInfo->FdrFlag = DevInfoPtr->FdrFlag;
      OutInfo->FrsSecLen = DevInfoPtr->FrsSecLen;
      if (DevInfoPtr->FrsSecLen == DICE_HIDDEN_SIZE) {
        UINTN Idx;
        for (Idx = 0; Idx < DICE_HIDDEN_SIZE; Idx++) {
          if (DevInfoPtr->FrsSec[Idx] != 0) {
            OutInfo->FrsSeedPresent = TRUE;
            break;
          }
        }
      }
    }
  }

  FreePool (OemPkBuf);
  FreePool (BootPkBuf);
  return EFI_SUCCESS;
}

/*
 * Locate the misc GPT partition from UEFI protocols. AvbLib is a BASE library,
 * so it cannot call BootLib's static GetBlkIOHandles helper directly.
 */
STATIC EFI_STATUS
FindMiscBlockIoForNoAvb (
  OUT EFI_BLOCK_IO_PROTOCOL **OutBlockIo
  )
{
  EFI_HANDLE *Handles = NULL;
  UINTN      HandleCount = 0;
  UINTN      Index;
  EFI_STATUS Status;
  BOOLEAN    Found = FALSE;

  if ((OutBlockIo == NULL) || (gBS == NULL) ||
      (gBS->LocateHandleBuffer == NULL) || (gBS->HandleProtocol == NULL)) {
    return EFI_NOT_FOUND;
  }
  *OutBlockIo = NULL;
  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid,
                                    NULL, &HandleCount, &Handles);
  if (EFI_ERROR (Status) || (Handles == NULL)) {
    return EFI_NOT_FOUND;
  }
  for (Index = 0; Index < HandleCount; Index++) {
    PABL_PARTITION_INFO_PROTOCOL *PartInfo = NULL;
    EFI_BLOCK_IO_PROTOCOL        *BlockIo = NULL;
    CONST CHAR16                 *Name;

    Status = gBS->HandleProtocol (Handles[Index], &mPablPartitionInfoProtocolGuid,
                                  (VOID **)&PartInfo);
    if (EFI_ERROR (Status) || (PartInfo == NULL) ||
        (PartInfo->Type != PABL_PARTITION_INFO_TYPE_GPT)) {
      continue;
    }
    Name = PartInfo->Info.Gpt.PartitionName;
    if ((Name[0] != L'm') || (Name[1] != L'i') || (Name[2] != L's') ||
        (Name[3] != L'c') || (Name[4] != L'\0')) {
      continue;
    }
    Status = gBS->HandleProtocol (Handles[Index], &gEfiBlockIoProtocolGuid,
                                  (VOID **)&BlockIo);
    if (!EFI_ERROR (Status) && (BlockIo != NULL) && (BlockIo->Media != NULL) &&
        (BlockIo->ReadBlocks != NULL)) {
      *OutBlockIo = BlockIo;
      Found = TRUE;
      break;
    }
  }
  FreePool (Handles);
  return Found ? EFI_SUCCESS : EFI_NOT_FOUND;
}

typedef enum {
  NOAVB_VBH_REC_NONE = 0,
  NOAVB_VBH_REC_VALID,
  NOAVB_VBH_REC_INVALID
} NOAVB_VBH_REC_STATUS;

STATIC NOAVB_VBH_REC_STATUS
ReadNoAvbStockVbhStore (
  OUT PABL_NO_AVB_VBH_STORE *OutStore
  )
{
  EFI_BLOCK_IO_PROTOCOL *BlockIo = NULL;
  UINT8                 *RawBlock;
  EFI_STATUS            Status;
  CONST CHAR8           *Why = NULL;
  INT32                 ParseState;

  if (OutStore == NULL) {
    return NOAVB_VBH_REC_INVALID;
  }
  ZeroMem (OutStore, sizeof (*OutStore));
  if (EFI_ERROR (FindMiscBlockIoForNoAvb (&BlockIo))) {
    return NOAVB_VBH_REC_INVALID;
  }

  RawBlock = AllocateZeroPool (PABL_NO_AVB_VBH_MISC_BLOCK_SIZE);
  if (RawBlock == NULL) {
    return NOAVB_VBH_REC_INVALID;
  }

  Status = ReadBlockIoBytesUnaligned (BlockIo,
                                      PABL_NO_AVB_VBH_MISC_OFFSET,
                                      PABL_NO_AVB_VBH_MISC_BLOCK_SIZE,
                                      RawBlock);
  if (EFI_ERROR (Status)) {
    DEBUG ((EFI_D_ERROR,
            "NoAVB VBH store: misc+0x%lx read failed: %r\n",
            (UINT64)PABL_NO_AVB_VBH_MISC_OFFSET, Status));
    FreePool (RawBlock);
    return NOAVB_VBH_REC_INVALID;
  }

  ParseState = PablNoAvbVbhParseBlock (RawBlock,
                                       PABL_NO_AVB_VBH_MISC_BLOCK_SIZE,
                                       OutStore,
                                       &Why);
  FreePool (RawBlock);
  if (ParseState == PABL_NO_AVB_VBH_STATE_EMPTY) {
    return NOAVB_VBH_REC_NONE;
  }
  if (ParseState != PABL_NO_AVB_VBH_STATE_VALID) {
    DEBUG ((EFI_D_ERROR,
            "NoAVB VBH store: invalid store at misc+0x%lx (%a)\n",
            (UINT64)PABL_NO_AVB_VBH_MISC_OFFSET,
            (Why != NULL) ? Why : "corrupt"));
    ZeroMem (OutStore, sizeof (*OutStore));
    return NOAVB_VBH_REC_INVALID;
  }
  return NOAVB_VBH_REC_VALID;
}

STATIC EFI_STATUS
ExtractAvb0ViaFooterWindow (
  IN  EFI_BLOCK_IO_PROTOCOL *BlkIo,
  IN  UINT64                RegionBase,
  IN  UINT64                RegionSize,
  OUT UINT8                 *OutBuf,
  IN  UINTN                 OutBufMax,
  OUT NO_AVB_AVB0_SLICE_HDR *OutHdr
  )
{
  UINT8  Footer[64];
  UINT64 VbmetaOff;
  UINT64 VbmetaSize;

  if ((BlkIo == NULL) || (RegionSize < (256ULL + 64ULL)) ||
      (OutBuf == NULL) || (OutHdr == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  if (EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo,
                                            RegionBase + RegionSize - 64ULL,
                                            sizeof (Footer),
                                            Footer))) {
    return EFI_DEVICE_ERROR;
  }
  if (CompareMem (Footer, "AVBf", 4) != 0) {
    return EFI_NOT_FOUND;
  }

  VbmetaOff  = ReadBe64 (Footer + 20U);
  VbmetaSize = ReadBe64 (Footer + 28U);
  if ((VbmetaSize < 256ULL) || (VbmetaSize > (UINT64)OutBufMax) ||
      (VbmetaOff > (RegionSize - VbmetaSize))) {
    return EFI_COMPROMISED_DATA;
  }

  if (EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo,
                                            RegionBase + VbmetaOff,
                                            (UINT32)VbmetaSize,
                                            OutBuf))) {
    return EFI_DEVICE_ERROR;
  }
  return ParseAndVerifyAvb0Slice (OutBuf, (UINTN)VbmetaSize, OutHdr);
}

STATIC EFI_STATUS
LoadChainedAvb0SliceForNoAvb (
  IN  CONST CHAR8           *ChainPartName,
  IN  CONST CHAR16          *FullPartNameUnicode,
  IN  CONST VOID            *OrigBootBuf OPTIONAL,
  IN  UINTN                 OrigBootSize,
  IN  CONST UINT8           *ExpectedPk OPTIONAL,
  IN  UINT32                ExpectedPkLen,
  OUT UINT8                 *OutBuf,
  IN  UINTN                 OutBufMax,
  OUT NO_AVB_AVB0_SLICE_HDR *OutHdr
  )
{
  EFI_BLOCK_IO_PROTOCOL *BlkIo = NULL;
  UINT64                PartBytes = 0;

  if ((ChainPartName == NULL) || (FullPartNameUnicode == NULL) ||
      (OutBuf == NULL) || (OutHdr == NULL) || (OutBufMax < 4096U)) {
    return EFI_INVALID_PARAMETER;
  }
  ZeroMem (OutHdr, sizeof (*OutHdr));

  /* For chained "boot", inspect caller-supplied RAM buffer first, then PABL-FB
   * TrailingBoot (PABT) payload on boot_<slot>, then standard footer/offset-0. */
  if (AsciiStrCmp (ChainPartName, "boot") == 0) {
    BOOLEAN               HaveRamSlice = FALSE;
    NO_AVB_AVB0_SLICE_HDR RamHdr;

    ZeroMem (&RamHdr, sizeof (RamHdr));
    if ((OrigBootBuf != NULL) && (OrigBootSize >= (256U + 64U))) {
      CONST UINT8 *Bytes = (CONST UINT8 *)OrigBootBuf;
      CONST UINT8 *Footer = Bytes + OrigBootSize - 64U;
      if (CompareMem (Footer, "AVBf", 4) == 0) {
        UINT64 VbOff = ReadBe64 (Footer + 20U);
        UINT64 VbSize = ReadBe64 (Footer + 28U);
        if ((VbSize >= 256ULL) && (VbSize <= (UINT64)OutBufMax) &&
            (VbOff <= ((UINT64)OrigBootSize - VbSize)) &&
            !EFI_ERROR (ParseAndVerifyAvb0Slice (Bytes + VbOff, (UINTN)VbSize, &RamHdr)) &&
            (RamHdr.TotalSize <= (UINT32)VbSize)) {
          CopyMem (OutBuf, Bytes + VbOff, RamHdr.TotalSize);
          *OutHdr = RamHdr;
          HaveRamSlice = TRUE;
          if (RamHdr.HashOk && (ExpectedPk != NULL) && (ExpectedPkLen > 0U) &&
              (RamHdr.PkSize == ExpectedPkLen) &&
              (CompareMem (OutBuf + RamHdr.PkAbsOff, ExpectedPk, ExpectedPkLen) == 0)) {
            return EFI_SUCCESS;
          }
        }
      }
    }

    if (!EFI_ERROR (GetPartitionBlockIoAndSize (FullPartNameUnicode, &BlkIo, &PartBytes))) {
      PABL_TRAILING_BOOT_META Meta;
      if (!EFI_ERROR (ReadTrailingBootMeta (FullPartNameUnicode, &Meta)) &&
          (Meta.PayloadSize >= (256ULL + 64ULL)) &&
          (Meta.PayloadOffset <= (PartBytes - Meta.PayloadSize))) {
        NO_AVB_AVB0_SLICE_HDR DiskHdr;
        UINT8                 *DiskBuf = AllocatePool (OutBufMax);
        if (DiskBuf != NULL) {
          if (!EFI_ERROR (ExtractAvb0ViaFooterWindow (BlkIo,
                                                      Meta.PayloadOffset,
                                                      Meta.PayloadSize,
                                                      DiskBuf,
                                                      OutBufMax,
                                                      &DiskHdr))) {
            if (!HaveRamSlice ||
                (DiskHdr.HashOk && (ExpectedPk != NULL) && (ExpectedPkLen > 0U) &&
                 (DiskHdr.PkSize == ExpectedPkLen) &&
                 (CompareMem (DiskBuf + DiskHdr.PkAbsOff, ExpectedPk, ExpectedPkLen) == 0))) {
              CopyMem (OutBuf, DiskBuf, DiskHdr.TotalSize);
              *OutHdr = DiskHdr;
              FreePool (DiskBuf);
              return EFI_SUCCESS;
            }
          }
          FreePool (DiskBuf);
        }
      }
    }

    if (HaveRamSlice) {
      return EFI_SUCCESS;
    }
  }

  if (EFI_ERROR (GetPartitionBlockIoAndSize (FullPartNameUnicode, &BlkIo, &PartBytes)) ||
      (PartBytes < 256ULL)) {
    return EFI_NOT_FOUND;
  }

  /* AOSP libavb (avb_slot_verify.c): partitions starting with "vbmeta" never
   * use an AVBf footer; all other partitions check AVBf at tail first, then
   * fall back to offset 0. */
  if (AsciiStrnCmp (ChainPartName, "vbmeta", 6U) != 0) {
    if (!EFI_ERROR (ExtractAvb0ViaFooterWindow (BlkIo, 0ULL, PartBytes,
                                                OutBuf, OutBufMax, OutHdr))) {
      return EFI_SUCCESS;
    }
  }

  {
    UINT32 ToRead = (PartBytes < (UINT64)OutBufMax) ? (UINT32)PartBytes : (UINT32)OutBufMax;
    if (EFI_ERROR (ReadBlockIoBytesUnaligned (BlkIo, 0ULL, ToRead, OutBuf))) {
      return EFI_DEVICE_ERROR;
    }
    return ParseAndVerifyAvb0Slice (OutBuf, ToRead, OutHdr);
  }
}

STATIC VOID
ExtractAvbPropsOsVerAndSpl (
  IN  CONST UINT8 *Vbm,
  IN  UINT32      VbmSize,
  OUT UINT32      *OutOsVer,
  OUT UINT32      *OutSpl
  )
{
  CONST CHAR8 *PropVal = NULL;
  size_t      PropSize = 0;

  if ((Vbm == NULL) || (VbmSize < 256U)) {
    return;
  }

  if ((OutOsVer != NULL) && (*OutOsVer == 0U)) {
    PropVal = avb_property_lookup ((CONST uint8_t *)Vbm,
                                   (size_t)VbmSize,
                                   "com.android.build.boot.os_version",
                                   0,
                                   &PropSize);
    if ((PropVal != NULL) && (PropSize > 0U)) {
      *OutOsVer = ParseFooterOsVersion (PropVal, PropSize);
    }
  }

  if ((OutSpl != NULL) && (*OutSpl == 0U)) {
    PropVal = avb_property_lookup ((CONST uint8_t *)Vbm,
                                   (size_t)VbmSize,
                                   "com.android.build.boot.security_patch",
                                   0,
                                   &PropSize);
    if ((PropVal != NULL) && (PropSize > 0U)) {
      *OutSpl = ParseFooterSecPatch (PropVal, PropSize);
    }
  }
}

STATIC VOID
ComputeStandardAvb2VbhForNoAvb (
  IN  CONST BootInfo         *Info OPTIONAL,
  IN  CONST VOID             *OrigBootBuf OPTIONAL,
  IN  UINTN                  OrigBootSize,
  IN  BOOLEAN                UseRealOrange,
  IN  BOOLEAN                HaveBootAvbFtr,
  IN  CONST UINT8            *BootAvbDigest32 OPTIONAL,
  IN  UINT32                 BootAvbSize,
  IN  UINT32                 FallbackOsVer,
  IN  UINT32                 FallbackSpl,
  OUT NO_AVB_VBH_CALC_RESULT *OutRes
  )
{
  Slot                              CurSlot;
  UINT8                             SlotIndex = 0xFFU;
  PABL_NO_AVB_VBH_STORE             *Store = NULL;
  NOAVB_VBH_REC_STATUS              StoreStatus = NOAVB_VBH_REC_INVALID;
  CONST PABL_NO_AVB_VBH_SLOT_RECORD *SlotRec = NULL;
  BOOLEAN                           HaveValidMiscSlot = FALSE;
  UINT64                            HoleHintLba = 0ULL;
  UINT8                             *TopBuf = NULL;
  UINT8                             *SliceBuf = NULL;
  NO_AVB_AVB0_SLICE_HDR             TopHdr;
  BOOLEAN                           HaveTopVbmeta = FALSE;
  BOOLEAN                           TopFromLunHole = FALSE;
  BOOLEAN                           LiveChainComplete = FALSE;
  BOOLEAN                           LiveChainKeysMatch = FALSE;
  UINT8                             LiveVbhSha256[AVB_SHA256_DIGEST_SIZE];
  UINT8                             LiveCmdlineDigest[AVB_SHA512_DIGEST_SIZE];
  UINT32                            LiveCmdlineDigestLen = AVB_SHA256_DIGEST_SIZE;
  UINT32                            LiveTotalSize = 0U;
  UINT32                            LiveSliceCount = 0U;
  UINT32                            TopOsVer = 0U;
  UINT32                            TopSpl = 0U;
  UINT32                            BootSliceOsVer = 0U;
  UINT32                            BootSliceSpl = 0U;
  UINT32                            EffOsVer;
  UINT32                            EffSpl;

  if (OutRes == NULL) {
    return;
  }
  ZeroMem (OutRes, sizeof (*OutRes));
  ZeroMem (&TopHdr, sizeof (TopHdr));
  ZeroMem (LiveVbhSha256, sizeof (LiveVbhSha256));
  ZeroMem (LiveCmdlineDigest, sizeof (LiveCmdlineDigest));

  CurSlot = GetCurrentSlotSuffix ();
  if (StrCmp (CurSlot.Suffix, L"_a") == 0) {
    SlotIndex = 0U;
  } else if (StrCmp (CurSlot.Suffix, L"_b") == 0) {
    SlotIndex = 1U;
  }

  Store = AllocateZeroPool (sizeof (*Store));
  TopBuf = AllocateZeroPool (NO_AVB_VBMETA_READ_SIZE);
  SliceBuf = AllocateZeroPool (NO_AVB_VBMETA_READ_SIZE);
  if ((Store == NULL) || (TopBuf == NULL) || (SliceBuf == NULL)) {
    goto Fallback;
  }

  StoreStatus = ReadNoAvbStockVbhStore (Store);
  if ((StoreStatus == NOAVB_VBH_REC_VALID) && (SlotIndex < 2U)) {
    UINT16 PresenceBit = (SlotIndex == 0U) ? PABL_NO_AVB_STORE_FLAG_SLOT_A
                                           : PABL_NO_AVB_STORE_FLAG_SLOT_B;
    SlotRec = &Store->Slots[SlotIndex];
    if (((Store->Flags & PresenceBit) != 0U) &&
        ((SlotRec->Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U) &&
        (PablNoAvbVbhValidateSlotRecord (SlotRec, SlotIndex) == NULL)) {
      HaveValidMiscSlot = TRUE;
      HoleHintLba = SlotRec->VbmetaHoleFirstLba;
    }
  }

  if (!EFI_ERROR (ReadTopLevelVbmetaForSlot (SlotIndex, HoleHintLba,
                                             TopBuf, NO_AVB_VBMETA_READ_SIZE,
                                             &TopHdr, &TopFromLunHole))) {
    AvbSHA256Ctx RootCtx;
    AvbSHA256Ctx Vbh256Ctx;
    AvbSHA512Ctx Vbh512Ctx;
    BOOLEAN      IsSha512 = (PablNoAvbAlgIsSha512 (TopHdr.AlgorithmType) != 0U);

    HaveTopVbmeta = TRUE;
    avb_sha256_init (&RootCtx);
    avb_sha256_update (&RootCtx, (CONST uint8_t *)TopBuf, (uint32_t)TopHdr.TotalSize);
    CopyMem (OutRes->RootDigest, avb_sha256_final (&RootCtx), AVB_SHA256_DIGEST_SIZE);

    ExtractAvbPropsOsVerAndSpl (TopBuf, TopHdr.TotalSize, &TopOsVer, &TopSpl);

    avb_sha256_init (&Vbh256Ctx);
    avb_sha256_update (&Vbh256Ctx, (CONST uint8_t *)TopBuf, (uint32_t)TopHdr.TotalSize);
    if (IsSha512) {
      avb_sha512_init (&Vbh512Ctx);
      avb_sha512_update (&Vbh512Ctx, (CONST uint8_t *)TopBuf, (uint32_t)TopHdr.TotalSize);
    }

    LiveTotalSize = TopHdr.TotalSize;
    LiveSliceCount = 1U;
    LiveChainComplete = TRUE;
    LiveChainKeysMatch = TopHdr.HashOk;

    if (((TopHdr.Flags & PABL_AVB_VBMETA_FLAG_VERIFICATION_DISABLED) == 0U) &&
        (TopHdr.DescriptorsSize > 0ULL)) {
      UINT64 Pos = 0ULL;

      while (Pos < TopHdr.DescriptorsSize) {
        UINT64      Rem = TopHdr.DescriptorsSize - Pos;
        CONST UINT8 *Desc = TopBuf + TopHdr.DescriptorsAbsOff + Pos;
        UINT64      Tag;
        UINT64      NumBytesFollowing;
        UINT64      TotalDescBytes;

        if (Rem < 16ULL) {
          LiveChainComplete = FALSE;
          LiveChainKeysMatch = FALSE;
          break;
        }
        Tag = ReadBe64 (Desc);
        NumBytesFollowing = ReadBe64 (Desc + 8U);
        if (((NumBytesFollowing & 7ULL) != 0ULL) ||
            (NumBytesFollowing > (Rem - 16ULL))) {
          LiveChainComplete = FALSE;
          LiveChainKeysMatch = FALSE;
          break;
        }
        TotalDescBytes = 16ULL + NumBytesFollowing;

        if (Tag == 4ULL) {
          UINT32                NameLen;
          UINT32                ChainPkLen;
          UINT32                ChainFlags;
          CHAR8                 ChainName[PABL_NO_AVB_VBH_SLICE_NAME_LEN];
          CHAR8                 FullAscii[MAX_GPT_NAME_SIZE];
          CHAR16                FullUnicode[MAX_GPT_NAME_SIZE];
          CONST UINT8           *ChainPkPtr;
          NO_AVB_AVB0_SLICE_HDR SliceHdr;
          BOOLEAN               PkMatch;

          if ((TotalDescBytes < 92ULL) ||
              (LiveSliceCount >= PABL_NO_AVB_VBH_MAX_SLICES)) {
            LiveChainComplete = FALSE;
            LiveChainKeysMatch = FALSE;
            break;
          }

          NameLen    = ReadBe32 (Desc + 20U);
          ChainPkLen = ReadBe32 (Desc + 24U);
          ChainFlags = ReadBe32 (Desc + 28U);
          if ((NameLen == 0U) || (NameLen >= PABL_NO_AVB_VBH_SLICE_NAME_LEN) ||
              (ChainPkLen == 0U) || (ChainPkLen > NO_AVB_MAX_OEM_PK_SIZE) ||
              ((92ULL + (UINT64)NameLen + (UINT64)ChainPkLen) > TotalDescBytes)) {
            LiveChainComplete = FALSE;
            LiveChainKeysMatch = FALSE;
            break;
          }

          CopyMem (ChainName, Desc + 92U, NameLen);
          ChainName[NameLen] = '\0';
          ChainPkPtr = Desc + 92U + NameLen;

          if (((ChainFlags & PABL_AVB_CHAIN_FLAG_DO_NOT_USE_AB) != 0U) ||
              (SlotIndex >= 2U)) {
            AsciiStrCpyS (FullAscii, sizeof (FullAscii), ChainName);
          } else {
            AsciiSPrint (FullAscii, sizeof (FullAscii), "%a_%a",
                         ChainName, (SlotIndex == 0U) ? "a" : "b");
          }
          ZeroMem (FullUnicode, sizeof (FullUnicode));
          AsciiStrToUnicodeStrS (FullAscii, FullUnicode, ARRAY_SIZE (FullUnicode));

          if (EFI_ERROR (LoadChainedAvb0SliceForNoAvb (ChainName,
                                                       FullUnicode,
                                                       OrigBootBuf,
                                                       OrigBootSize,
                                                       ChainPkPtr,
                                                       ChainPkLen,
                                                       SliceBuf,
                                                       NO_AVB_VBMETA_READ_SIZE,
                                                       &SliceHdr))) {
            LiveChainComplete = FALSE;
            LiveChainKeysMatch = FALSE;
            break;
          }

          PkMatch = (SliceHdr.PkSize == ChainPkLen) &&
                    (CompareMem (SliceBuf + SliceHdr.PkAbsOff,
                                 ChainPkPtr, ChainPkLen) == 0);
          if (!PkMatch || !SliceHdr.HashOk) {
            LiveChainKeysMatch = FALSE;
          }

          if (AsciiStrCmp (ChainName, "boot") == 0) {
            ExtractAvbPropsOsVerAndSpl (SliceBuf, SliceHdr.TotalSize,
                                        &BootSliceOsVer, &BootSliceSpl);
          }

          if (SliceHdr.TotalSize > (PABL_NO_AVB_VBH_MAX_SIZE - LiveTotalSize)) {
            LiveChainComplete = FALSE;
            LiveChainKeysMatch = FALSE;
            break;
          }

          avb_sha256_update (&Vbh256Ctx, (CONST uint8_t *)SliceBuf,
                             (uint32_t)SliceHdr.TotalSize);
          if (IsSha512) {
            avb_sha512_update (&Vbh512Ctx, (CONST uint8_t *)SliceBuf,
                               (uint32_t)SliceHdr.TotalSize);
          }
          LiveTotalSize += SliceHdr.TotalSize;
          LiveSliceCount++;
        }

        Pos += TotalDescBytes;
      }
    }

    if (LiveChainComplete) {
      CopyMem (LiveVbhSha256, avb_sha256_final (&Vbh256Ctx), AVB_SHA256_DIGEST_SIZE);
      if (IsSha512) {
        CopyMem (LiveCmdlineDigest, avb_sha512_final (&Vbh512Ctx), AVB_SHA512_DIGEST_SIZE);
        LiveCmdlineDigestLen = AVB_SHA512_DIGEST_SIZE;
      } else {
        CopyMem (LiveCmdlineDigest, LiveVbhSha256, AVB_SHA256_DIGEST_SIZE);
        LiveCmdlineDigestLen = AVB_SHA256_DIGEST_SIZE;
      }
    }
  }

  OutRes->ChainOsVersion     = (BootSliceOsVer != 0U) ? BootSliceOsVer : TopOsVer;
  OutRes->ChainSecurityPatch = (BootSliceSpl != 0U)   ? BootSliceSpl   : TopSpl;
  EffOsVer = (OutRes->ChainOsVersion != 0U) ? OutRes->ChainOsVersion : FallbackOsVer;
  EffSpl   = (OutRes->ChainSecurityPatch != 0U) ? OutRes->ChainSecurityPatch : FallbackSpl;

  /* 1) Full live AOSP libavb chain verified on disk -> highest priority. */
  if (HaveTopVbmeta && LiveChainComplete && LiveChainKeysMatch) {
    OutRes->Valid                = TRUE;
    OutRes->AllChainKeysMatch    = TRUE;
    OutRes->HashtreeDisabled     = ((TopHdr.Flags & PABL_AVB_VBMETA_FLAG_HASHTREE_DISABLED) != 0U);
    OutRes->VerificationDisabled = ((TopHdr.Flags & PABL_AVB_VBMETA_FLAG_VERIFICATION_DISABLED) != 0U);
    OutRes->AlgorithmType        = (UINT8)TopHdr.AlgorithmType;
    OutRes->SliceCount           = LiveSliceCount;
    OutRes->TotalVbmetaSize      = LiveTotalSize;
    OutRes->CmdlineDigestLen     = LiveCmdlineDigestLen;
    CopyMem (OutRes->VbhSha256, LiveVbhSha256, AVB_SHA256_DIGEST_SIZE);
    CopyMem (OutRes->CmdlineDigest, LiveCmdlineDigest, LiveCmdlineDigestLen);
    AsciiStrCpyS (OutRes->SourceName, sizeof (OutRes->SourceName),
                  TopFromLunHole ? "avb2-live-chain(lun4-hole)" : "avb2-live-chain");
    goto Done;
  }

  /* 2) Reconciled dual-slot record at misc+0x3000 (e.g. pinned TWRP/GKI). */
  if (!UseRealOrange && HaveValidMiscSlot &&
      ((SlotRec->Flags & PABL_NO_AVB_VBH_FLAG_CHAIN_OK) != 0U)) {
    BOOLEAN BindingMatches = FALSE;

    if (HaveTopVbmeta) {
      BindingMatches = (CompareMem (SlotRec->RootDigest, OutRes->RootDigest,
                                    AVB_SHA256_DIGEST_SIZE) == 0);
      if (!BindingMatches) {
        DEBUG ((EFI_D_ERROR,
                "NoAVB VBH record: misc+0x3000 slot_%a root_digest mismatch vs live vbmeta\n",
                (SlotIndex == 0U) ? "a" : "b"));
      }
    } else {
      BindingMatches =
        ((SlotRec->OsVersion == 0U) || (SlotRec->OsVersion == EffOsVer)) &&
        ((SlotRec->SecurityPatch == 0U) || (SlotRec->SecurityPatch == EffSpl));
    }

    if (BindingMatches) {
      BOOLEAN RecSha512 = ((SlotRec->Flags & PABL_NO_AVB_VBH_FLAG_SHA512) != 0U);
      OutRes->Valid                = TRUE;
      OutRes->AllChainKeysMatch    = TRUE;
      OutRes->HashtreeDisabled     = ((SlotRec->Flags & PABL_NO_AVB_VBH_FLAG_HT_DISABLED) != 0U);
      OutRes->VerificationDisabled = ((SlotRec->Flags & PABL_NO_AVB_VBH_FLAG_VER_DISABLED) != 0U);
      OutRes->AlgorithmType        = SlotRec->AlgorithmType;
      OutRes->SliceCount           = SlotRec->SliceCount;
      OutRes->TotalVbmetaSize      = SlotRec->VbhSize;
      OutRes->CmdlineDigestLen     = RecSha512 ? AVB_SHA512_DIGEST_SIZE : AVB_SHA256_DIGEST_SIZE;
      CopyMem (OutRes->VbhSha256, SlotRec->VbhSha256, AVB_SHA256_DIGEST_SIZE);
      CopyMem (OutRes->CmdlineDigest, SlotRec->CmdlineDigest, OutRes->CmdlineDigestLen);
      if ((OutRes->ChainOsVersion == 0U) && (SlotRec->OsVersion != 0U)) {
        OutRes->ChainOsVersion = SlotRec->OsVersion;
      }
      if ((OutRes->ChainSecurityPatch == 0U) && (SlotRec->SecurityPatch != 0U)) {
        OutRes->ChainSecurityPatch = SlotRec->SecurityPatch;
      }
      AsciiStrCpyS (OutRes->SourceName, sizeof (OutRes->SourceName),
                    "avb2-misc-record");
      goto Done;
    }
  }

#if PABL_NO_AVB_STOCK_VBH_ENABLED
  /* 3) Optional compiled first-install baseline when misc+0x3000 is empty (all-zero)
   *    and OS version + security patch match the device baseline. */
  if (!UseRealOrange) {
    if (StoreStatus == NOAVB_VBH_REC_INVALID) {
      DEBUG ((EFI_D_ERROR,
              "NoAVB VBH fallback: captured record is invalid/unreadable; skipping static baseline\n"));
    } else if ((StoreStatus == NOAVB_VBH_REC_NONE) &&
               (EffOsVer == PABL_NO_AVB_STOCK_VBH_OS_VERSION) &&
               (EffSpl == PABL_NO_AVB_STOCK_VBH_SECURITY_PATCH)) {
      OutRes->Valid                = TRUE;
      OutRes->AllChainKeysMatch    = TRUE;
      OutRes->HashtreeDisabled     = FALSE;
      OutRes->VerificationDisabled = FALSE;
      OutRes->AlgorithmType        = PABL_AVB_ALG_SHA256_RSA4096;
      OutRes->SliceCount           = 4U;
      OutRes->TotalVbmetaSize      = PABL_NO_AVB_STOCK_VBH_SIZE;
      OutRes->CmdlineDigestLen     = AVB_SHA256_DIGEST_SIZE;
      CopyMem (OutRes->VbhSha256, mNoAvbStockVbhDigest, AVB_SHA256_DIGEST_SIZE);
      CopyMem (OutRes->CmdlineDigest, mNoAvbStockVbhDigest, AVB_SHA256_DIGEST_SIZE);
      AsciiStrCpyS (OutRes->SourceName, sizeof (OutRes->SourceName),
                    "stock-avb-chain-static-first-install");
      goto Done;
    }
  }
#endif

  /* 4) Complete live AVB2 chain with custom/non-OEM chained key (e.g. ORANGE/GSI). */
  if (HaveTopVbmeta && LiveChainComplete) {
    OutRes->Valid                = TRUE;
    OutRes->AllChainKeysMatch    = FALSE;
    OutRes->HashtreeDisabled     = ((TopHdr.Flags & PABL_AVB_VBMETA_FLAG_HASHTREE_DISABLED) != 0U);
    OutRes->VerificationDisabled = ((TopHdr.Flags & PABL_AVB_VBMETA_FLAG_VERIFICATION_DISABLED) != 0U);
    OutRes->AlgorithmType        = (UINT8)TopHdr.AlgorithmType;
    OutRes->SliceCount           = LiveSliceCount;
    OutRes->TotalVbmetaSize      = LiveTotalSize;
    OutRes->CmdlineDigestLen     = LiveCmdlineDigestLen;
    CopyMem (OutRes->VbhSha256, LiveVbhSha256, AVB_SHA256_DIGEST_SIZE);
    CopyMem (OutRes->CmdlineDigest, LiveCmdlineDigest, LiveCmdlineDigestLen);
    AsciiStrCpyS (OutRes->SourceName, sizeof (OutRes->SourceName),
                  "avb2-live-keymismatch");
    goto Done;
  }

Fallback:
  /* 5) Last-resort single-slice boot AVB0 or 4 KiB header digest. */
  if (HaveBootAvbFtr && (BootAvbDigest32 != NULL) && (BootAvbSize > 0U)) {
    OutRes->Valid            = TRUE;
    OutRes->AlgorithmType    = PABL_AVB_ALG_SHA256_RSA4096;
    OutRes->SliceCount       = 1U;
    OutRes->TotalVbmetaSize  = BootAvbSize;
    OutRes->CmdlineDigestLen = AVB_SHA256_DIGEST_SIZE;
    CopyMem (OutRes->VbhSha256, BootAvbDigest32, AVB_SHA256_DIGEST_SIZE);
    CopyMem (OutRes->CmdlineDigest, BootAvbDigest32, AVB_SHA256_DIGEST_SIZE);
    AsciiStrCpyS (OutRes->SourceName, sizeof (OutRes->SourceName),
                  "boot-avb0-fallback");
  } else if ((Info != NULL) && (Info->Images[0].ImageBuffer != NULL) &&
             (Info->Images[0].ImageSize > 0U)) {
    AvbSHA256Ctx HdrCtx;
    UINTN        HashLen = (Info->Images[0].ImageSize < 4096U)
                             ? (UINTN)Info->Images[0].ImageSize
                             : 4096U;
    avb_sha256_init (&HdrCtx);
    avb_sha256_update (&HdrCtx, (CONST uint8_t *)Info->Images[0].ImageBuffer,
                       (uint32_t)HashLen);
    CopyMem (OutRes->VbhSha256, avb_sha256_final (&HdrCtx), AVB_SHA256_DIGEST_SIZE);
    CopyMem (OutRes->CmdlineDigest, OutRes->VbhSha256, AVB_SHA256_DIGEST_SIZE);
    OutRes->Valid            = TRUE;
    OutRes->AlgorithmType    = PABL_AVB_ALG_SHA256_RSA4096;
    OutRes->SliceCount       = 1U;
    OutRes->TotalVbmetaSize  = (UINT32)HashLen;
    OutRes->CmdlineDigestLen = AVB_SHA256_DIGEST_SIZE;
    AsciiStrCpyS (OutRes->SourceName, sizeof (OutRes->SourceName),
                  "boot-hdr-fallback");
  }

Done:
  if (SliceBuf != NULL) {
    FreePool (SliceBuf);
  }
  if (TopBuf != NULL) {
    FreePool (TopBuf);
  }
  if (Store != NULL) {
    FreePool (Store);
  }
}

STATIC VOID
ProvisionKeyMintForNoAvb (BootInfo *Info, VOID *OrigBootBuf, UINTN OrigBootSize)
{
  STATIC CONST UINT8 FallbackPk[32] = {
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A,
    0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A, 0x5A
  };
  KMRotAndBootState      Data;
  NO_AVB_VBH_CALC_RESULT VbhRes;
  UINT8                  BootAvbDigest[AVB_SHA256_DIGEST_SIZE];
  BOOLEAN                HaveAvbFtr = FALSE;
  BOOLEAN                FromOemPartition = FALSE;
  BOOLEAN                BootPkMatchesOem = FALSE;
  BOOLEAN                UseRealOrange = IsNoAvbRealOrangeActive ();
  UINT8                  *OemPkBuf = NULL;
  UINT8                  *BootPkBuf = NULL;
  UINT32                 OemPkLen = 0;
  UINT32                 BootPkLen = 0;
  CHAR8                  PkSource[NO_AVB_ROT_SRC_MAX_LEN];
  UINT8                  OemPkSha256[AVB_SHA256_DIGEST_SIZE];
  UINT8                  BootPkSha256[AVB_SHA256_DIGEST_SIZE];
  UINT8                  RotSha256[AVB_SHA256_DIGEST_SIZE];
  CHAR8                  PkHex[65];
  CHAR8                  RotHex[65];
  CHAR8                  VbhHex[65];
  UINT32                 FtrOsVer = 0;
  UINT32                 FtrSpl = 0;
  UINT32                 HdrOsVer = 0;
  UINT32                 HdrSpl = 0;
  UINT32                 BootVbmSize = 0;
  EFI_STATUS             KmStatus;
  EFI_STATUS             VbhStatus;

  ZeroMem (&Data, sizeof (Data));
  ZeroMem (&VbhRes, sizeof (VbhRes));
  ZeroMem (BootAvbDigest, sizeof (BootAvbDigest));
  ZeroMem (OemPkSha256, sizeof (OemPkSha256));
  ZeroMem (BootPkSha256, sizeof (BootPkSha256));
  ZeroMem (RotSha256, sizeof (RotSha256));
  PkSource[0] = '\0';
  mNoAvbVbhValid = FALSE;
  mNoAvbVbmetaSize = 0;
  mNoAvbCmdlineDigestLen = 0;
  mNoAvbAlgorithmType = PABL_AVB_ALG_SHA256_RSA4096;
  mNoAvbHashtreeDisabled = FALSE;
  mNoAvbVerificationDisabled = FALSE;

  /* Never pass Color != GREEN on locked devices to avoid triggering SetFuse. */
  if (UseRealOrange && IsUnlocked ()) {
    Data.Color = ORANGE;
    Data.IsUnlocked = TRUE;
    Data.PublicKey = NULL;
    Data.PublicKeyLength = 0;
    AsciiStrCpyS (PkSource, sizeof (PkSource), "orange-unlocked");
  } else {
    UseRealOrange = FALSE;
    Data.Color = GREEN;
    Data.IsUnlocked = FALSE;
  }

  OemPkBuf = AllocateZeroPool (NO_AVB_MAX_OEM_PK_SIZE);
  BootPkBuf = AllocateZeroPool (NO_AVB_MAX_OEM_PK_SIZE);

  if (!UseRealOrange &&
      (OemPkBuf != NULL) &&
      !EFI_ERROR (ResolveNoAvbOemPublicKey (OemPkBuf, NO_AVB_MAX_OEM_PK_SIZE,
                                            &OemPkLen, PkSource,
                                            sizeof (PkSource))) &&
      (OemPkLen > 0)) {
    FromOemPartition = TRUE;
    Data.PublicKey = (CONST CHAR8 *)OemPkBuf;
    Data.PublicKeyLength = OemPkLen;
    ComputePublicKeyAndRotSha256 (OemPkBuf, OemPkLen, OemPkSha256, NULL);
  }

  InspectBootBufferAvb (OrigBootBuf, OrigBootSize, &HaveAvbFtr,
                        BootPkBuf, (BootPkBuf != NULL) ? NO_AVB_MAX_OEM_PK_SIZE : 0,
                        &BootPkLen, BootPkSha256,
                        &FtrOsVer, &FtrSpl, &HdrOsVer, &HdrSpl,
                        BootAvbDigest, &BootVbmSize);

  if (!UseRealOrange) {
    if (!FromOemPartition) {
      if ((BootPkBuf != NULL) && (BootPkLen > 0)) {
        Data.PublicKey = (CONST CHAR8 *)BootPkBuf;
        Data.PublicKeyLength = BootPkLen;
        AsciiStrCpyS (PkSource, sizeof (PkSource), "boot-fallback");
      } else {
        Data.PublicKey = (CONST CHAR8 *)FallbackPk;
        Data.PublicKeyLength = sizeof (FallbackPk);
        AsciiStrCpyS (PkSource, sizeof (PkSource), "static-fallback");
      }
    } else if ((BootPkLen > 0) &&
               (CompareMem (OemPkSha256, BootPkSha256, AVB_SHA256_DIGEST_SIZE) == 0)) {
      BootPkMatchesOem = TRUE;
    }
  }

  SelectNoAvbOsVerAndSpl (UseRealOrange ? FALSE : FromOemPartition,
                          UseRealOrange ? FALSE : BootPkMatchesOem,
                          FtrOsVer, FtrSpl, HdrOsVer, HdrSpl,
                          &Data.SystemVersion, &Data.SystemSecurityLevel);

  ComputeStandardAvb2VbhForNoAvb (Info,
                                  OrigBootBuf,
                                  OrigBootSize,
                                  UseRealOrange,
                                  HaveAvbFtr,
                                  BootAvbDigest,
                                  BootVbmSize,
                                  Data.SystemVersion,
                                  Data.SystemSecurityLevel,
                                  &VbhRes);

  /* Prefer OS version / SPL from verified AVB2 chain when RAM boot slice lacked footer. */
  if ((FtrOsVer == 0U || FtrSpl == 0U) &&
      (VbhRes.ChainOsVersion != 0U || VbhRes.ChainSecurityPatch != 0U)) {
    SelectNoAvbOsVerAndSpl (UseRealOrange ? FALSE : FromOemPartition,
                            TRUE,
                            (FtrOsVer != 0U) ? FtrOsVer : VbhRes.ChainOsVersion,
                            (FtrSpl != 0U)   ? FtrSpl   : VbhRes.ChainSecurityPatch,
                            HdrOsVer, HdrSpl,
                            &Data.SystemVersion, &Data.SystemSecurityLevel);
  }

  if (VbhRes.Valid) {
    CopyMem (mNoAvbVbhDigest, VbhRes.VbhSha256, AVB_SHA256_DIGEST_SIZE);
    CopyMem (mNoAvbCmdlineDigest, VbhRes.CmdlineDigest, VbhRes.CmdlineDigestLen);
    mNoAvbCmdlineDigestLen = VbhRes.CmdlineDigestLen;
    mNoAvbVbmetaSize = VbhRes.TotalVbmetaSize;
    mNoAvbAlgorithmType = VbhRes.AlgorithmType;
    mNoAvbHashtreeDisabled = VbhRes.HashtreeDisabled;
    mNoAvbVerificationDisabled = VbhRes.VerificationDisabled;
    mNoAvbVbhValid = TRUE;
  }

  if (UseRealOrange) {
    UINT8        UnlockedFlag = 1U;
    AvbSHA256Ctx RotCtx;

    ZeroMem (OemPkSha256, sizeof (OemPkSha256));
    avb_sha256_init (&RotCtx);
    avb_sha256_update (&RotCtx, &UnlockedFlag, sizeof (UnlockedFlag));
    CopyMem (RotSha256, avb_sha256_final (&RotCtx), AVB_SHA256_DIGEST_SIZE);
  } else {
    ComputePublicKeyAndRotSha256 ((CONST UINT8 *)Data.PublicKey,
                                  Data.PublicKeyLength,
                                  OemPkSha256,
                                  RotSha256);
  }
  BytesToHexLower (OemPkSha256, sizeof (OemPkSha256), PkHex, sizeof (PkHex));
  BytesToHexLower (RotSha256, sizeof (RotSha256), RotHex, sizeof (RotHex));
  BytesToHexLower (VbhRes.VbhSha256, sizeof (VbhRes.VbhSha256), VbhHex, sizeof (VbhHex));

  DEBUG ((EFI_D_ERROR,
          "NoAVB KeyMint: setting RoT/BootState/VBH (Color=%u Unlocked=%u PkLen=%u PkSrc=%a OsVer=0x%x SPL=0x%x HaveAvbFtr=%u ChainMatch=%u)\n",
          Data.Color, Data.IsUnlocked, Data.PublicKeyLength, PkSource,
          Data.SystemVersion, Data.SystemSecurityLevel, HaveAvbFtr,
          VbhRes.AllChainKeysMatch));
  DEBUG ((EFI_D_ERROR,
          "NoAVB KeyMint: VbhSource=%a (len=%u slices=%u alg=%a)\n",
          (VbhRes.SourceName[0] != '\0') ? VbhRes.SourceName : "none",
          VbhRes.TotalVbmetaSize,
          VbhRes.SliceCount,
          PablNoAvbAlgHashName (VbhRes.AlgorithmType)));
  DEBUG ((EFI_D_ERROR, "NoAVB KeyMint: VbhSha256=%a\n", VbhHex));
  DEBUG ((EFI_D_ERROR, "NoAVB KeyMint: PkSha256=%a\n", PkHex));
  DEBUG ((EFI_D_ERROR, "NoAVB KeyMint: RotSha256=%a\n", RotHex));

  {
    UINT64 TK0 = GetTimerCountms (), TK1, TK2, TK3, TK4;
    KmStatus = KeyMasterSetRotAndBootState (&Data);
    TK1 = GetTimerCountms ();
    DEBUG ((EFI_D_ERROR, "NoAVB KeyMint: KeyMasterSetRotAndBootState -> %r\n", KmStatus));

    VbhStatus = SetVerifiedBootHash ((CONST CHAR8 *)VbhRes.VbhSha256,
                                     sizeof (VbhRes.VbhSha256));
    TK2 = GetTimerCountms ();
    DEBUG ((EFI_D_ERROR, "NoAVB KeyMint: SetVerifiedBootHash+SPU -> %r\n", VbhStatus));

    {
      BccParams_t BccParams;
      EFI_STATUS  FrsStatus;

      ZeroMem (&BccParams, sizeof (BccParams));
      BccParams.Mode = Data.IsUnlocked ? kDiceModeDebug : kDiceModeMaintenance;
      FrsStatus = KeyMasterGetFRSAndUDS (&BccParams);
      TK3 = GetTimerCountms ();
      DEBUG ((EFI_D_ERROR, "NoAVB KeyMint: KeyMasterGetFRSAndUDS -> %r\n", FrsStatus));
      ZeroMem (&BccParams, sizeof (BccParams));

      TK4 = TK3;
      if (!EFI_ERROR (KmStatus) && !EFI_ERROR (FrsStatus)) {
        QCOM_VERIFIEDBOOT_PROTOCOL *VbIntf = (Info != NULL) ? Info->VbIntf : NULL;
        EFI_STATUS                 MilestoneStatus;

        if (VbIntf == NULL) {
          if (EFI_ERROR (gBS->LocateProtocol (&gEfiQcomVerifiedBootProtocolGuid,
                                              NULL, (VOID **)&VbIntf))) {
            VbIntf = NULL;
          }
        }
        if ((VbIntf != NULL) && (VbIntf->VBSendMilestone != NULL)) {
          MilestoneStatus = VbIntf->VBSendMilestone (VbIntf);
          TK4 = GetTimerCountms ();
          DEBUG ((EFI_D_ERROR, "NoAVB KeyMint: VBSendMilestone -> %r\n", MilestoneStatus));
        }
      }
    }
    DEBUG ((EFI_D_WARN, "[PABL-TIME] km=%lu vbh=%lu frs=%lu ms=%lu\n",
            TK1 - TK0, TK2 - TK1, TK3 - TK2, TK4 - TK3));
  }

  if (OemPkBuf != NULL) {
    FreePool (OemPkBuf);
  }
  if (BootPkBuf != NULL) {
    FreePool (BootPkBuf);
  }
}

BOOLEAN
GetNoAvbProvisionedVbmetaInfo (
  OUT UINT8       *OutCmdlineDigest,
  IN  UINTN       OutCmdlineDigestMax,
  OUT UINT32      *OutDigestLen,
  OUT UINT32      *OutVbmetaSize,
  OUT CONST CHAR8 **OutHashAlg,
  OUT BOOLEAN     *OutHashtreeDisabled,
  OUT BOOLEAN     *OutVerificationDisabled
  )
{
  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return FALSE;
  }
  if (OutHashtreeDisabled != NULL) {
    *OutHashtreeDisabled = mNoAvbHashtreeDisabled;
  }
  if (OutVerificationDisabled != NULL) {
    *OutVerificationDisabled = mNoAvbVerificationDisabled;
  }
  if (OutHashAlg != NULL) {
    *OutHashAlg = PablNoAvbAlgHashName (mNoAvbAlgorithmType);
  }
  if (!mNoAvbVbhValid || (mNoAvbCmdlineDigestLen == 0U)) {
    return FALSE;
  }
  if (OutCmdlineDigest != NULL) {
    if (OutCmdlineDigestMax < (UINTN)mNoAvbCmdlineDigestLen) {
      return FALSE;
    }
    CopyMem (OutCmdlineDigest, mNoAvbCmdlineDigest, mNoAvbCmdlineDigestLen);
  }
  if (OutDigestLen != NULL) {
    *OutDigestLen = mNoAvbCmdlineDigestLen;
  }
  if (OutVbmetaSize != NULL) {
    *OutVbmetaSize = mNoAvbVbmetaSize;
  }
  return TRUE;
}

BOOLEAN
GetNoAvbProvisionedVbmetaDigest (
  OUT UINT8  *OutDigest32,
  OUT UINT32 *OutVbmetaSize
  )
{
  if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
    return FALSE;
  }
  if (!mNoAvbVbhValid || OutDigest32 == NULL) {
    return FALSE;
  }
  CopyMem (OutDigest32, mNoAvbVbhDigest, AVB_SHA256_DIGEST_SIZE);
  if (OutVbmetaSize != NULL) {
    *OutVbmetaSize = mNoAvbVbmetaSize;
  }
  return TRUE;
}

STATIC EFI_STATUS
LoadImageAvb2Passthrough (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;
  CHAR8 *SystemPath = NULL;
  UINT32 SystemPathLen = 0;

  Info->HasPvmFw = FALSE;
  Info->PvmFwSizeActual = 0;

  GUARD (VBAllocateCmdLine (Info));
  GUARD (LoadImageNoAuth (Info));

  DEBUG ((EFI_D_ERROR,
          "AVB2 Passthrough: loaded %u images (skipping KeyMint/SPU/FRS/Milestone; StockABL VB=%u unlocked=%u)\n",
          (UINT32)Info->NumLoadedImages,
          HasStockAblVerifiedBootHandoff () ? 1U : 0U,
          IsStockAblUnlockedHandoff () ? 1U : 0U));

  if (!IsDynamicPartitionSupport () &&
      !IsRootCmdLineUpdated (Info)) {
    SystemPathLen = GetSystemPath (&SystemPath,
                                   Info->MultiSlotBoot,
                                   Info->BootIntoRecovery,
                                   (CHAR16 *)L"system",
                                   (CHAR8 *)"root",
                                   Info->FlashlessBoot);
    if (SystemPathLen == 0 || SystemPath == NULL) {
      DEBUG ((EFI_D_ERROR, "GetSystemPath failed!\n"));
      Status = EFI_LOAD_ERROR;
      goto Err;
    }
    Status = AppendVBCmdLine (Info, SystemPath);
  }
Err:
  if (SystemPath) {
    FreePool (SystemPath);
  }
  return Status;
}

STATIC EFI_STATUS
LoadImageNoAuthWrapper (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;
  CHAR8 *SystemPath = NULL;
  UINT32 SystemPathLen = 0;
  VOID *OrigBootBuf = Info->Images[0].ImageBuffer;
  UINTN OrigBootSize = Info->Images[0].ImageSize;

  GUARD (VBAllocateCmdLine (Info));
  GUARD (LoadImageNoAuth (Info));
  ProvisionKeyMintForNoAvb (Info, OrigBootBuf, OrigBootSize);

   if (!IsDynamicPartitionSupport () &&
        !IsRootCmdLineUpdated (Info)) {
    SystemPathLen = GetSystemPath (&SystemPath,
                                   Info->MultiSlotBoot,
                                   Info->BootIntoRecovery,
                                   (CHAR16 *)L"system",
                                   (CHAR8 *)"root",
                                   Info->FlashlessBoot);
    if (SystemPathLen == 0 || SystemPath == NULL) {
      DEBUG ((EFI_D_ERROR, "GetSystemPath failed!\n"));
      Status = EFI_LOAD_ERROR;
      goto Err;
    }
    Status = AppendVBCmdLine (Info, SystemPath);
  }
Err:
  if (SystemPath) {
    FreePool (SystemPath);
  }
  return Status;
}

STATIC EFI_STATUS
LoadImageAndAuthVB1 (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;
  CHAR8 StrPnameAscii[MAX_GPT_NAME_SIZE]; /* partition name starting with
                                             / and no suffix */
  CHAR8 PnameAscii[MAX_GPT_NAME_SIZE];
  CHAR8 *SystemPath = NULL;
  UINT32 SystemPathLen = 0;
  CHAR8 *Temp = NULL;

  GUARD (VBCommonInit (Info));
  GUARD (VBAllocateCmdLine (Info));
  GUARD (LoadImageNoAuth (Info));

  device_info_vb_t DevInfo_vb;
  DevInfo_vb.is_unlocked = IsUnlocked ();
  DevInfo_vb.is_unlock_critical = IsUnlockCritical ();
  Status = Info->VbIntf->VBDeviceInit (Info->VbIntf,
                                       (device_info_vb_t *)&DevInfo_vb);
  if (Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "Error during VBDeviceInit: %r\n", Status));
    return Status;
  }

  AsciiStrnCpyS (StrPnameAscii, ARRAY_SIZE (StrPnameAscii), "/",
                 AsciiStrLen ("/"));
  UnicodeStrToAsciiStrS (Info->Pname, PnameAscii, MAX_GPT_NAME_SIZE);
  if (Info->MultiSlotBoot) {
    AsciiStrnCatS (StrPnameAscii, ARRAY_SIZE (StrPnameAscii), PnameAscii,
                   AsciiStrLen (PnameAscii) - (MAX_SLOT_SUFFIX_SZ - 1));
  } else {
    AsciiStrnCatS (StrPnameAscii, ARRAY_SIZE (StrPnameAscii), PnameAscii,
                   AsciiStrLen (PnameAscii));
  }

  Status =
      Info->VbIntf->VBVerifyImage (Info->VbIntf, (UINT8 *)StrPnameAscii,
                                   (UINT8 *)Info->Images[0].ImageBuffer,
                                   Info->Images[0].ImageSize, &Info->BootState);
  if (Status != EFI_SUCCESS || Info->BootState == BOOT_STATE_MAX) {
    DEBUG ((EFI_D_ERROR, "VBVerifyImage failed with: %r\n", Status));
    return Status;
  }

  Status = Info->VbIntf->VBSendRot (Info->VbIntf);
  if (Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "Error sending Rot : %r\n", Status));
    return Status;
  }

  if (!IsRootCmdLineUpdated (Info)) {
    SystemPathLen = GetSystemPath (&SystemPath,
                                   Info->MultiSlotBoot,
                                   Info->BootIntoRecovery,
                                   (CHAR16 *)L"system",
                                   (CHAR8 *)"root",
                                   Info->FlashlessBoot);
    if (SystemPathLen == 0 || SystemPath == NULL) {
      DEBUG ((EFI_D_ERROR, "GetSystemPath failed!\n"));
      return EFI_LOAD_ERROR;
    }
    GUARD (AppendVBCmdLine (Info, DmVerityCmd));
    /* Copy only the portion after "root=" in the SystemPath */
    Temp = AsciiStrStr (SystemPath, "root=");
    if (Temp) {
      CopyMem (Temp, SystemPath + AsciiStrLen ("root=") + 1,
          SystemPathLen - AsciiStrLen ("root=") - 1);
      SystemPath[SystemPathLen - AsciiStrLen ("root=")] = '\0';
    }

    GUARD (AppendVBCmdLine (Info, SystemPath));
    GUARD (AppendVBCmdLine (Info, "\""));
  }
  GUARD (AppendVBCommonCmdLine (Info));
  GUARD (AppendVBCmdLine (Info, VerityMode));
  GUARD (AppendVBCmdLine (Info, VbVm[IsEnforcing ()].name));

  Info->VBData = NULL;
  return Status;
}

STATIC BOOLEAN
ResultShouldContinue (AvbSlotVerifyResult Result)
{
  switch (Result) {
  case AVB_SLOT_VERIFY_RESULT_ERROR_OOM:
  case AVB_SLOT_VERIFY_RESULT_ERROR_IO:
  case AVB_SLOT_VERIFY_RESULT_ERROR_INVALID_METADATA:
  case AVB_SLOT_VERIFY_RESULT_ERROR_UNSUPPORTED_VERSION:
  case AVB_SLOT_VERIFY_RESULT_ERROR_INVALID_ARGUMENT:
    return FALSE;

  case AVB_SLOT_VERIFY_RESULT_OK:
  case AVB_SLOT_VERIFY_RESULT_ERROR_VERIFICATION:
  case AVB_SLOT_VERIFY_RESULT_ERROR_ROLLBACK_INDEX:
  case AVB_SLOT_VERIFY_RESULT_ERROR_PUBLIC_KEY_REJECTED:
    return TRUE;
  }

  return FALSE;
}

STATIC EFI_STATUS
LEGetImageHash (QcomAsn1x509Protocol *pEfiQcomASN1X509Protocol,
        VB_HASH HashAlgorithm,
        UINT8 *Img, UINTN ImgSize,
        UINT8 *ImgHash, UINTN HashSize)
{
    EFI_STATUS Status = EFI_FAILURE;
    EFI_GUID *HashAlgorithmGuid;
    UINTN DigestSize = 0;
    EFI_HASH2_OUTPUT Hash2Output;
    EFI_HASH2_PROTOCOL *pEfiHash2Protocol = NULL;

    if (pEfiQcomASN1X509Protocol == NULL ||
        Img == NULL ||
        ImgHash == NULL) {
        DEBUG ((EFI_D_ERROR,
                "LEGetRSAPublicKeyInfoFromCertificate: Invalid pointer\n"));
        return EFI_INVALID_PARAMETER;
    }

    switch (HashAlgorithm) {
    case VB_SHA256:
        HashAlgorithmGuid = &gEfiHashAlgorithmSha256Guid;
        break;
    default:
        DEBUG ((EFI_D_ERROR,
            "VB: LEGetImageHash: not supported algorithm:%d\n", HashAlgorithm));
        Status = EFI_UNSUPPORTED;
        goto exit;
    }

    Status = gBS->LocateProtocol (&gEfiHash2ProtocolGuid,
                 NULL, (VOID **)&pEfiHash2Protocol);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
        "VB:LEGetImageHash: LocateProtocol unsuccessful!Status: %r\n", Status));
        goto exit;
    }

    Status = pEfiHash2Protocol->GetHashSize (pEfiHash2Protocol,
                HashAlgorithmGuid, &DigestSize);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
         "VB: LEGetImageHash: GetHashSize unsuccessful! Status: %r\n", Status));
        goto exit;
    }
    if (HashSize != DigestSize) {
        DEBUG ((EFI_D_ERROR,
            "VB: LEGetImageHash: Invalid size! HashSize: %d, DigestSize: %d\n"
            , HashSize, DigestSize));
        Status = EFI_FAILURE;
        goto exit;
    }
    Status = pEfiHash2Protocol->HashInit (pEfiHash2Protocol, HashAlgorithmGuid);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
            "VB: LEGetImageHash: HashInit unsuccessful! Status: %r\n", Status));
        goto exit;
    }
    Status = pEfiHash2Protocol->HashUpdate (pEfiHash2Protocol, Img, ImgSize);
    if (EFI_SUCCESS != Status) {

        DEBUG ((EFI_D_ERROR,
            "VB: LEGetImageHash: HashUpdate unsuccessful(Img)!Status: %r\n"
            , Status));
        goto exit;
    }
    Status = pEfiHash2Protocol->HashFinal (pEfiHash2Protocol, &Hash2Output);
    if (EFI_SUCCESS != Status) {

        DEBUG ((EFI_D_ERROR,
        "VB: LEGetImageHash: HashFinal unsuccessful! Status: %r\n", Status));
        goto exit;
    }
    gBS->CopyMem ((VOID *)ImgHash, (VOID *)&Hash2Output, DigestSize);
    Status = EFI_SUCCESS;

exit:
    return Status;
}

STATIC EFI_STATUS LEGetRSAPublicKeyInfoFromCertificate (
                QcomAsn1x509Protocol *pEfiQcomASN1X509Protocol,
                CERTIFICATE *Certificate,
                secasn1_data_type *Modulus,
                secasn1_data_type *PublicExp,
                UINT32 *PaddingType)
{
    EFI_STATUS Status = EFI_FAILURE;
    RSA RsaKey = {NULL};

    if (pEfiQcomASN1X509Protocol == NULL ||
        Certificate == NULL ||
        Modulus == NULL ||
        PublicExp == NULL ||
        PaddingType == NULL) {
        DEBUG ((EFI_D_ERROR,
                "LEGetRSAPublicKeyInfoFromCertificate: Invalid pointer\n"));
        return EFI_INVALID_PARAMETER;
    }

    Status = pEfiQcomASN1X509Protocol->ASN1X509GetRSAFromCert
                    (pEfiQcomASN1X509Protocol, Certificate, &RsaKey);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
            "VB: ASN1X509GetRSAFromCert unsuccessful! Status : %r\n", Status));
        goto exit;
    }
    Status = pEfiQcomASN1X509Protocol->ASN1X509GetKeymaterial
            (pEfiQcomASN1X509Protocol, &RsaKey, Modulus, PublicExp);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
            "VB: ASN1X509GetKeymaterial unsuccessful! Status: %r\n", Status));
        goto exit;
    }
    *PaddingType = CE_RSA_PAD_PKCS1_V1_5_SIG;
exit:
    return Status;
}

STATIC EFI_STATUS LEVerifyHashWithRSASignature (
                UINT8 *ImgHash,
                VB_HASH HashAlgorithm,
                secasn1_data_type *Modulus,
                secasn1_data_type *PublicExp,
                UINT32 PaddingType,
                CONST UINT8 *SignaturePtr,
                UINT32 SignatureLen)
{
    EFI_STATUS Status = EFI_FAILURE;
    CE_RSA_KEY Key = {0};
    BigInt ModulusBi;
    BigInt PublicExpBi;
    INT32 HashIdx;
    INT32 HashLen;
    VOID *PaddingInfo = NULL;
    QcomSecRsaProtocol *pEfiQcomSecRSAProtocol = NULL;
    SetMem (&Key, sizeof (CE_RSA_KEY), 0);

    if (ImgHash == NULL ||
        Modulus == NULL ||
        PublicExp == NULL ||
        SignaturePtr == NULL) {
        DEBUG ((EFI_D_ERROR, "LEVerifyHashWithRSASignature:Invalid pointer\n"));
        return EFI_INVALID_PARAMETER;
    }

    switch (HashAlgorithm) {
    case VB_SHA256:
        HashIdx = CE_HASH_IDX_SHA256;
        HashLen = VB_SHA256_SIZE;
        break;
    default:
        DEBUG ((EFI_D_ERROR,
                "VB: LEVerifySignature: Hash algorithm not supported\n"));
        Status = EFI_UNSUPPORTED;
        goto exit;
    }

    Key.N = AllocateZeroPool (sizeof (S_BIGINT));
    if (Key.N == NULL) {
        DEBUG ((EFI_D_ERROR,
                "VB: LEVerifySignature: mem allocation err for Key.N\n"));
        goto exit;
    }
    Key.e = AllocateZeroPool (sizeof (S_BIGINT));
    if (Key.e == NULL) {
        DEBUG ((EFI_D_ERROR,
                "VB: LEVerifySignature: mem allocation err for Key.e\n"));
        goto exit;
    }
    Status = gBS->LocateProtocol (&gEfiQcomSecRSAProtocolGuid,
                NULL, (VOID **) &pEfiQcomSecRSAProtocol);
    if ( Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
        "VB: LEVerifySignature: LocateProtocol failed, Status: %r\n", Status));
        goto exit;
    }

    Status = pEfiQcomSecRSAProtocol->SecRSABigIntReadBin (
            pEfiQcomSecRSAProtocol, Modulus->data, Modulus->Len, &ModulusBi);
    if ( Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
                "VB: LEVerifySignature: SecRSABigIntReadBin for Modulus failed!"
                "Status: %r\n", Status));
        goto exit;
    }
    Status = pEfiQcomSecRSAProtocol->SecRSABigIntReadBin (
        pEfiQcomSecRSAProtocol, PublicExp->data, PublicExp->Len,  &PublicExpBi);
    if ( Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: LEVerifySignature: SecRSABigIntReadBin for"
                        " Modulus failed! Status: %r\n", Status));
        goto exit;
    }

    Key.N->Bi = ModulusBi;
    Key.e->Bi = PublicExpBi;
    Key.e->Sign = S_BIGINT_POS;
    Key.Type = CE_RSA_KEY_PUBLIC;

    Status = pEfiQcomSecRSAProtocol->SecRSAVerifySig (pEfiQcomSecRSAProtocol,
                &Key, PaddingType,
                    PaddingInfo, HashIdx,
                    ImgHash, HashLen, (UINT8*)SignaturePtr, SignatureLen);

    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR,
        "VB: LEVerifySignature: SecRSAVerifySig failed! Status: %r\n", Status));
        goto exit;
    }

    DEBUG ((EFI_D_VERBOSE, "VB: LEVerifySignature: SecRSAVerifySig success!"
                      " Status: %r\n", Status));

    Status = EFI_SUCCESS;
exit:
    if (Key.N != NULL) {
        FreePool (Key.N);
    }
    if (Key.e != NULL) {
        FreePool (Key.e);
    }
    return Status;
}

STATIC EFI_STATUS LEVerifyHashWithSignature (
                    QcomAsn1x509Protocol *pEfiQcomASN1X509Protocol,
                    UINT8 *ImgHash, VB_HASH HashAlgorithm,
                    CERTIFICATE *Certificate,
                    CONST UINT8 *SignaturePtr,
                    UINT32 SignatureLen)
{
    EFI_STATUS Status = EFI_FAILURE;
    secasn1_data_type Modulus = {NULL};
    secasn1_data_type PublicExp = {NULL};
    UINT32 PaddingType = 0;

    if (pEfiQcomASN1X509Protocol == NULL ||
        ImgHash == NULL ||
        Certificate == NULL ||
        SignaturePtr == NULL) {
        DEBUG ((EFI_D_ERROR, "LEVerifyHashWithSignature: Invalid pointer\n"));
        return EFI_INVALID_PARAMETER;
    }

    /* TODO: get subject publick key info from certificate, implement new
                                                    algorithm in XBL*/
    /* XBL implemented by default sha256 and rsaEncryption with
                                                    PKCS1_V1_5 padding*/

    Status = LEGetRSAPublicKeyInfoFromCertificate (pEfiQcomASN1X509Protocol,
                Certificate, &Modulus, &PublicExp, &PaddingType);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: LEGetRSAPublicKeyInfoFromCertificate "
                      "unsuccessful! Status: %r\n", Status));
        goto exit;
    }

    Status = LEVerifyHashWithRSASignature (ImgHash, HashAlgorithm,
                &Modulus, &PublicExp, PaddingType,
                SignaturePtr, SignatureLen);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: LEVerifyHashWithSignature unsuccessful! "
                      "Status: %r\n", Status));
        goto exit;
    }
    Status = EFI_SUCCESS;
exit:
    return Status;
}

static BOOLEAN GetHeaderVersion (AvbSlotVerifyData *SlotData)
{
  BOOLEAN HeaderVersion = 0;
  UINTN LoadedIndex = 0;
  for (LoadedIndex = 0; LoadedIndex < SlotData->num_loaded_partitions;
         LoadedIndex++) {
    if ((!SlotData->loaded_partitions[LoadedIndex].partition_name) && 
      (avb_strcmp (SlotData->loaded_partitions[LoadedIndex].partition_name,
      "recovery") == 0))
      return ( (boot_img_hdr *)
        (SlotData->loaded_partitions[LoadedIndex].data))->header_version;
  }
  return HeaderVersion;
}

static VOID AddRequestedPartition (CHAR8 **RequestedPartititon, UINT32 Index)
{
  UINTN PartIndex = 0;
  for (PartIndex = 0; PartIndex < MAX_NUM_REQ_PARTITION; PartIndex++) {
    if (RequestedPartititon[PartIndex] == NULL) {
      RequestedPartititon[PartIndex] =
        avb_verify_partition_name[Index];
      break;
    }
  }
}

STATIC VOID
ComputeVbMetaDigest (AvbSlotVerifyData* SlotData, CHAR8* Digest) {
  size_t Index;
  AvbSHA256Ctx Ctx;
  avb_sha256_init (&Ctx);
  for (Index = 0; Index < SlotData->num_vbmeta_images; Index++) {
    avb_sha256_update (&Ctx,
                SlotData->vbmeta_images[Index].vbmeta_data,
                SlotData->vbmeta_images[Index].vbmeta_size);
  }
  avb_memcpy (Digest, avb_sha256_final(&Ctx), AVB_SHA256_DIGEST_SIZE);
}


static UINT32 ParseFooterOsVersion (CONST CHAR8 *Ptr, UINTN Size)
{
  UINT32 Major = 0;
  UINT32 Minor = 0;
  UINT32 SubMinor = 0;
  UINT32 Separator = 0;
  UINTN Index = 0;

  while (Index < Size) {
    if (Ptr[Index] == '.') {
      Separator++;
    }
    else if (Separator == 0) {
      Major *= 10;
      Major += Ptr[Index] - '0';
    }
    else if (Separator == 1) {
      Minor *= 10;
      Minor += Ptr[Index] - '0';
    }
    else if (Separator == 2) {
      SubMinor *= 10;
      SubMinor += Ptr[Index] - '0';
    }
    else {
      return 0;
    }

    Index++;
  }

  return ((Major << 14) | (Minor << 7) | SubMinor);
}


static UINT32 ParseFooterSecPatch (CONST CHAR8 *Ptr, UINTN Size)
{
  UINT32 Year = 0;
  UINT32 Month = 0;
  UINT32 Day = 0;
  UINT32 Separator = 0;
  UINTN Index = 0;

  while (Index < Size) {
    if (Ptr[Index] == '-') {
      Separator++;
    }
    else if (Separator == 0) {
      Year *= 10;
      Year += Ptr[Index] - '0';
    }
    else if (Separator == 1) {
      Month *= 10;
      Month += Ptr[Index] - '0';
    }
    else if (Separator == 2) {
      Day *= 10;
      Day += Ptr[Index] - '0';
    }
    else {
      return 0;
    }

    Index++;
  }

  if (Year == 0 ||
    Year < 2000 ||
    Month == 0 ||
    Month > 12 ||
    Day == 0 ||
    Day > 31) {
    return 0;
  }

  return ((Day << 11) | ((Year - 2000) << 4) | Month);
}


static EFI_STATUS GetOsVerAndSecPactchLevel (AvbSlotVerifyData *SlotData,
                                             boot_img_hdr *BootImgHdr,
                                             UINT32 *OsVersion,
                                             UINT32 *SecPatch)
{
  CONST CHAR8 *PropValPtr  = NULL;
  UINTN PropValSize = 0;
  UINT32 OsVersionRaw;
  size_t Index;

  /* Check if boot image is chained parttion.
   */

  for (Index = 1; Index < SlotData->num_vbmeta_images; Index++) {
    if (avb_strcmp (SlotData->vbmeta_images[Index].partition_name, "boot")
        == 0 ) {
        break;
      }
  }

  if (Index >= SlotData->num_vbmeta_images) {
    /* Extract os_version and security_patch from vbmeta instead */
    Index = 0;
  }

  PropValPtr = avb_property_lookup (SlotData->vbmeta_images[Index].vbmeta_data,
                                    SlotData->vbmeta_images[Index].vbmeta_size,
                                    "com.android.build.boot.os_version",
                                    0,
                                    &PropValSize);
  if (PropValPtr != NULL) {
    *OsVersion = ParseFooterOsVersion (PropValPtr, PropValSize);
    if (*OsVersion == 0) {
      DEBUG ((EFI_D_ERROR, "Footer os_version format invalid\n"));
      return EFI_INVALID_PARAMETER;
    }
  }
  else {
    DEBUG ((EFI_D_ERROR, "Footer osP_version prop not found \n"));
    goto Try_Header;
  }

  PropValPtr = NULL;
  PropValPtr = avb_property_lookup (SlotData->vbmeta_images[Index].vbmeta_data,
                                    SlotData->vbmeta_images[Index].vbmeta_size,
                                    "com.android.build.boot.security_patch",
                                    0,
                                    &PropValSize);
  if (PropValPtr != NULL) {
    *SecPatch = ParseFooterSecPatch (PropValPtr, PropValSize);
    if (*SecPatch == 0) {
      DEBUG ((EFI_D_ERROR, "Footer security_patch format invalid\n"));
      return EFI_INVALID_PARAMETER;
    }
  }
  else {
    DEBUG ((EFI_D_ERROR, "Footer SecPatch prop not found \n"));
    goto Try_Header;
  }

  DEBUG ((EFI_D_INFO, "Ftr OsVer:0x%x SPL:0x%x\n", *OsVersion, *SecPatch));
  return EFI_SUCCESS;

Try_Header:

  if (BootImgHdr->header_version >= BOOT_HEADER_VERSION_THREE) {
    OsVersionRaw = ((boot_img_hdr_v3 *)BootImgHdr)->os_version;
  }
  else {
    OsVersionRaw = ((boot_img_hdr *)BootImgHdr)->os_version;
  }

  if (OsVersionRaw == 0) {
    DEBUG ((EFI_D_ERROR, "Boot image header OS version == 0 \n"));
    return EFI_INVALID_PARAMETER;
  }

  *OsVersion = (OsVersionRaw >> 11) & 0x1FFFFF;
  if (*OsVersion == 0) {
    DEBUG ((EFI_D_ERROR, "Header Os Version format invalid\n"));
    return EFI_INVALID_PARAMETER;
  }

  *SecPatch = OsVersionRaw & 0x7FF;
  if (*SecPatch == 0) {
    DEBUG ((EFI_D_ERROR, "Header security patch format invalid\n"));
    return EFI_INVALID_PARAMETER;
  }

  DEBUG ((EFI_D_INFO, "Hdr OsVer:0x%x SPL:0x%x\n", *OsVersion, *SecPatch));
  return EFI_SUCCESS;
}


STATIC BOOLEAN
IsValidPartition (Slot *Slot, CONST CHAR16 *Name)
{
  CHAR16 PartiName[MAX_GPT_NAME_SIZE] = {0};
  EFI_STATUS Status;
  INT32 Index;

  Status = StrnCpyS (PartiName, (UINTN)MAX_GPT_NAME_SIZE, Name, StrLen (Name));
  if (Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "Copy failed for Partition Name\n"));
    goto out;
  }
  /* If *Slot is filled, it means that it's for multi-slot */
  if (Slot) {
     Status = StrnCatS (PartiName, MAX_GPT_NAME_SIZE,
                      Slot->Suffix, StrLen (Slot->Suffix));
     if (Status != EFI_SUCCESS) {
       DEBUG ((EFI_D_ERROR, "Issue in Partition Name or slot suffix\n"));
       goto out;
     }
  }

  Index = GetPartitionIndex (PartiName);

  return (Index == INVALID_PTN ||
          Index >= MAX_NUM_PARTITIONS) ?
          FALSE : TRUE;
out:
  return FALSE;
}


STATIC EFI_STATUS
__attribute__ ((unused))
LoadImageAndAuthVB2 (BootInfo *Info, BOOLEAN HibernationResume,
                        BOOLEAN SetRotAndBootStateAndVBH
#ifndef USE_DUMMY_BCC
                        , BccParams_t *BccParams
#endif
                    )
{
  EFI_STATUS Status = EFI_SUCCESS;
  AvbSlotVerifyResult Result;
  AvbSlotVerifyData *SlotData = NULL;
  VB2Data *VBData = NULL;
  AvbOpsUserData *UserData = NULL;
  AvbOps *Ops = NULL;
  CHAR8 PnameAscii[MAX_GPT_NAME_SIZE] = {0};
  CHAR8 *SlotSuffix = NULL;
  BOOLEAN AllowVerificationError = IsUnlocked ();
  CHAR8 *RequestedPartitionAll[MAX_NUM_REQ_PARTITION + 1] = {NULL};
  CHAR8 **RequestedPartition = NULL;
  UINTN NumRequestedPartition = 0;
  UINT32 ImageHdrSize = BOOT_IMG_MAX_PAGE_SIZE;
  UINT32 PageSize = 0;
  UINT32 ImageSizeActual = 0;
  VOID *ImageBuffer = NULL;
  UINTN ImageSize = 0;
  VOID *VendorBootImageBuffer = NULL;
  UINTN VendorBootImageSize = 0;
  VOID *RecoveryImageBuffer = NULL;
  UINTN RecoveryImageSize = 0;
  KMRotAndBootState Data = {0};
  boot_img_hdr *BootImgHdr = NULL;
  AvbSlotVerifyFlags VerifyFlags =
      AllowVerificationError ? AVB_SLOT_VERIFY_FLAGS_ALLOW_VERIFICATION_ERROR
                             : AVB_SLOT_VERIFY_FLAGS_NONE;
  AvbHashtreeErrorMode VerityFlags =
      AVB_HASHTREE_ERROR_MODE_MANAGED_RESTART_AND_EIO;
  CHAR8 Digest[AVB_SHA256_DIGEST_SIZE];
  #ifndef AUTO_VIRT_ABL
  BOOLEAN UpdateRollback = FALSE;
  #endif
  BOOLEAN UpdateRollbackIndex = FALSE;

  Info->BootState = RED;
  if (!HibernationResume) {
    GUARD (VBCommonInit (Info));
    GUARD (VBAllocateCmdLine (Info));
  }

  UserData = avb_calloc (sizeof (AvbOpsUserData));
  if (UserData == NULL) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to allocate AvbOpsUserData\n"));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }

  Ops = AvbOpsNew (UserData);
  if (Ops == NULL) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to allocate AvbOps\n"));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }
  UserData->IsMultiSlot = Info->MultiSlotBoot;

  if (Info->MultiSlotBoot) {
    UnicodeStrToAsciiStrS (Info->Pname, PnameAscii, MAX_GPT_NAME_SIZE);
    if ((MAX_SLOT_SUFFIX_SZ + 1) > AsciiStrLen (PnameAscii)) {
      DEBUG ((EFI_D_ERROR, "ERROR: Can not determine slot suffix\n"));
      Status = EFI_INVALID_PARAMETER;
      goto out;
    }
    SlotSuffix = &PnameAscii[AsciiStrLen (PnameAscii) - MAX_SLOT_SUFFIX_SZ + 1];
  } else {
     SlotSuffix = "\0";
  }

#ifndef AUTO_VIRT_ABL
  /* Check if slot is bootable and call into TZ to update rollback version.
   * This is similar to the update done later for vbmeta bound images.
   * However, here we call into TZ irrespective of version check and let
   * the secure environment make the decision on updating rollback version
   */

  UpdateRollback = avb_should_update_rollback (UserData->IsMultiSlot);
  if (UpdateRollback) {
    Status = UpdateRollbackSyscall ();
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR, "LoadImageAndAuthVB2: Error int TZ Rollback Version "
               "syscall; ScmCall Status: (0x%x)\r\n", Status));
      goto out;
    }
  }
#endif

  DEBUG ((EFI_D_VERBOSE, "Slot: %a, allow verification error: %a\n", SlotSuffix,
          BooleanString[AllowVerificationError].name));

  if ( !IsEnforcing () )
    VerifyFlags |= AVB_SLOT_VERIFY_FLAGS_RESTART_CAUSED_BY_HASHTREE_CORRUPTION;

  RequestedPartition = RequestedPartitionAll;

  /* Get the header from info if boot already stored in it */
  if (Info->Images[IMG_BOOT].ImageBuffer) {
    Info->HeaderVersion = ((boot_img_hdr *)
                          (Info->Images[IMG_BOOT].ImageBuffer))->header_version;
  }

  if ( ( (!Info->MultiSlotBoot) ||
           IsDynamicPartitionSupport ()) &&
           (Info->BootIntoRecovery &&
           !IsBuildUseRecoveryAsBoot () &&
           !IsRecoveryHasNoKernel ())) {
    if (!Info->MultiSlotBoot)
              VerifyFlags = VerifyFlags | AVB_SLOT_VERIFY_FLAGS_NO_VBMETA_PARTITION;
    AddRequestedPartition (RequestedPartitionAll, IMG_RECOVERY);
    NumRequestedPartition += 1;
    Result = avb_slot_verify (Ops, (CONST CHAR8 *CONST *)RequestedPartition,
               SlotSuffix, VerifyFlags, VerityFlags, &SlotData);
    if (AllowVerificationError &&
               ResultShouldContinue (Result)) {
      DEBUG ((EFI_D_VERBOSE, "State: Unlocked, AvbSlotVerify returned "
                          "%a, continue boot\n",
              avb_slot_verify_result_to_string (Result)));
    } else if (Result != AVB_SLOT_VERIFY_RESULT_OK) {
      DEBUG ((EFI_D_ERROR, "ERROR: Device State %a,AvbSlotVerify returned %a\n",
             AllowVerificationError ? "Unlocked" : "Locked",
            avb_slot_verify_result_to_string (Result)));
      Status = EFI_LOAD_ERROR;
      Info->BootState = RED;
      goto out;
    }
    if (SlotData == NULL) {
      Status = EFI_LOAD_ERROR;
      Info->BootState = RED;
      goto out;
    }

    if (!Info->Images[IMG_BOOT].ImageBuffer) {
      Info->HeaderVersion = GetHeaderVersion (SlotData);
    }
    DEBUG ((EFI_D_VERBOSE,
                    "Recovery HeaderVersion %d \n", Info->HeaderVersion));

    if (Info->HeaderVersion >= BOOT_HEADER_VERSION_THREE) {
       AddRequestedPartition (RequestedPartitionAll, IMG_DTBO);
       NumRequestedPartition += 1;

       if (!HibernationResume) {
         AddRequestedPartition (RequestedPartitionAll, IMG_DTBO);
         NumRequestedPartition += 1;
       }
       if (SlotData != NULL) {
          avb_slot_verify_data_free (SlotData);
       }
       Result = avb_slot_verify (Ops, (CONST CHAR8 *CONST *)RequestedPartition,
                  SlotSuffix, VerifyFlags, VerityFlags, &SlotData);
    }
  } else {
    Slot CurrentSlot = {{0}};
    VOID *ImageHdrBuffer = NULL;
    UINT32 ImageHdrSize = 0;

    if (!Info->Images[IMG_BOOT].ImageBuffer) {
      Status = LoadBootImageHeader (Info, &ImageHdrBuffer, &ImageHdrSize);

      if (Status != EFI_SUCCESS ||
          ImageHdrBuffer ==  NULL) {
        DEBUG ((EFI_D_ERROR,
                       "ERROR: Failed to load image header: %r\n", Status));
        Info->BootState = RED;
        goto out;
      } else if (ImageHdrSize < sizeof (boot_img_hdr)) {
        DEBUG ((EFI_D_ERROR,
                "ERROR: Invalid image header size: %u\n", ImageHdrSize));
        Info->BootState = RED;
        FreePages (ImageHdrBuffer,
                   ALIGN_PAGES (BOOT_IMG_MAX_PAGE_SIZE, ALIGNMENT_MASK_4KB));
        Status = EFI_BAD_BUFFER_SIZE;
        goto out;
      }
      Info->HeaderVersion = ((boot_img_hdr *)(ImageHdrBuffer))->header_version;
    }
    DEBUG ((EFI_D_VERBOSE, "Header version  %d\n", Info->HeaderVersion));

    if (!Info->NumLoadedImages) {
      AddRequestedPartition (RequestedPartitionAll, IMG_BOOT);
      NumRequestedPartition += 1;
    }

    if (!HibernationResume) {
      AddRequestedPartition (RequestedPartitionAll, IMG_DTBO);
      NumRequestedPartition += 1;
    }

    if (Info->MultiSlotBoot) {
        CurrentSlot = GetCurrentSlotSuffix ();
    }

    /* Load vendor boot in following conditions
     * 1. In Case of header version 3
     * 2. valid partititon.
     */

    if (IsValidPartition (&CurrentSlot, L"vendor_boot") &&
       Info->HeaderVersion >= BOOT_HEADER_VERSION_THREE) {
      AddRequestedPartition (RequestedPartitionAll, IMG_VENDOR_BOOT);
      NumRequestedPartition += 1;
    } else {
      DEBUG ((EFI_D_VERBOSE, "Invalid vendor_boot partition. Skipping\n"));
    }

    if (Info->BootIntoRecovery &&
        !IsBuildUseRecoveryAsBoot () &&
        IsRecoveryHasNoKernel ()) {
      AddRequestedPartition (RequestedPartitionAll, IMG_RECOVERY);
      NumRequestedPartition += 1;
    }

    if ((Info->HasBootInitRamdisk) &&
       (Info->HeaderVersion >= BOOT_HEADER_VERSION_FOUR)) {
      AddRequestedPartition (RequestedPartitionAll, IMG_INIT_BOOT);
      NumRequestedPartition += 1;
    }

    if (Info->HasPvmFw) {
      AddRequestedPartition (RequestedPartitionAll, IMG_PVMFW);
      NumRequestedPartition += 1;
    }

    Result = avb_slot_verify (Ops, (CONST CHAR8 *CONST *)RequestedPartition,
                SlotSuffix, VerifyFlags, VerityFlags, &SlotData);
    if (ImageHdrBuffer) {
       FreePages (ImageHdrBuffer,
                  ALIGN_PAGES (BOOT_IMG_MAX_PAGE_SIZE, ALIGNMENT_MASK_4KB));
    }
  }

  if (SlotData == NULL) {
    Status = EFI_LOAD_ERROR;
    Info->BootState = RED;
    goto out;
  }

  if (AllowVerificationError && ResultShouldContinue (Result)) {
    DEBUG ((EFI_D_VERBOSE, "State: Unlocked, AvbSlotVerify returned "
                           "%a, continue boot\n",
                           avb_slot_verify_result_to_string (Result)));
  } else if (Result != AVB_SLOT_VERIFY_RESULT_OK) {
    DEBUG ((EFI_D_ERROR, "ERROR: Device State %a, AvbSlotVerify returned %a\n",
                          AllowVerificationError ? "Unlocked" : "Locked",
                          avb_slot_verify_result_to_string (Result)));
    Status = EFI_LOAD_ERROR;
    Info->BootState = RED;
    goto out;
  } else {
    UpdateRollbackIndex = TRUE;
    DEBUG ((EFI_D_INFO, "VB2: UpdateRollbackIndex flag set \n"));
  }

  for (UINTN ReqIndex = 0; ReqIndex < NumRequestedPartition; ReqIndex++) {
    DEBUG ((EFI_D_VERBOSE, "Requested Partition: %a\n",
            RequestedPartition[ReqIndex]));
    for (UINTN LoadedIndex = 0; LoadedIndex < SlotData->num_loaded_partitions;
         LoadedIndex++) {
      if (SlotData->loaded_partitions[LoadedIndex].partition_name) {
        DEBUG ((EFI_D_VERBOSE, "Loaded Partition: %a\n",
                SlotData->loaded_partitions[LoadedIndex].partition_name));
        if (!AsciiStrnCmp (
              RequestedPartition[ReqIndex],
              SlotData->loaded_partitions[LoadedIndex].partition_name,
              AsciiStrLen (
                  SlotData->loaded_partitions[LoadedIndex].partition_name))) {
          if (Info->NumLoadedImages >= ARRAY_SIZE (Info->Images)) {
            DEBUG ((EFI_D_ERROR, "NumLoadedPartition"
                               "(%d) too large "
                               "max images(%d)\n",
                    Info->NumLoadedImages, ARRAY_SIZE (Info->Images)));
            Status = EFI_LOAD_ERROR;
            Info->BootState = RED;
            goto out;
          }
          Info->Images[Info->NumLoadedImages].Name =
              SlotData->loaded_partitions[LoadedIndex].partition_name;
          Info->Images[Info->NumLoadedImages].ImageBuffer =
              SlotData->loaded_partitions[LoadedIndex].data;
          Info->Images[Info->NumLoadedImages].ImageSize =
              SlotData->loaded_partitions[LoadedIndex].data_size;
          Info->NumLoadedImages++;
          break;
        }
      }
    }
  }

  if (Info->NumLoadedImages < NumRequestedPartition) {
    DEBUG ((EFI_D_ERROR, "ERROR: AvbSlotVerify slot data error: num of "
                         "loaded partitions %d, requested %d\n",
            Info->NumLoadedImages, NumRequestedPartition));
    Status = EFI_LOAD_ERROR;
    goto out;
  }

  DEBUG ((EFI_D_VERBOSE, "Total loaded partition %d\n", Info->NumLoadedImages));

  if (UpdateRollbackIndex == TRUE) {

    AvbIOResult AvbStatus = AVB_IO_RESULT_OK;
    UINT64 CurrentValue;
    UINT64 StoredValue;
    UINT32 Idx;

    for (Idx = 0; Idx < AVB_MAX_NUMBER_OF_ROLLBACK_INDEX_LOCATIONS; Idx++) {
      CurrentValue = SlotData->rollback_indexes[Idx];
      if (CurrentValue != 0) {
        AvbStatus = Ops->read_rollback_index (Ops, Idx, &StoredValue);
        if (AvbStatus == AVB_IO_RESULT_OK) {
          if (StoredValue < CurrentValue) {
            AvbStatus = Ops->write_rollback_index (Ops, Idx, CurrentValue);
          }
        }
      }

      if (AvbStatus == AVB_IO_RESULT_ERROR_OOM) {
        Status = EFI_OUT_OF_RESOURCES;
        goto out;
      } else if (AvbStatus != AVB_IO_RESULT_OK) {
        DEBUG ((EFI_D_ERROR, "Error getting rollback index for slot.\n"));
        Status = EFI_DEVICE_ERROR;
        goto out;
      }
    }
    DEBUG ((EFI_D_INFO, "VB2: UpdateRollbackIndex done. \n"));
  }

  VBData = (VB2Data *)avb_calloc (sizeof (VB2Data));
  if (VBData == NULL) {
    DEBUG ((EFI_D_ERROR, "ERROR: Failed to allocate VB2Data\n"));
    Status = EFI_OUT_OF_RESOURCES;
    goto out;
  }
  VBData->Ops = Ops;
  VBData->SlotData = SlotData;
  Info->VBData = (VOID *)VBData;

  GUARD_OUT (GetImage (Info, &ImageBuffer, &ImageSize,
                    ( (!Info->MultiSlotBoot ||
                     IsDynamicPartitionSupport ()) &&
                     (Info->BootIntoRecovery &&
                     !IsBuildUseRecoveryAsBoot () &&
                     !IsRecoveryHasNoKernel ())) ?
                     "recovery" : "boot"));

  if (ImageSize < sizeof (boot_img_hdr)) {
    DEBUG ((EFI_D_ERROR, "Invalid boot image header size: %u\n", ImageSize));
    Status = EFI_BAD_BUFFER_SIZE;
    goto out;
  }

  BootImgHdr = (boot_img_hdr *)ImageBuffer;

  if (BootImgHdr->header_version >= BOOT_HEADER_VERSION_THREE) {
    GUARD_OUT (GetImage (Info, &VendorBootImageBuffer,
                         &VendorBootImageSize, "vendor_boot"));

  if (Info->BootIntoRecovery &&
      IsRecoveryHasNoKernel ()) {
      GUARD_OUT (GetImage (Info, &RecoveryImageBuffer, &RecoveryImageSize,
                           "recovery"));
    }
  }

  Status = CheckImageHeader (ImageBuffer, ImageHdrSize,
                             VendorBootImageBuffer, VendorBootImageSize,
                             &ImageSizeActual, &PageSize,
                             Info->BootIntoRecovery, RecoveryImageBuffer);
  if (Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "Invalid boot image header:%r\n", Status));
    goto out;
  }

  if (AllowVerificationError) {
    Info->BootState = ORANGE;
  } else {
    if (UserData->IsUserKey) {
      Info->BootState = YELLOW;
    } else {
      Info->BootState = GREEN;
    }
  }

  if (!HibernationResume) {
    /* command line */
    GUARD_OUT (AppendVBCommonCmdLine (Info));
    GUARD_OUT (AppendVBCmdLine (Info, SlotData->cmdline));
  }
  /* Set Rot & Boot State*/
  Data.Color = Info->BootState;
  Data. IsUnlocked = AllowVerificationError;
  Data.PublicKeyLength = UserData->PublicKeyLen;
  Data.PublicKey = UserData->PublicKey;

  GUARD_OUT (GetOsVerAndSecPactchLevel (SlotData,
                                        BootImgHdr,
                                        &Data.SystemVersion,
                                        &Data.SystemSecurityLevel));

  if (!SetRotAndBootStateAndVBH) {
    GUARD_OUT (KeyMasterSetRotAndBootState (&Data));

    ComputeVbMetaDigest (SlotData, (CHAR8 *)&Digest);
    GUARD_OUT (SetVerifiedBootHash ((CONST CHAR8 *)&Digest, sizeof (Digest)));
    DEBUG ((EFI_D_INFO, "VB2: Authenticate complete! boot state is: %a\n",
            VbSn[Info->BootState].name));
  }

#ifndef USE_DUMMY_BCC
  if (Info->HasPvmFw) {
    EFI_STATUS BccStatus = PopulateBccParams (SlotData,
                                              Info->BootIntoRecovery,
                                              BccParams);
    if (BccStatus != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB2: PopulateBccParams failed with Status: %r\n",
                BccStatus));
    }
  }
#endif
#ifdef ENABLE_LE_VARIANT // Only in case where AVB is enabled on LE Build.
  if (!IsRootCmdLineUpdated (Info)) {
    CHAR8 *SystemPath = NULL;
    UINT32 SystemPathLen = 0;
    SystemPathLen = GetSystemPath (&SystemPath, Info->MultiSlotBoot,
                                   Info->BootIntoRecovery, (CHAR16 *)L"system",
                                   (CHAR8 *)"root", Info->FlashlessBoot);
    if (SystemPathLen == 0 ||
        SystemPath == NULL) {
      return EFI_LOAD_ERROR;
    }
    GUARD (AppendVBCmdLine (Info, SystemPath));
  }
#endif
out:
  if (Status != EFI_SUCCESS) {
    if (SlotData != NULL) {
      avb_slot_verify_data_free (SlotData);
    }
    if (Ops != NULL) {
      AvbOpsFree (Ops);
    }
    if (VBData != NULL) {
      avb_free (VBData);
    }
    Info->BootState = RED;
    if (Info->MultiSlotBoot) {
      HandleActiveSlotUnbootable (FALSE);
      /* HandleActiveSlotUnbootable should have swapped slots and
       * reboot the device. If no bootable slot found, enter fastboot
       */
      DEBUG ((EFI_D_WARN, "No bootable slots found enter fastboot mode\n"));
    } else {
       DEBUG ((EFI_D_WARN,
           "Non Multi-slot: Unbootable entering fastboot mode\n"));
    }
  }

  if (UserData) {
    avb_free (UserData);
  }
  DEBUG ((EFI_D_INFO, "VB2: boot state: %a(%d)\n",
        VbSn[Info->BootState].name, Info->BootState));
  return Status;
}

STATIC EFI_STATUS
DisplayVerifiedBootScreen (BootInfo *Info)
{
  EFI_STATUS Status = EFI_SUCCESS;
  CHAR8 FfbmStr[FFBM_MODE_BUF_SIZE] = {'\0'};

  if (GetAVBVersion () < AVB_1) {
    return EFI_SUCCESS;
  }

  if (!StrnCmp (Info->Pname, L"boot", StrLen (L"boot"))) {
    Status = GetFfbmCommand (FfbmStr, FFBM_MODE_BUF_SIZE);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_VERBOSE, "No Ffbm cookie found, ignore: %r\n", Status));
      FfbmStr[0] = '\0';
    }
  }

  DEBUG ((EFI_D_VERBOSE, "Boot State is : %d\n", Info->BootState));
  switch (Info->BootState) {
  case RED:
    Status = DisplayVerifiedBootMenu (DISPLAY_MENU_RED);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_INFO,
              "Your device is corrupt. It can't be trusted and will not boot."
              "\nYour device will shutdown in 30s\n"));
    }
    MicroSecondDelay (30000000);
    ShutdownDevice ();
    break;
  case YELLOW:
    Status = DisplayVerifiedBootMenu (DISPLAY_MENU_YELLOW);
    if (Status == EFI_SUCCESS) {
      WaitForExitKeysDetection ();
    } else {
      DEBUG ((EFI_D_INFO, "Your device has loaded a different operating system."
                          "\nWait for 5 seconds before proceeding\n"));
    }
    break;
  case ORANGE:
    if (FfbmStr[0] != '\0' && !TargetBuildVariantUser ()) {
      DEBUG ((EFI_D_VERBOSE, "Device will boot into FFBM mode\n"));
    } else {
      Status = DisplayVerifiedBootMenu (DISPLAY_MENU_ORANGE);
      if (Status == EFI_SUCCESS) {
        WaitForExitKeysDetection ();
      } else {
        DEBUG (
            (EFI_D_INFO, "Device is unlocked, Skipping boot verification\n"));
      }
    }
    break;
  default:
    break;
  }

  /* dm-verity warning */
  if ( !IsEnforcing () &&
       !Info->BootIntoRecovery) {
      Status = DisplayVerifiedBootMenu (DISPLAY_MENU_EIO);
      if (Status == EFI_SUCCESS) {
        WaitForExitKeysDetection ();
      } else {
        DEBUG ((EFI_D_INFO, "The dm-verity is not started in restart mode." \
              "\nWait for 30 seconds before proceeding\n"));
      }
  }

  return EFI_SUCCESS;
}

STATIC EFI_STATUS LoadImageAndAuthForLE (BootInfo *Info)
{
    EFI_STATUS Status = EFI_SUCCESS;
    QcomAsn1x509Protocol *QcomAsn1X509Protocal = NULL;
    CONST UINT8 *OemCertFile = LeOemCertificate;
    UINTN OemCertFileLen = sizeof (LeOemCertificate);
    CERTIFICATE OemCert = {NULL};
    UINTN HashSize;
    UINT8 *ImgHash = NULL;
    UINTN ImgSize;
    VB_HASH HashAlgorithm;
    UINT8 *SigAddr = NULL;
    UINT32 SigSize = 0;
    CHAR8 *SystemPath = NULL;
    UINT32 SystemPathLen = 0;
    UINT32 PageSize = 0;
    BOOLEAN SecureDevice = FALSE;
    KMRotAndBootStateForLE Data = {0};
    secasn1_data_type Modulus = {NULL};
    secasn1_data_type PublicExp = {NULL};
    UINT32 PaddingType = 0;

    /*Load image*/
    GUARD (VBAllocateCmdLine (Info));
    GUARD (VBCommonInit (Info));

    Status = IsSecureDevice (&SecureDevice);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: Failed read device state: %r\n", Status));
        return Status;
    }

    /* In case of flashless LE devices images are already loaded and verified
     * by previous bootloaders, so just fill the BootInfo structure with
     * required parameters
     */
    if (Info->FlashlessBoot) {
      GUARD (LocateImageNoAuth (Info, &PageSize));
      goto skip_verification;
    } else {
      GUARD (LoadImageNoAuth (Info));
    }

    /* Locate QcomAsn1x509Protocol*/
    Status = gBS->LocateProtocol (&gEfiQcomASN1X509ProtocolGuid, NULL,
                                 (VOID **)&QcomAsn1X509Protocal);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: Error LocateProtocol "
                      "gEfiQcomASN1X509ProtocolGuid: %r\n", Status));
        return Status;
    }

    /* Read OEM certificate from the embedded header file */
    Status = QcomAsn1X509Protocal->ASN1X509VerifyOEMCertificate
                (QcomAsn1X509Protocal, OemCertFile, OemCertFileLen, &OemCert);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: Error during "
                      "ASN1X509VerifyOEMCertificate: %r\n", Status));
        return Status;
    }

    /* Initialize Verified Boot*/
    device_info_vb_t DevInfo_vb;
    DevInfo_vb.is_unlocked = IsUnlocked ();
    DevInfo_vb.is_unlock_critical = IsUnlockCritical ();
    Status = Info->VbIntf->VBDeviceInit (Info->VbIntf,
                                        (device_info_vb_t *)&DevInfo_vb);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: Error during VBDeviceInit: %r\n", Status));
        return Status;
    }

    /*Calculate kernel image hash, SHA256 is used by default*/
    HashAlgorithm = VB_SHA256;
    HashSize = VB_SHA256_SIZE;
    ImgSize = Info->Images[0].ImageSize;
    ImgHash = AllocateZeroPool (HashSize);
    if (ImgHash == NULL) {
        DEBUG ((EFI_D_ERROR, "kernel image hash buffer allocation failed!\n"));
        Status = EFI_OUT_OF_RESOURCES;
        return Status;
    }
    Status = LEGetImageHash (QcomAsn1X509Protocal, HashAlgorithm,
                (UINT8 *)Info->Images[0].ImageBuffer,
                ImgSize, ImgHash, HashSize);
    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: Error during VBGetImageHash: %r\n", Status));
        return Status;
    }

    SigAddr = (UINT8 *)Info->Images[0].ImageBuffer + ImgSize;
    SigSize = LE_BOOTIMG_SIG_SIZE;
    Status = LEVerifyHashWithSignature (QcomAsn1X509Protocal, ImgHash,
    HashAlgorithm, &OemCert, SigAddr, SigSize);

    if (Status != EFI_SUCCESS) {
        DEBUG ((EFI_D_ERROR, "VB: Error during "
                      "LEVBVerifyHashWithSignature: %r\n", Status));

        /* There are build variants where boot image is not signed.
         * Below check allows the device to bootup even if the
         * authentication fails on a Non-secure device.
         * Note: Root of Trust cannnot be set if image authentication fails
         * or boot image is not signed.
         */
         if (!SecureDevice) {
            if (!TargetBuildVariantUser () ) {
                DEBUG ((EFI_D_ERROR, "VB: Verification skipped for "
                                                    "debug builds\n"));
                goto skip_verification;
            }
        }
        return Status;
    }
    DEBUG ((EFI_D_INFO, "VB: LoadImageAndAuthForLE complete!\n"));

    Status = Info->VbIntf->VBIsKeymasterEnabled (Info->VbIntf,
                                                  &KeymasterEnabled);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR, "Checking Keymaster Enablement failed %r\n",
                                                                  Status));
      return Status;
    }

    if (KeymasterEnabled) {
      /* Set Rot & Boot State*/
      Data.IsUnlocked = IsUnlocked ();

      Status = LEGetRSAPublicKeyInfoFromCertificate (QcomAsn1X509Protocal,
                &OemCert, &Modulus, &PublicExp, &PaddingType);

      if (Modulus.data != NULL &&
            PublicExp.data != NULL) {
        Data.PublicKeyMod = Modulus.data;
        Data.PublicKeyModLength = Modulus.Len;
        Data.PublicKeyExp = PublicExp.data;
        Data.PublicKeyExpLength = PublicExp.Len;

        Status = KeyMasterSetRotForLE (&Data);
        if (Status != EFI_SUCCESS) {
          DEBUG ((EFI_D_ERROR, "KeyMasterSetRotForLE failed %r\n", Status));
          return Status;
        }
      }
    }

skip_verification:
    if (!IsRootCmdLineUpdated (Info)) {
        SystemPathLen = GetSystemPath (&SystemPath,
                                       Info->MultiSlotBoot,
                                       Info->BootIntoRecovery,
                                       (CHAR16 *)L"system",
                                       (CHAR8 *)"root",
                                       Info->FlashlessBoot);
        if (SystemPathLen == 0 ||
            SystemPath == NULL) {
            return EFI_LOAD_ERROR;
        }
        GUARD (AppendVBCmdLine (Info, SystemPath));
    }
    return Status;
}

EFI_STATUS
LoadImageAndAuth (BootInfo *Info, BOOLEAN HibernationResume,
                        BOOLEAN SetRotAndBootStateAndVBH
#ifndef USE_DUMMY_BCC
                        , BccParams_t *BccParamsRecvdFromAVB
#endif
                 )
{
  EFI_STATUS Status = EFI_SUCCESS;
  BOOLEAN MdtpActive = FALSE;
  QCOM_MDTP_PROTOCOL *MdtpProtocol;
  UINT32 AVBVersion = NO_AVB;
  VOID *RecoveryHdr = NULL;
  UINT32 RecoveryHdrSz = 0;
  VOID *InitBootHdr = NULL;
  UINT32 InitBootHdrSz = 0;
#ifdef PVMFW_BCC
  VOID *PvmFwHdr = NULL;
  UINT32 PvmFwHdrSz = 0;
#endif
  WaitForFlashFinished ();

  if (Info == NULL) {
    DEBUG ((EFI_D_ERROR, "Invalid parameter Info\n"));
    return EFI_INVALID_PARAMETER;
  }

  if (Info->FlashlessBoot) {
    goto get_ptn_name;
  }

  /* check early if recovery exists and has a kernel size */
  if (Info->BootIntoRecovery) {
    Status = LoadPartitionImageHeader (Info, (CHAR16 *)L"recovery", &RecoveryHdr,
                                       &RecoveryHdrSz);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_VERBOSE,
              "Recovery partition doesn't exist; continue normal boot\n"));
    } else if (((boot_img_hdr *)(RecoveryHdr))->header_version >=
               BOOT_HEADER_VERSION_THREE &&
                 !((boot_img_hdr *)(RecoveryHdr))->kernel_size) {
      DEBUG ((EFI_D_VERBOSE, "Recovery partition has no kernel\n"));
      SetRecoveryHasNoKernel ();
    }
  }

  /* HasBootInitRamdisk flag 0, if ini_boot partition is not present */
  Info->HasBootInitRamdisk = false;
  Info->InitBootImageSizeActual = 0U;

  Status = LoadPartitionImageHeader (Info, (CHAR16 *)L"init_boot",
                                     &InitBootHdr,
                                     &InitBootHdrSz);

  /* check early if init_boot exists */
  if (!Status &&
      InitBootHdrSz) {
    boot_img_hdr_v4 *IbHdr = (boot_img_hdr_v4 *)InitBootHdr;
    if (IbHdr->header_version >= BOOT_HEADER_VERSION_FOUR &&
        IbHdr->ramdisk_size) {
      UINT32 HdrAl = ROUND_TO_PAGE (IbHdr->header_size, BOOT_IMG_MAX_PAGE_SIZE - 1);
      UINT32 RdAl  = ROUND_TO_PAGE (IbHdr->ramdisk_size, BOOT_IMG_MAX_PAGE_SIZE - 1);
      Info->HasBootInitRamdisk = true;
      if (HdrAl && RdAl && (HdrAl <= MAX_UINT32 - RdAl)) {
        Info->InitBootImageSizeActual = HdrAl + RdAl;
      }
    }
  }

  if (InitBootHdr) {
    FreePages (InitBootHdr,
               ALIGN_PAGES (BOOT_IMG_MAX_PAGE_SIZE, ALIGNMENT_MASK_4KB));
  }

  if (RecoveryHdr) {
    FreePages (RecoveryHdr,
               ALIGN_PAGES (BOOT_IMG_MAX_PAGE_SIZE, ALIGNMENT_MASK_4KB));
  }

  Info->HasPvmFw = false;
  Info->PvmFwSizeActual = 0;

#ifdef PVMFW_BCC
  if (GetAVBVersion () != AVB_2) {
    /* Check for pvmfw partition */
    Status = LoadPartitionImageHeader (Info, (CHAR16 *)L"pvmfw",
             &PvmFwHdr, &PvmFwHdrSz);
    if (Status == EFI_SUCCESS) {
      DEBUG ((EFI_D_VERBOSE, "Found pvmfw partition\n"));
      if (PvmFwHdrSz &&
          ((boot_img_hdr *)(PvmFwHdr))->kernel_size != 0) {
        Info->HasPvmFw = true;
        Info->PvmFwSizeActual = ((boot_img_hdr *)(PvmFwHdr))->kernel_size;
        DEBUG ((EFI_D_VERBOSE, "Valid pvmfw found\n"));
      } else {
        DEBUG ((EFI_D_ERROR,
               "ERROR: pvmfw partition does not contain a valid image!\n"));
      }
    } else {
      DEBUG ((EFI_D_VERBOSE, "No pvmfw partition found.\n"));
    }
  }
#endif

get_ptn_name:
  /* Get Partition Name*/
  if (!Info->MultiSlotBoot) {
    if (Info->BootIntoRecovery &&
        !IsRecoveryHasNoKernel ()) {
      DEBUG ((EFI_D_INFO, "Booting Into Recovery Mode\n"));
      GUARD (StrnCpyS (Info->Pname, ARRAY_SIZE (Info->Pname), L"recovery",
                StrLen (L"recovery")));
    } else {
      if (Info->BootIntoRecovery &&
          IsRecoveryHasNoKernel ()) {
        DEBUG ((EFI_D_INFO, "Booting into Recovery Mode via Boot\n"));
      } else {
        DEBUG ((EFI_D_INFO, "Booting Into Mission Mode\n"));
      }
      GUARD (StrnCpyS (Info->Pname, ARRAY_SIZE (Info->Pname), L"boot",
                StrLen (L"boot")));
    }
  } else {
    Slot CurrentSlot = {{0}};

    GUARD (FindBootableSlot (&CurrentSlot));
    if (IsSuffixEmpty (&CurrentSlot)) {
      DEBUG ((EFI_D_ERROR, "No bootable slot\n"));
      return EFI_LOAD_ERROR;
    }

    if (IsDynamicPartitionSupport () &&
          Info->BootIntoRecovery &&
          !IsRecoveryHasNoKernel ()) {
      DEBUG ((EFI_D_INFO, "Booting Into Recovery Mode\n"));
      GUARD (StrnCpyS (Info->Pname, ARRAY_SIZE (Info->Pname), L"recovery",
                     StrLen (L"recovery")));
    } else {
      if (Info->BootIntoRecovery &&
          IsRecoveryHasNoKernel ()) {
        DEBUG ((EFI_D_INFO, "Booting into Recovery Mode via Boot\n"));
      } else {
        DEBUG ((EFI_D_INFO, "Booting Into Mission Mode\n"));
      }
      GUARD (StrnCpyS (Info->Pname, ARRAY_SIZE (Info->Pname), L"boot",
                     StrLen (L"boot")));
    }

    GUARD (StrnCatS (Info->Pname, ARRAY_SIZE (Info->Pname), CurrentSlot.Suffix,
                     StrLen (CurrentSlot.Suffix)));
  }

  DEBUG ((EFI_D_VERBOSE, "MultiSlot %a, partition name %s\n",
          BooleanString[Info->MultiSlotBoot].name, Info->Pname));
  if (!HibernationResume) {
    if (FixedPcdGetBool (EnableMdtpSupport)) {
      Status = IsMdtpActive (&MdtpActive);
      if (EFI_ERROR (Status)) {
        DEBUG ((EFI_D_ERROR, "Failed to get activation state for MDTP, "
                             "Status=%r."
                             " Considering MDTP as active and continuing \n",
                Status));
        if (Status != EFI_NOT_FOUND) {
          MdtpActive = TRUE;
        }
      }
    }
  }

  AVBVersion = GetAVBVersion ();
  DEBUG ((EFI_D_VERBOSE, "AVB version %d\n", AVBVersion));

  /* Load and Authenticate */
  switch (AVBVersion) {
  case NO_AVB:
    if (!FixedPcdGetBool (PcdPablNoAvbSupported)) {
      DEBUG ((EFI_D_ERROR,
              "NO_AVB boot blocked: device requires AVB2 Passthrough (vbmeta missing).\n"));
      Print (L"NO_AVB boot blocked: device requires AVB2 Passthrough\r\n");
      return EFI_SECURITY_VIOLATION;
    }
    return LoadImageNoAuthWrapper (Info);
    break;
  case AVB_1:
    Status = LoadImageAndAuthVB1 (Info);
    break;
  case AVB_2:
    if (!IsAvb2PassthroughEnabled ()) {
      DEBUG ((EFI_D_ERROR,
              "AVB2 boot blocked: AVB2 Passthrough is OFF (vbmeta present). "
              "Enable AVB2 Passthrough to preserve ORANGE data, or remove vbmeta_a for GREEN/NO_AVB.\n"));
      Print (L"AVB2 boot blocked: AVB2 Passthrough is OFF\r\n");
      return EFI_SECURITY_VIOLATION;
    }
    return LoadImageAvb2Passthrough (Info);
    break;
  case AVB_LE:
    Status = LoadImageAndAuthForLE (Info);
    break;
  default:
    DEBUG ((EFI_D_ERROR, "Unsupported AVB version %d\n", AVBVersion));
    Status = EFI_UNSUPPORTED;
  }

  if (HibernationResume) {
    return Status;
  }

  // if MDTP is active Display Recovery UI
  if (Status != EFI_SUCCESS && MdtpActive) {
    Status = gBS->LocateProtocol (&gQcomMdtpProtocolGuid, NULL,
                                  (VOID **)&MdtpProtocol);
    if (EFI_ERROR (Status)) {
      DEBUG (
          (EFI_D_ERROR, "Failed to locate MDTP protocol, Status=%r\n", Status));
      return Status;
    }
    /* Perform Local Deactivation of MDTP */
    Status = MdtpProtocol->MdtpDeactivate (MdtpProtocol, FALSE);
  }

  if (IsUnlocked () && Status != EFI_SUCCESS) {
    DEBUG ((EFI_D_ERROR, "LoadImageAndAuth failed %r\n", Status));
    return Status;
  }

  if (AVBVersion != AVB_LE) {
    DisplayVerifiedBootScreen (Info);
    DEBUG ((EFI_D_VERBOSE, "Sending Milestone Call\n"));
    Status = Info->VbIntf->VBSendMilestone (Info->VbIntf);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR, "Error sending milestone call to TZ\n"));
      return Status;
    }
  }
  return Status;
}

VOID
FreeVerifiedBootResource (BootInfo *Info)
{
  DEBUG ((EFI_D_VERBOSE, "FreeVerifiedBootResource\n"));

  if (Info == NULL) {
    return;
  }

  VB2Data *VBData = Info->VBData;
  if (VBData != NULL) {
    AvbOps *Ops = VBData->Ops;
    if (Ops != NULL) {
      if (Ops->user_data != NULL) {
        avb_free (Ops->user_data);
      }
      AvbOpsFree (Ops);
    }

    AvbSlotVerifyData *SlotData = VBData->SlotData;
    if (SlotData != NULL) {
      avb_slot_verify_data_free (SlotData);
    }
    avb_free (VBData);
  }

  if (Info->VBCmdLine != NULL) {
    FreePool (Info->VBCmdLine);
  }
  return;
}

EFI_STATUS
GetCertFingerPrint (UINT8 *FingerPrint,
                    UINTN FingerPrintLen,
                    UINTN *FingerPrintLenOut)
{
  EFI_STATUS Status = EFI_SUCCESS;

  if (FingerPrint == NULL || FingerPrintLenOut == NULL ||
      FingerPrintLen < AVB_SHA256_DIGEST_SIZE) {
    DEBUG ((EFI_D_ERROR, "GetCertFingerPrint: Invalid parameters\n"));
    return EFI_INVALID_PARAMETER;
  }

  if (GetAVBVersion () == AVB_1) {
    QCOM_VERIFIEDBOOT_PROTOCOL *VbIntf = NULL;

    Status = gBS->LocateProtocol (&gEfiQcomVerifiedBootProtocolGuid, NULL,
                                  (VOID **)&VbIntf);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR, "Unable to locate VerifiedBoot Protocol\n"));
      return Status;
    }

    if (VbIntf->Revision < QCOM_VERIFIEDBOOT_PROTOCOL_REVISION) {
      DEBUG ((EFI_D_ERROR, "GetCertFingerPrint: VB1: not "
                           "supported for this revision\n"));
      return EFI_UNSUPPORTED;
    }

    Status = VbIntf->VBGetCertFingerPrint (VbIntf, FingerPrint, FingerPrintLen,
                                           FingerPrintLenOut);
    if (Status != EFI_SUCCESS) {
      DEBUG ((EFI_D_ERROR, "Failed Reading CERT FingerPrint\n"));
      return Status;
    }
  } else if (GetAVBVersion () == AVB_2) {
    CHAR8 *UserKeyBuffer = NULL;
    UINT32 UserKeyLength = 0;
    AvbSHA256Ctx UserKeyCtx = {{0}};
    CHAR8 *UserKeyDigest = NULL;

    GUARD (GetUserKey (&UserKeyBuffer, &UserKeyLength));

    avb_sha256_init (&UserKeyCtx);
    avb_sha256_update (&UserKeyCtx, (UINT8 *)UserKeyBuffer, UserKeyLength);
    UserKeyDigest = (CHAR8 *)avb_sha256_final (&UserKeyCtx);

    CopyMem (FingerPrint, UserKeyDigest, AVB_SHA256_DIGEST_SIZE);
    *FingerPrintLenOut = AVB_SHA256_DIGEST_SIZE;
  } else {
    DEBUG ((EFI_D_ERROR, "GetCertFingerPrint: not supported\n"));
    return EFI_UNSUPPORTED;
  }

  return Status;
}
