#ifndef __OEM_PLATFORM_LIB_H__
#define __OEM_PLATFORM_LIB_H__

#include <Uefi.h>

typedef enum {
  OEM_UI_COLOR_WHITE = 0,
  OEM_UI_COLOR_YELLOW,
  OEM_UI_COLOR_RED,
  OEM_UI_COLOR_GREEN,
  OEM_UI_COLOR_CYAN,
} OEM_UI_COLOR;

typedef EFI_STATUS (*OEM_READ_PARTITION_RAW_FN) (
  IN  CONST CHAR16 *PartitionLabel,
  IN  UINT32        Offset,
  IN  UINT32        FieldLen,
  OUT VOID         *OutBuf
  );

typedef EFI_STATUS (*OEM_READ_DEVINFO_OEM_PAYLOAD_FN) (
  OUT VOID   *OutBuf,
  IN  UINT32  BufLen
  );

typedef EFI_STATUS (*OEM_WRITE_DEVINFO_OEM_PAYLOAD_FN) (
  IN CONST VOID *InBuf,
  IN UINT32      BufLen
  );

typedef EFI_STATUS (*OEM_GET_ROOT_CARD_SERIAL_FN) (
  OUT UINT8  *OutSerial,
  IN  UINT32  MaxLen,
  OUT UINT32 *OutLen
  );

typedef struct {
  OEM_READ_PARTITION_RAW_FN        ReadPartitionRaw;
  OEM_READ_DEVINFO_OEM_PAYLOAD_FN  ReadDevInfoOemPayload;
  OEM_GET_ROOT_CARD_SERIAL_FN      GetRootCardSerial;
} OEM_BOOT_OPS;

typedef VOID (*OEM_FB_CMD_CALLBACK) (
  CONST CHAR8 *Arg,
  VOID        *Data,
  UINT32       Size
  );

typedef struct {
  OEM_BOOT_OPS                     BootOps;
  OEM_WRITE_DEVINFO_OEM_PAYLOAD_FN WriteDevInfoOemPayload;
  VOID (*PublishVar) (IN CONST CHAR8 *Name, IN CONST CHAR8 *Value);
  VOID (*RegisterCmd) (IN CONST CHAR8 *Name, IN OEM_FB_CMD_CALLBACK Callback);
  VOID (*SendInfoLine) (IN CONST CHAR8 *Line);
  VOID (*Okay) (IN CONST CHAR8 *Result);
  VOID (*Fail) (IN CONST CHAR8 *Reason);
  BOOLEAN (*IsRpmbOperationAllowed) (VOID);
  VOID (*RefreshRpmbUi) (VOID);
} OEM_FASTBOOT_OPS;

typedef VOID (*OEM_BOOT_PARAM_EMITTER) (
  IN CONST CHAR8 *Key,
  IN CONST CHAR8 *Value,
  IN VOID        *Ctx
  );

EFI_STATUS
OemPlatformGetSerialNum (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *SerialBuf,
  IN  UINT32              BufLen
  );

BOOLEAN
OemPlatformIsProtectedPartition (
  IN CONST CHAR16 *PartitionName
  );

VOID
OemPlatformPublishFastbootVars (
  IN CONST OEM_FASTBOOT_OPS *Ops
  );

VOID
OemPlatformRegisterFastbootCmds (
  IN CONST OEM_FASTBOOT_OPS *Ops
  );

VOID
OemPlatformRefreshRpmbVars (
  IN CONST OEM_FASTBOOT_OPS *Ops
  );

VOID
OemPlatformAppendRpmbInfo (
  IN CONST OEM_FASTBOOT_OPS *Ops
  );

BOOLEAN
OemPlatformFormatBuildDisplayIdLine (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *Msg,
  IN  UINTN               MsgSize
  );

VOID
OemPlatformFormatSerialLine (
  IN  CONST CHAR8 *SerialStr,
  OUT CHAR8       *Msg,
  IN  UINTN        MsgSize
  );

BOOLEAN
OemPlatformFormatSecondarySerialLine (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *Msg,
  IN  UINTN               MsgSize
  );

BOOLEAN
OemPlatformFormatRegionLine (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *Msg,
  IN  UINTN               MsgSize,
  OUT OEM_UI_COLOR       *OutColor
  );

BOOLEAN
OemPlatformSupportsRpmbRegionToggle (
  VOID
  );

EFI_STATUS
OemPlatformGetRpmbRegionTogglePlan (
  IN  CONST OEM_BOOT_OPS *Ops,
  OUT CHAR8              *CurrentRegion,
  IN  UINT32              CurrentRegionLen,
  OUT CHAR8              *TargetRegion,
  IN  UINT32              TargetRegionLen
  );

EFI_STATUS
OemPlatformToggleRpmbRegion (
  IN  CONST OEM_BOOT_OPS              *Ops,
  IN  OEM_WRITE_DEVINFO_OEM_PAYLOAD_FN WriteDevInfoOemPayload,
  OUT CHAR8                           *NewRegion OPTIONAL,
  IN  UINT32                           NewRegionLen
  );

VOID
OemPlatformAppendBootParams (
  IN CONST OEM_BOOT_OPS     *Ops,
  IN OEM_BOOT_PARAM_EMITTER  Emit,
  IN VOID                   *Ctx
  );

UINT32
OemPlatformPatchFirstStageInit (
  IN OUT UINT8  *InitBuf,
  IN     UINTN   InitSize
  );

UINT32
OemPlatformGetFastbootHotkey (
  VOID
  );

BOOLEAN
OemPlatformShouldSkipSpssKeyMintShare (
  VOID
  );

#endif /* __OEM_PLATFORM_LIB_H__ */
