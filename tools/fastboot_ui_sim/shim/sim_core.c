#include <ctype.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Uefi.h>
#include <AutoGen.h>
#include <Library/ArmLib.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/Board.h>
#include <Library/BootLinux.h>
#include <Library/CacheMaintenanceLib.h>
#include <Library/DebugLib.h>
#include <Library/DeviceInfo.h>
#include <Library/DrawUI.h>
#include <Library/FastbootMenu.h>
#include <Library/FrameBufferSerialPortLib.h>
#include <Library/KeyPad.h>
#include <Library/LinuxLoaderLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/MemoryMapHelperLib.h>
#include <Library/MenuKeysDetection.h>
#include <Library/OemPlatformLib.h>
#include <Library/PablI18n.h>
#include <Library/PartitionTableUpdate.h>
#include <Library/PcdLib.h>
#include <Library/PrintLib.h>
#include <Library/Recovery.h>
#include <Library/SerialPortLib.h>
#include <Library/ShutdownServices.h>
#include <Library/SuperPartition.h>
#include <Library/TimerLib.h>
#include <Library/TrailingBoot.h>
#include <Library/UnlockMenu.h>
#include <Library/VerifiedBootMenu.h>
#include <Protocol/BlockIo.h>
#include <Protocol/EFIChargerEx.h>
#include <Protocol/EFIChipInfo.h>
#include <Protocol/EFIPmicRtc.h>
#include <Protocol/EFIVerifiedBoot.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/HiiFont.h>
#include <Protocol/SimpleTextIn.h>

#include <edk2_ascii_8x19.h>
#include <FastbootVersionInfo.h>
#include <sim_host.h>

/* FrameBufferSerialPortLib.c externals */
extern UINTN gWidth;
extern UINTN gHeight;
extern UINTN gBpp;

#define SIM_MAX_RES_DIM     4096U
#define SIM_FB_ARENA_BYTES  ((4096ULL * 4096ULL * 4ULL) + 4096ULL)
#define SIM_DEBUG_MASK      0x8007EE0FU
#define SIM_MISC_BYTES      16384U
#define SIM_MISC_BLK_SIZE   4096U
#define SIM_LOG_RING_LINES  24U

/* GUID instances */
EFI_GUID gEfiGraphicsOutputProtocolGuid  = {0x9042a9de, 0x23dc, 0x4a38, {0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a}};
EFI_GUID gEfiHiiFontProtocolGuid         = {0xe9ca4775, 0x8657, 0x47fc, {0x97, 0xe7, 0x7e, 0xd6, 0x5a, 0x08, 0x43, 0x24}};
EFI_GUID gChargerExProtocolGuid          = {0x6edc8a6d, 0x2663, 0x43cd, {0x90, 0xff, 0x46, 0x21, 0xff, 0xd1, 0x0d, 0xf5}};
EFI_GUID gQcomPmicRtcProtocolGuid        = {0x1b596d0d, 0x481f, 0xcb9b, {0xa3, 0x05, 0x34, 0x82, 0x6d, 0x76, 0xc1, 0x53}};
EFI_GUID gEfiChipInfoProtocolGuid        = {0x61224f9e, 0x7410, 0x4560, {0x94, 0xc0, 0x22, 0x2e, 0x56, 0x10, 0x30, 0x58}};
EFI_GUID gEfiMiscPartitionGuid           = {0x82acc91f, 0x357c, 0x4a68, {0x9c, 0x8f, 0x68, 0x9e, 0x1b, 0x1a, 0x23, 0xa1}};
EFI_GUID gEfiQcomVerifiedBootProtocolGuid= {0x8e5eff91, 0x21b6, 0x47d3, {0xaf, 0x2b, 0xc1, 0x5a, 0x01, 0xe0, 0x20, 0xec}};

static BOOLEAN GuidEquals (const EFI_GUID *A, const EFI_GUID *B) {
  return (A != NULL) && (B != NULL) && (memcmp (A, B, sizeof (EFI_GUID)) == 0);
}

/* =========================================================================
 * Simulator Configuration & Runtime State
 * ========================================================================= */
typedef struct {
  UINT32           Width;
  UINT32           Height;
  CHAR8            FbPath[1024];

  SIM_OEM_LIBRARY  OemLibrary;
  BOOLEAN          HasOemOwnInfo;
  BOOLEAN          HasRpmbRegion;
  BOOLEAN          HasBoardIdDxe;
  BOOLEAN          HasBlUnlockSn;
  BOOLEAN          WifiOnlyNoImei;
  BOOLEAN          BootHwWdogGuard;
  BOOLEAN          SupportsNoAvb;

  CHAR8            BannerModel[64];
  CHAR8            AblProduct[64];
  CHAR8            HwPlatform[64];
  CHAR8            RootDeviceType[32];
  CHAR8            SerialNo[64];
  CHAR8            Psn[64];
  CHAR8            BuildDisplayId[128];
  BOOLEAN          OemOwnInfoPresent;

  BOOLEAN          SecureBoot;
  BOOLEAN          IsUnlocked;
  BOOLEAN          IsUnlockCritical;
  BOOLEAN          AllowUnlock;
  BOOLEAN          Avb2Mode;
  UINT32           DeviceInfoSource; /* DEVICE_INFO_SOURCE */
  CHAR8            CurrentSlot[8];   /* "_a", "_b", "" */
  UINT8            PrimaryBootTarget;
  UINT8            UiLanguage;
  BOOLEAN          ScreenLogEnabled;

  BOOLEAN          UpdateAvailable;
  CHAR8            UpdateVerName[32];
  UINT32           UpdateVerCode;

  CHAR8            RpmbRegionMode[24];      /* PRC, ROW, unset, corrupt, unavailable, invalid */
  CHAR8            OemOwnInfoCountry[24];   /* CNXX, ROW, USXX, unset, corrupt, unavailable */

  CHAR8            TrailingBootState[24];   /* present, absent, corrupt, unavailable */
  UINT64           TrailingBootKb;
  UINT32           TrailingBootHdrVer;
  CHAR8            TrailingBootOemKey[24];  /* match, mismatch, noavb, fallback, error, ready */
  CHAR8            TrailingBootOemSrc[32];

  CHAR8            SuperState[24];          /* healthy, vab_unmerged, unhealthy, unavailable */
  UINT32           SuperParts;
  CHAR8            SuperVabStatus[24];      /* snapshotted, merging, cancelled */
  CHAR8            SuperReason[64];

  CHAR8            BatteryMode[24];         /* flash_ok, flash_low, mv_only, unavailable */
  UINT32           BatteryMv;
  UINT32           BatteryReqMv;

  BOOLEAN          LateNightEnabled;
  UINT32           LateNightHour;
  UINT32           LateNightMin;

  CHAR8            SceneMode[32];           /* fastboot, license_terms, fastboot_declined, boot_clean, boot_executing, boot_update */
  UINT32           TermsElapsedSec;
} SIM_CONFIG;

static SIM_CONFIG gCfg;
static UINT8     *gDisplayMem = NULL;
static UINT8     *gBootLogoMem = NULL;
static BOOLEAN    gBootLogoLoaded = FALSE;
static BOOLEAN    gSuppressFbSerial = FALSE;
static UINT8      gMiscMem[SIM_MISC_BYTES];
static UINT8      gDevInfoOemPayload[DEVINFO_OEM_PAYLOAD_SIZE];
static BOOLEAN    gDevInfoOemPayloadReadable = TRUE;
static UINT64     gSimTimerMs = 1000ULL;
static UINT32     gSimKeyPressed = SCAN_NULL;

static EFI_EVENT_NOTIFY gActiveKeyCallback = NULL;
static VOID            *gActiveKeyContext = NULL;
static EFI_EVENT        gActiveKeyEvent = NULL;
static BOOLEAN          gNeedResumeMenu = FALSE;

static CHAR8            gLastEvent[256] = "Ready";
static CHAR8            gRecentLogs[SIM_LOG_RING_LINES][256];
static UINT32           gRecentLogHead = 0U;
static UINT32           gRecentLogCount = 0U;
static BOOLEAN          gSerialReady = FALSE;

static void RecordEvent (const char *Msg) {
  if (Msg != NULL) {
    snprintf (gLastEvent, sizeof (gLastEvent), "%s", Msg);
  }
}

static void PushRecentLog (const char *Text) {
  const char *p = Text;
  char line[256];
  size_t len = 0;

  if (Text == NULL) {
    return;
  }

  while (*p != '\0') {
    char ch = *p++;
    if (ch == '\v' || ch == '\f' || ch == '\r') {
      continue;
    }
    if (ch == '\n') {
      if (len > 0) {
        line[len] = '\0';
        snprintf (gRecentLogs[gRecentLogHead], sizeof (gRecentLogs[0]), "%s", line);
        gRecentLogHead = (gRecentLogHead + 1U) % SIM_LOG_RING_LINES;
        if (gRecentLogCount < SIM_LOG_RING_LINES) {
          gRecentLogCount++;
        }
        len = 0;
      }
      continue;
    }
    if (len + 1 < sizeof (line)) {
      line[len++] = ch;
    }
  }
  if (len > 0) {
    line[len] = '\0';
    snprintf (gRecentLogs[gRecentLogHead], sizeof (gRecentLogs[0]), "%s", line);
    gRecentLogHead = (gRecentLogHead + 1U) % SIM_LOG_RING_LINES;
    if (gRecentLogCount < SIM_LOG_RING_LINES) {
      gRecentLogCount++;
    }
  }
}

/* =========================================================================
 * IEEE 802.3 CRC32
 * ========================================================================= */
static UINT32 CalcCrc32Bytes (const void *Data, size_t Len) {
  const uint8_t *p = (const uint8_t *)Data;
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < Len; i++) {
    crc ^= p[i];
    for (int b = 0; b < 8; b++) {
      uint32_t mask = (uint32_t)(-(int32_t)(crc & 1U));
      crc = (crc >> 1) ^ (0xEDB88320U & mask);
    }
  }
  return ~crc;
}

/* =========================================================================
 * EDK2 BaseLib / BaseMemoryLib / MemoryAllocationLib / PrintLib
 * ========================================================================= */
UINTN StrSize (IN CONST CHAR16 *String) {
  return (StrLen (String) + 1U) * sizeof (CHAR16);
}

UINTN StrLen (IN CONST CHAR16 *String) {
  UINTN n = 0U;
  if (String == NULL) return 0U;
  while (String[n] != 0) n++;
  return n;
}

INTN StrCmp (IN CONST CHAR16 *A, IN CONST CHAR16 *B) {
  if (A == B) return 0;
  if (!A) return -1;
  if (!B) return 1;
  while (*A != 0 && *A == *B) { A++; B++; }
  return (INTN)(UINT16)*A - (INTN)(UINT16)*B;
}

INTN StrnCmp (IN CONST CHAR16 *A, IN CONST CHAR16 *B, IN UINTN Length) {
  if (Length == 0U) return 0;
  if (!A) return -1;
  if (!B) return 1;
  while (Length > 0U && *A != 0 && *A == *B) {
    A++; B++; Length--;
  }
  if (Length == 0U) return 0;
  return (INTN)(UINT16)*A - (INTN)(UINT16)*B;
}

RETURN_STATUS StrnCpyS (OUT CHAR16 *Dst, IN UINTN DestMax, IN CONST CHAR16 *Src, IN UINTN Length) {
  UINTN i = 0U;
  if (!Dst || !Src || DestMax == 0U) return RETURN_INVALID_PARAMETER;
  while (i < Length && i + 1U < DestMax && Src[i] != 0) {
    Dst[i] = Src[i];
    i++;
  }
  Dst[i] = 0;
  return RETURN_SUCCESS;
}

UINTN AsciiStrLen (IN CONST CHAR8 *S) {
  return S ? (UINTN)strlen (S) : 0U;
}

UINTN AsciiStrnLenS (IN CONST CHAR8 *S, IN UINTN MaxSize) {
  UINTN n = 0U;
  if (!S) return 0U;
  while (n < MaxSize && S[n] != '\0') n++;
  return n;
}

INTN AsciiStrCmp (IN CONST CHAR8 *A, IN CONST CHAR8 *B) {
  if (A == B) return 0;
  if (!A) return -1;
  if (!B) return 1;
  return (INTN)strcmp (A, B);
}

INTN AsciiStriCmp (IN CONST CHAR8 *A, IN CONST CHAR8 *B) {
  if (A == B) return 0;
  if (!A) return -1;
  if (!B) return 1;
  while (*A && *B) {
    int ca = tolower ((unsigned char)*A);
    int cb = tolower ((unsigned char)*B);
    if (ca != cb) return (INTN)(ca - cb);
    A++; B++;
  }
  return (INTN)(tolower ((unsigned char)*A) - tolower ((unsigned char)*B));
}

RETURN_STATUS AsciiStrCpyS (OUT CHAR8 *Dst, IN UINTN DestMax, IN CONST CHAR8 *Src) {
  size_t slen;
  if (!Dst || !Src || DestMax == 0U) return RETURN_INVALID_PARAMETER;
  slen = strlen (Src);
  if (slen >= DestMax) {
    memcpy (Dst, Src, DestMax - 1U);
    Dst[DestMax - 1U] = '\0';
    return RETURN_BUFFER_TOO_SMALL;
  }
  memcpy (Dst, Src, slen + 1U);
  return RETURN_SUCCESS;
}

RETURN_STATUS AsciiStrnCpyS (OUT CHAR8 *Dst, IN UINTN DestMax, IN CONST CHAR8 *Src, IN UINTN Length) {
  UINTN i = 0U;
  if (!Dst || !Src || DestMax == 0U) return RETURN_INVALID_PARAMETER;
  while (i < Length && i + 1U < DestMax && Src[i] != '\0') {
    Dst[i] = Src[i];
    i++;
  }
  Dst[i] = '\0';
  return RETURN_SUCCESS;
}

RETURN_STATUS AsciiStrCatS (IN OUT CHAR8 *Dst, IN UINTN DestMax, IN CONST CHAR8 *Src) {
  size_t dlen, slen;
  if (!Dst || !Src || DestMax == 0U) return RETURN_INVALID_PARAMETER;
  dlen = strnlen (Dst, DestMax);
  if (dlen >= DestMax) return RETURN_INVALID_PARAMETER;
  slen = strlen (Src);
  if (dlen + slen >= DestMax) {
    size_t copy = DestMax - dlen - 1U;
    memcpy (Dst + dlen, Src, copy);
    Dst[DestMax - 1U] = '\0';
    return RETURN_BUFFER_TOO_SMALL;
  }
  memcpy (Dst + dlen, Src, slen + 1U);
  return RETURN_SUCCESS;
}

CHAR8 *AsciiStrStr (IN CONST CHAR8 *String, IN CONST CHAR8 *SearchString) {
  if (!String || !SearchString) return NULL;
  return (CHAR8 *)strstr (String, SearchString);
}

RETURN_STATUS UnicodeStrToAsciiStrS (IN CONST CHAR16 *Src, OUT CHAR8 *Dst, IN UINTN DestMax) {
  UINTN i = 0U;
  if (!Src || !Dst || DestMax == 0U) return RETURN_INVALID_PARAMETER;
  while (Src[i] != 0 && i + 1U < DestMax) {
    Dst[i] = (CHAR8)(Src[i] & 0x7FU);
    i++;
  }
  Dst[i] = '\0';
  return RETURN_SUCCESS;
}

UINT64 DivU64x64Remainder (IN UINT64 Dividend, IN UINT64 Divisor, OUT UINT64 *Remainder OPTIONAL) {
  if (Divisor == 0ULL) {
    if (Remainder) *Remainder = 0ULL;
    return 0ULL;
  }
  if (Remainder) *Remainder = Dividend % Divisor;
  return Dividend / Divisor;
}

UINT64 DivU64x32 (IN UINT64 Dividend, IN UINT32 Divisor) {
  return (Divisor == 0U) ? 0ULL : (Dividend / Divisor);
}

UINT64 MultU64x64 (IN UINT64 A, IN UINT64 B) {
  return A * B;
}

VOID *ZeroMem (OUT VOID *Buffer, IN UINTN Length) {
  if (Buffer && Length) memset (Buffer, 0, Length);
  return Buffer;
}

VOID *CopyMem (OUT VOID *Dst, IN CONST VOID *Src, IN UINTN Length) {
  if (Dst && Src && Length) memmove (Dst, Src, Length);
  return Dst;
}

INTN CompareMem (IN CONST VOID *A, IN CONST VOID *B, IN UINTN Length) {
  if (Length == 0U) return 0;
  return (INTN)memcmp (A, B, Length);
}

VOID *SetMem (OUT VOID *Buffer, IN UINTN Length, IN UINT8 Value) {
  if (Buffer && Length) memset (Buffer, Value, Length);
  return Buffer;
}

VOID *AllocateZeroPool (IN UINTN AllocationSize) {
  return calloc (1U, AllocationSize ? AllocationSize : 1U);
}

VOID *AllocatePool (IN UINTN AllocationSize) {
  return malloc (AllocationSize ? AllocationSize : 1U);
}

VOID FreePool (IN VOID *Buffer) {
  free (Buffer);
}

static const char *StatusToStr (EFI_STATUS St) {
  switch (St) {
  case EFI_SUCCESS: return "Success";
  case EFI_INVALID_PARAMETER: return "Invalid Parameter";
  case EFI_UNSUPPORTED: return "Unsupported";
  case EFI_BAD_BUFFER_SIZE: return "Bad Buffer Size";
  case EFI_BUFFER_TOO_SMALL: return "Buffer Too Small";
  case EFI_NOT_READY: return "Not Ready";
  case EFI_DEVICE_ERROR: return "Device Error";
  case EFI_OUT_OF_RESOURCES: return "Out of Resources";
  case EFI_NOT_FOUND: return "Not Found";
  case EFI_ABORTED: return "Aborted";
  case EFI_CRC_ERROR: return "CRC Error";
  case EFI_COMPROMISED_DATA: return "Compromised Data";
  case EFI_NOT_STARTED: return "Not Started";
  default: return "Error";
  }
}

/* EDK2-compatible AsciiVSPrint: %a, %s, %d, %i, %u, %x, %X, %l..., %r, %c, %% */
UINTN SimAsciiVSPrint (
  OUT CHAR8       *Buf,
  IN  UINTN       BufSize,
  IN  CONST CHAR8 *Fmt,
  IN  va_list     Ap
  )
{
  size_t pos = 0;
  if (!Buf || BufSize == 0) return 0;
  if (!Fmt) {
    Buf[0] = '\0';
    return 0;
  }

  #define PUT_CH(c) do { if (pos + 1 < BufSize) Buf[pos] = (char)(c); pos++; } while (0)

  while (*Fmt != '\0') {
    if (*Fmt != '%') {
      PUT_CH (*Fmt);
      Fmt++;
      continue;
    }
    Fmt++;
    if (*Fmt == '%') {
      PUT_CH ('%');
      Fmt++;
      continue;
    }

    BOOLEAN zero_pad = FALSE;
    BOOLEAN left_align = FALSE;
    int width = 0;
    BOOLEAN is_long = FALSE;

    while (*Fmt == '0' || *Fmt == '-') {
      if (*Fmt == '0') zero_pad = TRUE;
      if (*Fmt == '-') left_align = TRUE;
      Fmt++;
    }
    while (*Fmt >= '0' && *Fmt <= '9') {
      width = width * 10 + (*Fmt - '0');
      Fmt++;
    }
    if (*Fmt == 'l') {
      is_long = TRUE;
      Fmt++;
      if (*Fmt == 'l') Fmt++;
    }

    char spec = *Fmt;
    if (spec == '\0') break;
    Fmt++;

    if (spec == 'a') {
      const char *s = va_arg (Ap, const char *);
      if (!s) s = "<null>";
      int slen = (int)strlen (s);
      int pad = (width > slen) ? (width - slen) : 0;
      if (!left_align) { while (pad-- > 0) PUT_CH (' '); }
      for (int i = 0; i < slen; i++) PUT_CH (s[i]);
      if (left_align) { while (pad-- > 0) PUT_CH (' '); }
    } else if (spec == 's') {
      const CHAR16 *ws = va_arg (Ap, const CHAR16 *);
      if (!ws) {
        const char *ns = "<null>";
        for (int i = 0; ns[i]; i++) PUT_CH (ns[i]);
      } else {
        while (*ws != 0) {
          PUT_CH ((char)(*ws & 0x7FU));
          ws++;
        }
      }
    } else if (spec == 'c') {
      int ch = va_arg (Ap, int);
      PUT_CH ((char)ch);
    } else if (spec == 'r') {
      EFI_STATUS st = va_arg (Ap, EFI_STATUS);
      const char *ss = StatusToStr (st);
      for (int i = 0; ss[i]; i++) PUT_CH (ss[i]);
    } else if (spec == 'd' || spec == 'i' || spec == 'u' || spec == 'x' || spec == 'X') {
      char tmp[64];
      uint64_t uval = 0;
      BOOLEAN neg = FALSE;
      if (spec == 'd' || spec == 'i') {
        int64_t sval = is_long ? va_arg (Ap, INT64) : (int64_t)va_arg (Ap, INT32);
        if (sval < 0) {
          neg = TRUE;
          uval = (uint64_t)(-(sval + 1)) + 1ULL;
        } else {
          uval = (uint64_t)sval;
        }
      } else {
        uval = is_long ? va_arg (Ap, UINT64) : (uint64_t)va_arg (Ap, UINT32);
      }
      int base = (spec == 'x' || spec == 'X') ? 16 : 10;
      const char *digits = (spec == 'X') ? "0123456789ABCDEF" : "0123456789abcdef";
      int tlen = 0;
      if (uval == 0) {
        tmp[tlen++] = '0';
      } else {
        while (uval > 0 && tlen < (int)sizeof (tmp)) {
          tmp[tlen++] = digits[uval % (uint64_t)base];
          uval /= (uint64_t)base;
        }
      }
      int total = tlen + (neg ? 1 : 0);
      int pad = (width > total) ? (width - total) : 0;
      if (!left_align && !zero_pad) { while (pad-- > 0) PUT_CH (' '); }
      if (neg) PUT_CH ('-');
      if (!left_align && zero_pad) { while (pad-- > 0) PUT_CH ('0'); }
      for (int i = tlen - 1; i >= 0; i--) PUT_CH (tmp[i]);
      if (left_align) { while (pad-- > 0) PUT_CH (' '); }
    } else if (spec == 'p') {
      uintptr_t pval = (uintptr_t)va_arg (Ap, void *);
      char tmp[32];
      snprintf (tmp, sizeof (tmp), "0x%llx", (unsigned long long)pval);
      for (int i = 0; tmp[i]; i++) PUT_CH (tmp[i]);
    } else {
      PUT_CH ('%');
      PUT_CH (spec);
    }
  }

  #undef PUT_CH
  size_t out_len = (pos < BufSize) ? pos : (BufSize - 1);
  Buf[out_len] = '\0';
  return (UINTN)out_len;
}

UINTN AsciiSPrint (
  OUT CHAR8       *StartOfBuffer,
  IN  UINTN       BufferSize,
  IN  CONST CHAR8 *FormatString,
  ...
  )
{
  va_list ap;
  UINTN ret;
  va_start (ap, FormatString);
  ret = SimAsciiVSPrint (StartOfBuffer, BufferSize, FormatString, ap);
  va_end (ap);
  return ret;
}

VOID SimDebugPrint (IN UINTN ErrorLevel, IN CONST CHAR8 *Format, ...) {
  CHAR8 buf[512];
  va_list ap;
  UINTN len;

  if ((ErrorLevel & SIM_DEBUG_MASK) == 0U) {
    return;
  }

  va_start (ap, Format);
  len = SimAsciiVSPrint (buf, sizeof (buf), Format, ap);
  va_end (ap);

  PushRecentLog (buf);
  if (gSerialReady && !gSuppressFbSerial && len > 0U) {
    SerialPortWrite ((UINT8 *)buf, len);
  }
}

/* =========================================================================
 * Arm / Cache / MemoryMap / Timer Shims
 * ========================================================================= */
BOOLEAN ArmGetInterruptState (VOID) { return FALSE; }
VOID ArmDisableInterrupts (VOID) {}
VOID ArmEnableInterrupts (VOID) {}
VOID *WriteBackDataCacheRange (IN VOID *Address, IN UINTN Length) { (void)Length; return Address; }
VOID *WriteBackInvalidateDataCacheRange (IN VOID *Address, IN UINTN Length) { (void)Length; return Address; }
UINTN MicroSecondDelay (IN UINTN MicroSeconds) { (void)MicroSeconds; return 0; }
UINT64 GetTimerCountms (VOID) { return gSimTimerMs; }

EFI_STATUS LocateMemoryMapAreaByName (
  IN  CONST CHAR8                     *MemoryMapAreaName,
  OUT ARM_MEMORY_REGION_DESCRIPTOR_EX *MemoryDescriptor
  )
{
  if (!MemoryMapAreaName || !MemoryDescriptor) {
    return EFI_INVALID_PARAMETER;
  }
  memset (MemoryDescriptor, 0, sizeof (*MemoryDescriptor));
  if (strcmp (MemoryMapAreaName, "Display Reserved") == 0) {
    snprintf (MemoryDescriptor->Name, sizeof (MemoryDescriptor->Name), "%s", MemoryMapAreaName);
    MemoryDescriptor->Address = (UINT64)(uintptr_t)gDisplayMem;
    MemoryDescriptor->Length = SIM_FB_ARENA_BYTES;
    return EFI_SUCCESS;
  }
  return EFI_NOT_FOUND;
}

/* =========================================================================
 * Dynamic PCD Getters & OEM Dispatch Selector
 * ========================================================================= */
SIM_OEM_LIBRARY SimGetOemLibrary (VOID) { return gCfg.OemLibrary; }
CONST VOID *SimGetPcdPtr_PcdSmbiosSystemModel (VOID) { return gCfg.BannerModel; }
CONST VOID *SimGetPcdPtr_PcdABLProduct (VOID) { return gCfg.AblProduct; }
CONST VOID *SimGetPcdPtr_PcdPablSuperRequiredPartitions (VOID) {
  return gCfg.SupportsNoAvb
             ? "odm,product,system,system_ext,system_dlkm,vendor,vendor_dlkm"
             : "odm,product,system,system_ext,vendor,vendor_dlkm";
}
CONST VOID *SimGetPcdPtr_PcdPablDeclinedRestoreTargets (VOID) {
  return "raw_boot,abl,xbl,partition:4";
}
BOOLEAN SimGetPcdBool_PcdOemLenovoHasOemOwnInfo (VOID) { return gCfg.HasOemOwnInfo; }
BOOLEAN SimGetPcdBool_PcdOemLenovoHasRpmbRegion (VOID) { return gCfg.HasRpmbRegion; }
BOOLEAN SimGetPcdBool_PcdOemLenovoHasBoardIdDxe (VOID) { return gCfg.HasBoardIdDxe; }
BOOLEAN SimGetPcdBool_PcdOemLenovoHasBlUnlockSn (VOID) { return gCfg.HasBlUnlockSn; }
BOOLEAN SimGetPcdBool_PcdOemReportWifiOnlyNoImei (VOID) { return gCfg.WifiOnlyNoImei; }
BOOLEAN SimGetPcdBool_PcdBootHwWdogGuard (VOID) { return gCfg.BootHwWdogGuard; }
BOOLEAN SimGetPcdBool_PcdPablNoAvbSupported (VOID) { return gCfg.SupportsNoAvb; }

/* =========================================================================
 * Graphics Output Protocol & HII Font Protocol (Exact EDK2 8x19 Glyphs)
 * ========================================================================= */
static EFI_GRAPHICS_OUTPUT_MODE_INFORMATION gGopInfo;
static EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE    gGopMode;

static EFI_STATUS EFIAPI SimGopBlt (
  IN EFI_GRAPHICS_OUTPUT_PROTOCOL      *This,
  IN OUT EFI_GRAPHICS_OUTPUT_BLT_PIXEL *BltBuffer OPTIONAL,
  IN EFI_GRAPHICS_OUTPUT_BLT_OPERATION BltOperation,
  IN UINTN                             SourceX,
  IN UINTN                             SourceY,
  IN UINTN                             DestinationX,
  IN UINTN                             DestinationY,
  IN UINTN                             Width,
  IN UINTN                             Height,
  IN UINTN                             Delta OPTIONAL
  )
{
  UINT32 W = gCfg.Width;
  UINT32 H = gCfg.Height;
  UINT32 *Fb = (UINT32 *)gDisplayMem;
  (void)This;

  if (!Fb || !BltBuffer || Width == 0U || Height == 0U) {
    return EFI_INVALID_PARAMETER;
  }

  if (BltOperation == EfiBltVideoFill) {
    EFI_GRAPHICS_OUTPUT_BLT_PIXEL px = BltBuffer[0];
    uint32_t raw = ((uint32_t)0xFFU << 24) |
                   ((uint32_t)px.Red << 16) |
                   ((uint32_t)px.Green << 8) |
                   (uint32_t)px.Blue;
    for (UINTN y = 0; y < Height; y++) {
      UINTN dy = DestinationY + y;
      if (dy >= H) break;
      for (UINTN x = 0; x < Width; x++) {
        UINTN dx = DestinationX + x;
        if (dx >= W) break;
        Fb[dy * W + dx] = raw;
      }
    }
    return EFI_SUCCESS;
  }

  UINTN stridePixels = (Delta == 0U) ? Width : (Delta / sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  if (BltOperation == EfiBltBufferToVideo) {
    for (UINTN y = 0; y < Height; y++) {
      UINTN dy = DestinationY + y;
      UINTN sy = SourceY + y;
      if (dy >= H) break;
      for (UINTN x = 0; x < Width; x++) {
        UINTN dx = DestinationX + x;
        UINTN sx = SourceX + x;
        if (dx >= W) break;
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL px = BltBuffer[sy * stridePixels + sx];
        Fb[dy * W + dx] = ((uint32_t)0xFFU << 24) |
                          ((uint32_t)px.Red << 16) |
                          ((uint32_t)px.Green << 8) |
                          (uint32_t)px.Blue;
      }
    }
    return EFI_SUCCESS;
  }

  if (BltOperation == EfiBltVideoToBltBuffer) {
    for (UINTN y = 0; y < Height; y++) {
      UINTN sy = SourceY + y;
      UINTN dy = DestinationY + y;
      if (sy >= H) break;
      for (UINTN x = 0; x < Width; x++) {
        UINTN sx = SourceX + x;
        UINTN dx = DestinationX + x;
        if (sx >= W) break;
        uint32_t raw = Fb[sy * W + sx];
        EFI_GRAPHICS_OUTPUT_BLT_PIXEL px;
        px.Blue = (UINT8)(raw & 0xFFU);
        px.Green = (UINT8)((raw >> 8) & 0xFFU);
        px.Red = (UINT8)((raw >> 16) & 0xFFU);
        px.Reserved = 0x00U;
        BltBuffer[dy * stridePixels + dx] = px;
      }
    }
    return EFI_SUCCESS;
  }

  return EFI_UNSUPPORTED;
}

static EFI_GRAPHICS_OUTPUT_PROTOCOL gGopProtocol = {
  NULL, NULL, SimGopBlt, &gGopMode
};

static UINT32 ParseSysFontScale (const CHAR16 *FontName) {
  if (!FontName || FontName[0] == 0) {
    return 1U;
  }
  char ascii[32];
  UnicodeStrToAsciiStrS (FontName, ascii, sizeof (ascii));
  if (strncmp (ascii, "sysfont", 7) == 0 && ascii[7] >= '2' && ascii[7] <= '8') {
    return (UINT32)(ascii[7] - '0');
  }
  return 1U;
}

static EFI_STATUS EFIAPI SimHiiGetGlyph (
  IN  CONST EFI_HII_FONT_PROTOCOL *This,
  IN  CHAR16                      Char,
  IN  CONST EFI_FONT_DISPLAY_INFO *StringInfo,
  OUT EFI_IMAGE_OUTPUT            **Blt,
  OUT UINTN                       *Baseline OPTIONAL
  )
{
  (void)This;
  (void)StringInfo;
  (void)Char;
  if (!Blt) return EFI_INVALID_PARAMETER;
  EFI_IMAGE_OUTPUT *out = (EFI_IMAGE_OUTPUT *)AllocateZeroPool (sizeof (EFI_IMAGE_OUTPUT));
  if (!out) return EFI_OUT_OF_RESOURCES;
  out->Width = EDK2_GLYPH_WIDTH;
  out->Height = EDK2_GLYPH_HEIGHT;
  out->Image.Bitmap = (EFI_GRAPHICS_OUTPUT_BLT_PIXEL *)AllocateZeroPool (
      EDK2_GLYPH_WIDTH * EDK2_GLYPH_HEIGHT * sizeof (EFI_GRAPHICS_OUTPUT_BLT_PIXEL));
  *Blt = out;
  if (Baseline) *Baseline = 15;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI SimHiiStringToImage (
  IN  CONST EFI_HII_FONT_PROTOCOL *This,
  IN  EFI_HII_OUT_FLAGS           Flags,
  IN  CONST CHAR16                *String,
  IN  CONST EFI_FONT_DISPLAY_INFO *StringInfo OPTIONAL,
  IN  OUT EFI_IMAGE_OUTPUT        **Blt,
  IN  UINTN                       BltX,
  IN  UINTN                       BltY,
  OUT VOID                        **RowInfoArray OPTIONAL,
  OUT UINTN                       *RowInfoArraySize OPTIONAL,
  OUT UINTN                       *ColumnInfoArray OPTIONAL
  )
{
  (void)This;
  (void)Flags;
  (void)Blt;
  (void)RowInfoArray;
  (void)RowInfoArraySize;
  (void)ColumnInfoArray;

  if (!String || !StringInfo || !gDisplayMem) {
    return EFI_INVALID_PARAMETER;
  }

  UINT32 scale = ParseSysFontScale (StringInfo->FontInfo.FontName);
  UINT32 cellW = EDK2_GLYPH_WIDTH * scale;
  UINT32 cellH = EDK2_GLYPH_HEIGHT * scale;
  UINT32 W = gCfg.Width;
  UINT32 H = gCfg.Height;
  UINT32 *Fb = (UINT32 *)gDisplayMem;

  uint32_t fgRaw = ((uint32_t)0xFFU << 24) |
                   ((uint32_t)StringInfo->ForegroundColor.Red << 16) |
                   ((uint32_t)StringInfo->ForegroundColor.Green << 8) |
                   (uint32_t)StringInfo->ForegroundColor.Blue;
  uint32_t bgRaw = ((uint32_t)0xFFU << 24) |
                   ((uint32_t)StringInfo->BackgroundColor.Red << 16) |
                   ((uint32_t)StringInfo->BackgroundColor.Green << 8) |
                   (uint32_t)StringInfo->BackgroundColor.Blue;

  UINTN curX = BltX;
  for (UINTN idx = 0; String[idx] != 0; idx++) {
    uint16_t ch = (uint16_t)String[idx];
    uint16_t glyphIdx = (ch >= 0x20U && ch <= 0x7EU) ? (ch - 0x20U) : 0U;
    const uint8_t *rows = mEdk2Ascii8x19[glyphIdx];

    for (UINT32 gy = 0; gy < EDK2_GLYPH_HEIGHT; gy++) {
      uint8_t bits = rows[gy];
      for (UINT32 sy = 0; sy < scale; sy++) {
        UINTN py = BltY + gy * scale + sy;
        if (py >= H) break;
        UINT32 *dstRow = Fb + py * W;
        for (UINT32 gx = 0; gx < EDK2_GLYPH_WIDTH; gx++) {
          uint32_t color = ((bits & (0x80U >> gx)) != 0U) ? fgRaw : bgRaw;
          for (UINT32 sx = 0; sx < scale; sx++) {
            UINTN px = curX + gx * scale + sx;
            if (px >= W) break;
            dstRow[px] = color;
          }
        }
      }
    }
    curX += cellW;
  }
  (void)cellH;
  return EFI_SUCCESS;
}

static EFI_HII_FONT_PROTOCOL gHiiFontProtocol = {
  SimHiiStringToImage, NULL, SimHiiGetGlyph, NULL
};

/* =========================================================================
 * ChargerEx / PMIC RTC / ChipInfo Protocols
 * ========================================================================= */
static EFI_STATUS EFIAPI SimChargerGetVoltage (OUT UINT32 *Mv) {
  if (!Mv) return EFI_INVALID_PARAMETER;
  if (strcmp (gCfg.BatteryMode, "unavailable") == 0) return EFI_DEVICE_ERROR;
  *Mv = gCfg.BatteryMv;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI SimChargerIsPowerOk (
  IN  EFI_CHARGER_EX_POWER_TYPE PowerType,
  OUT VOID                      *PowerTypeInfo
  )
{
  (void)PowerType;
  if (!PowerTypeInfo) return EFI_INVALID_PARAMETER;
  if (strcmp (gCfg.BatteryMode, "unavailable") == 0 ||
      strcmp (gCfg.BatteryMode, "mv_only") == 0) {
    return EFI_UNSUPPORTED;
  }
  EFI_CHARGER_EX_FLASH_INFO *info = (EFI_CHARGER_EX_FLASH_INFO *)PowerTypeInfo;
  info->BattCurrVoltage = gCfg.BatteryMv;
  info->BattRequiredVoltage = gCfg.BatteryReqMv;
  info->bCanFlash = (strcmp (gCfg.BatteryMode, "flash_ok") == 0 &&
                     gCfg.BatteryMv >= gCfg.BatteryReqMv) ? TRUE : FALSE;
  return EFI_SUCCESS;
}

static EFI_CHARGER_EX_PROTOCOL gChargerExProtocol = {
  CHARGER_EX_REVISION, NULL, NULL, SimChargerGetVoltage, NULL, SimChargerIsPowerOk
};

static EFI_STATUS EFIAPI SimRtcGetTimeValueRaw (IN UINT32 PmicIdx, OUT UINT32 *Raw) {
  (void)PmicIdx;
  if (!Raw) return EFI_INVALID_PARAMETER;
  /* AnchorRtcRaw = 1000; elapsed = Hour*3600 + Min*60 */
  *Raw = 1000U + (gCfg.LateNightHour * 3600U) + (gCfg.LateNightMin * 60U);
  return EFI_SUCCESS;
}

static EFI_QCOM_PMIC_RTC_PROTOCOL gPmicRtcProtocol = {
  PMIC_RTC_REVISION, NULL, NULL, NULL, SimRtcGetTimeValueRaw
};

static EFI_STATUS EFIAPI SimChipGetSerialNum (
  IN  EFI_CHIPINFO_PROTOCOL    *This,
  OUT EFIChipInfoSerialNumType *PnSerialNum
  )
{
  (void)This;
  if (!PnSerialNum) return EFI_INVALID_PARAMETER;
  *PnSerialNum = 0x1234ABCDU;
  return EFI_SUCCESS;
}

static EFI_CHIPINFO_PROTOCOL gChipInfoProtocol = {
  0x10000ULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, SimChipGetSerialNum
};

/* =========================================================================
 * Virtual misc BlockIo + BootServices + SystemTable
 * ========================================================================= */
static EFI_BLOCK_IO_MEDIA gMiscMedia = {
  1U, FALSE, TRUE, TRUE, FALSE, FALSE,
  SIM_MISC_BLK_SIZE, 1U, (SIM_MISC_BYTES / SIM_MISC_BLK_SIZE) - 1U
};

static EFI_STATUS EFIAPI SimMiscReadBlocks (
  IN  EFI_BLOCK_IO_PROTOCOL *This,
  IN  UINT32                MediaId,
  IN  EFI_LBA               Lba,
  IN  UINTN                 BufferSize,
  OUT VOID                  *Buffer
  )
{
  (void)This;
  (void)MediaId;
  UINT64 off = Lba * SIM_MISC_BLK_SIZE;
  if (!Buffer || off + BufferSize > SIM_MISC_BYTES) return EFI_BAD_BUFFER_SIZE;
  memcpy (Buffer, gMiscMem + off, BufferSize);
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI SimMiscWriteBlocks (
  IN EFI_BLOCK_IO_PROTOCOL *This,
  IN UINT32                MediaId,
  IN EFI_LBA               Lba,
  IN UINTN                 BufferSize,
  IN VOID                  *Buffer
  )
{
  (void)This;
  (void)MediaId;
  UINT64 off = Lba * SIM_MISC_BLK_SIZE;
  if (!Buffer || off + BufferSize > SIM_MISC_BYTES) return EFI_BAD_BUFFER_SIZE;
  memcpy (gMiscMem + off, Buffer, BufferSize);
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI SimMiscFlushBlocks (IN EFI_BLOCK_IO_PROTOCOL *This) {
  (void)This;
  return EFI_SUCCESS;
}

static EFI_BLOCK_IO_PROTOCOL gMiscBlkIo = {
  0x00010000ULL, &gMiscMedia, NULL, SimMiscReadBlocks, SimMiscWriteBlocks, SimMiscFlushBlocks
};

static EFI_STATUS EFIAPI SimClearScreen (EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL *This) {
  (void)This;
  if (gDisplayMem) {
    UINT32 total = gCfg.Width * gCfg.Height;
    UINT32 *Fb = (UINT32 *)gDisplayMem;
    for (UINT32 i = 0; i < total; i++) {
      Fb[i] = 0xFF000000U;
    }
  }
  return EFI_SUCCESS;
}

static EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL gConOut = {
  NULL, NULL, NULL, NULL, NULL, NULL, SimClearScreen
};

static EFI_STATUS EFIAPI SimLocateProtocol (
  IN  EFI_GUID *Protocol,
  IN  VOID     *Registration OPTIONAL,
  OUT VOID     **Interface
  )
{
  (void)Registration;
  if (!Protocol || !Interface) return EFI_INVALID_PARAMETER;
  *Interface = NULL;

  if (GuidEquals (Protocol, &gEfiGraphicsOutputProtocolGuid)) {
    *Interface = &gGopProtocol;
    return EFI_SUCCESS;
  }
  if (GuidEquals (Protocol, &gEfiHiiFontProtocolGuid)) {
    *Interface = &gHiiFontProtocol;
    return EFI_SUCCESS;
  }
  if (GuidEquals (Protocol, &gChargerExProtocolGuid)) {
    *Interface = &gChargerExProtocol;
    return EFI_SUCCESS;
  }
  if (GuidEquals (Protocol, &gQcomPmicRtcProtocolGuid)) {
    *Interface = &gPmicRtcProtocol;
    return EFI_SUCCESS;
  }
  if (GuidEquals (Protocol, &gEfiChipInfoProtocolGuid)) {
    *Interface = &gChipInfoProtocol;
    return EFI_SUCCESS;
  }
  return EFI_NOT_FOUND;
}

static EFI_STATUS EFIAPI SimHandleProtocol (
  IN  EFI_HANDLE Handle,
  IN  EFI_GUID   *Protocol,
  OUT VOID       **Interface
  )
{
  (void)Handle;
  return SimLocateProtocol (Protocol, NULL, Interface);
}

static EFI_STATUS EFIAPI SimCreateEvent (
  IN  UINT32           Type,
  IN  EFI_TPL          NotifyTpl,
  IN  EFI_EVENT_NOTIFY NotifyFunction,
  IN  VOID             *NotifyContext,
  OUT EFI_EVENT        *Event
  )
{
  (void)Type;
  (void)NotifyTpl;
  if (!Event) return EFI_INVALID_PARAMETER;
  gActiveKeyCallback = NotifyFunction;
  gActiveKeyContext = NotifyContext;
  gActiveKeyEvent = (EFI_EVENT)(uintptr_t)0x53494D45ULL;
  *Event = gActiveKeyEvent;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI SimSetTimer (
  IN EFI_EVENT       Event,
  IN EFI_TIMER_DELAY Type,
  IN UINT64          TriggerTime
  )
{
  (void)Event;
  (void)Type;
  (void)TriggerTime;
  return EFI_SUCCESS;
}

static EFI_STATUS EFIAPI SimCloseEvent (IN EFI_EVENT Event) {
  if (Event == gActiveKeyEvent) {
    gActiveKeyCallback = NULL;
    gActiveKeyContext = NULL;
    gActiveKeyEvent = NULL;
  }
  return EFI_SUCCESS;
}

static VOID EFIAPI SimCopyMemBs (IN VOID *Dst, IN CONST VOID *Src, IN UINTN Len) {
  CopyMem (Dst, Src, Len);
}

static EFI_STATUS EFIAPI SimCalculateCrc32 (IN VOID *Data, IN UINTN DataSize, OUT UINT32 *Crc32) {
  if (!Data || !Crc32) return EFI_INVALID_PARAMETER;
  *Crc32 = CalcCrc32Bytes (Data, DataSize);
  return EFI_SUCCESS;
}

static EFI_BOOT_SERVICES gBootServices = {
  SimHandleProtocol,
  SimLocateProtocol,
  SimCreateEvent,
  SimSetTimer,
  SimCloseEvent,
  SimCopyMemBs,
  SimCalculateCrc32
};

static EFI_SYSTEM_TABLE     gSystemTable     = { NULL, &gConOut };
static EFI_RUNTIME_SERVICES gRuntimeServices = { 0 };

EFI_BOOT_SERVICES    *gBS = &gBootServices;
EFI_SYSTEM_TABLE     *gST = &gSystemTable;
EFI_RUNTIME_SERVICES *gRT = &gRuntimeServices;

/* =========================================================================
 * Qcom / BootLib / OEM BootOps Shims
 * ========================================================================= */
EFI_STATUS GetBlkIOHandles (
  IN  UINT32            SelectionAttrib,
  IN  PartiSelectFilter *FilterData,
  OUT HandleInfo        *HandleInfoList,
  IN OUT UINT32         *MaxHandles
  )
{
  (void)SelectionAttrib;
  if (!HandleInfoList || !MaxHandles || *MaxHandles == 0U) {
    return EFI_INVALID_PARAMETER;
  }
  if (FilterData && FilterData->PartitionLabel &&
      StrCmp (FilterData->PartitionLabel, L"misc") == 0) {
    HandleInfoList[0].BlkIo = &gMiscBlkIo;
    *MaxHandles = 1U;
    return EFI_SUCCESS;
  }
  if (FilterData && FilterData->PartitionType &&
      GuidEquals (FilterData->PartitionType, &gEfiMiscPartitionGuid)) {
    HandleInfoList[0].BlkIo = &gMiscBlkIo;
    *MaxHandles = 1U;
    return EFI_SUCCESS;
  }
  *MaxHandles = 0U;
  return EFI_NOT_FOUND;
}

static EFI_STATUS SimReadPartitionRaw (
  IN  CONST CHAR16 *PartitionLabel,
  IN  UINT32        Offset,
  IN  UINT32        FieldLen,
  OUT VOID         *OutBuf
  )
{
  if (!PartitionLabel || !OutBuf || FieldLen == 0U) {
    return EFI_INVALID_PARAMETER;
  }
  if (StrCmp (PartitionLabel, L"oemowninfo") != 0 || !gCfg.OemOwnInfoPresent) {
    return EFI_NOT_FOUND;
  }

  UINT8 page[1024];
  memset (page, 0xFF, sizeof (page));

  /* Lenovo oemowninfo field offsets from OemPlatformLibLenovo.c */
  if (gCfg.SerialNo[0] != '\0') {
    memset (page + 0x0000, 0, 0x20);
    snprintf ((char *)(page + 0x0000), 0x20, "%s", gCfg.SerialNo);
  }
  if (gCfg.Psn[0] != '\0') {
    memset (page + 0x0021, 0, 0x20);
    snprintf ((char *)(page + 0x0021), 0x20, "%s", gCfg.Psn);
  }
  if (gCfg.BuildDisplayId[0] != '\0') {
    memset (page + 0x018A, 0, 0x80);
    snprintf ((char *)(page + 0x018A), 0x80, "%s", gCfg.BuildDisplayId);
  }
  if (gCfg.BannerModel[0] != '\0') {
    memset (page + 0x020B, 0, 0x20);
    snprintf ((char *)(page + 0x020B), 0x20, "%s", gCfg.BannerModel);
  }

  /* Country code at 0x00E4 (0x20 bytes) */
  if (strcmp (gCfg.OemOwnInfoCountry, "unset") == 0) {
    memset (page + 0x00E4, 0x00, 0x20);
  } else if (strcmp (gCfg.OemOwnInfoCountry, "corrupt") == 0) {
    memset (page + 0x00E4, 0x01, 0x04);
    page[0x00E8] = '\0';
  } else if (strcmp (gCfg.OemOwnInfoCountry, "unavailable") == 0) {
    if (Offset == 0x00E4U) return EFI_DEVICE_ERROR;
  } else {
    memset (page + 0x00E4, 0, 0x20);
    snprintf ((char *)(page + 0x00E4), 0x20, "%s", gCfg.OemOwnInfoCountry);
  }

  if (Offset + FieldLen > sizeof (page)) {
    return EFI_BAD_BUFFER_SIZE;
  }
  memcpy (OutBuf, page + Offset, FieldLen);
  return EFI_SUCCESS;
}

EFI_STATUS ReadDeviceInfoOemPayload (OUT VOID *OutBuf, IN UINT32 BufLen) {
  if (!OutBuf || BufLen < DEVINFO_OEM_PAYLOAD_SIZE) return EFI_INVALID_PARAMETER;
  if (!gDevInfoOemPayloadReadable) return EFI_DEVICE_ERROR;
  memcpy (OutBuf, gDevInfoOemPayload, DEVINFO_OEM_PAYLOAD_SIZE);
  return EFI_SUCCESS;
}

EFI_STATUS WriteDeviceInfoOemPayload (IN CONST VOID *InBuf, IN UINT32 BufLen) {
  if (!InBuf || BufLen > DEVINFO_OEM_PAYLOAD_SIZE) return EFI_INVALID_PARAMETER;
  memcpy (gDevInfoOemPayload, InBuf, BufLen);
  gDevInfoOemPayloadReadable = TRUE;
  /* Sync RpmbRegionMode from written payload so frontend stays synchronized */
  if (BufLen >= 28 && memcmp (gDevInfoOemPayload, "deadbeef", 8) == 0) {
    char reg[17];
    memcpy (reg, gDevInfoOemPayload + 12, 16);
    reg[16] = '\0';
    snprintf (gCfg.RpmbRegionMode, sizeof (gCfg.RpmbRegionMode), "%s", reg);
  }
  return EFI_SUCCESS;
}

static EFI_STATUS SimGetRootCardSerial (
  OUT UINT8  *OutSerial,
  IN  UINT32  MaxLen,
  OUT UINT32 *OutLen
  )
{
  const char *demo = "SIMCARD0001";
  UINT32 n = (UINT32)strlen (demo);
  if (!OutSerial || !OutLen || MaxLen < n) return EFI_BUFFER_TOO_SMALL;
  memcpy (OutSerial, demo, n);
  *OutLen = n;
  return EFI_SUCCESS;
}

static CONST OEM_BOOT_OPS gOemBootOps = {
  SimReadPartitionRaw,
  ReadDeviceInfoOemPayload,
  SimGetRootCardSerial
};

CONST OEM_BOOT_OPS *GetOemBootOps (VOID) { return &gOemBootOps; }

EFI_STATUS BoardSerialNum (CHAR8 *StrSerialNum, UINT32 Len) {
  if (!StrSerialNum || Len == 0U) return EFI_INVALID_PARAMETER;
  if (!EFI_ERROR (OemPlatformGetSerialNum (&gOemBootOps, StrSerialNum, Len)) &&
      StrSerialNum[0] != '\0') {
    return EFI_SUCCESS;
  }
  snprintf (StrSerialNum, Len, "%s", gCfg.SerialNo[0] ? gCfg.SerialNo : "DEMO00001234");
  return EFI_SUCCESS;
}

VOID BoardHwPlatformName (CHAR8 *StrHwPlatform, UINT32 Len) {
  if (StrHwPlatform && Len > 0U) {
    snprintf (StrHwPlatform, Len, "%s", gCfg.HwPlatform[0] ? gCfg.HwPlatform : "QRD");
  }
}

VOID GetRootDeviceType (CHAR8 *StrDeviceType, UINT32 Len) {
  if (StrDeviceType && Len > 0U) {
    snprintf (StrDeviceType, Len, "%s", gCfg.RootDeviceType[0] ? gCfg.RootDeviceType : "UFS");
  }
}

MemCardType CheckRootDeviceType (VOID) { return UFS; }
BOOLEAN IsSecureBootEnabled (VOID) { return gCfg.SecureBoot; }
BOOLEAN IsEnableDisplayMenuFlagSupported (VOID) { return TRUE; }
BOOLEAN IsDynamicPartitionSupport (VOID) { return TRUE; }

BOOLEAN IsUnlocked (VOID) { return gCfg.IsUnlocked; }
BOOLEAN IsUnlockCritical (VOID) { return gCfg.IsUnlockCritical; }
DEVICE_INFO_SOURCE GetDeviceInfoSource (VOID) { return (DEVICE_INFO_SOURCE)gCfg.DeviceInfoSource; }

CONST CHAR8 *GetDeviceInfoSourceString (VOID) {
  switch (gCfg.DeviceInfoSource) {
  case DEVICE_INFO_SOURCE_RPMB: return "RPMB";
  case DEVICE_INFO_SOURCE_DEVINFO_PART: return "devinfo";
  case DEVICE_INFO_SOURCE_DEFAULTS: return "defaults";
  default: return "unknown";
  }
}

EFI_STATUS SetDeviceUnlockValue (UINT32 Type, BOOLEAN State) {
  if (Type == UNLOCK) {
    gCfg.IsUnlocked = State;
    RecordEvent (State ? "Bootloader unlocked (demo state updated)" : "Bootloader locked (demo state updated)");
  } else if (Type == UNLOCK_CRITICAL) {
    gCfg.IsUnlockCritical = State;
    RecordEvent (State ? "Critical partitions unlocked (demo state updated)" : "Critical partitions locked (demo state updated)");
  }
  return EFI_SUCCESS;
}

EFI_STATUS ReadWriteDeviceInfo (vb_device_state_op_t DeviceInfoOp, VOID *DevInfo, UINT32 Size) {
  (void)DeviceInfoOp;
  if (DevInfo && Size > 0U) memset (DevInfo, 0, Size);
  return EFI_SUCCESS;
}

EFI_STATUS ReadAllowUnlockFlag (OUT UINT32 *IsAllowUnlock) {
  if (!IsAllowUnlock) return EFI_INVALID_PARAMETER;
  *IsAllowUnlock = gCfg.AllowUnlock ? 1U : 0U;
  return EFI_SUCCESS;
}

EFI_STATUS WriteAllowUnlockFlag (IN BOOLEAN AllowUnlock) {
  gCfg.AllowUnlock = AllowUnlock;
  RecordEvent (AllowUnlock ? "FRP OEM Unlock Switch enabled (0x01)" : "FRP OEM Unlock Switch disabled (0x00)");
  return EFI_SUCCESS;
}

EFI_STATUS ClearAllRollbackIndices (VOID) {
  RecordEvent ("Cleared RPMB rollback indices 0..31 (simulated)");
  return EFI_SUCCESS;
}

Slot GetCurrentSlotSuffix (VOID) {
  Slot s;
  memset (&s, 0, sizeof (s));
  for (size_t i = 0; i < MAX_SLOT_SUFFIX_SZ - 1U && gCfg.CurrentSlot[i] != '\0'; i++) {
    s.Suffix[i] = (CHAR16)(uint8_t)gCfg.CurrentSlot[i];
  }
  return s;
}

EFI_STATUS SetActiveSlot (Slot *NewSlot, BOOLEAN ResetSuccessBit) {
  (void)NewSlot;
  (void)ResetSuccessBit;
  return EFI_SUCCESS;
}

EFI_STATUS HandleActiveSlotUnbootable (BOOLEAN Reset) {
  (void)Reset;
  return EFI_SUCCESS;
}

EFI_STATUS WriteToPartition (EFI_GUID *Ptype, VOID *Msg, UINT32 MsgSize) {
  (void)Ptype; (void)Msg; (void)MsgSize;
  return EFI_SUCCESS;
}

EFI_STATUS GetNandMiscPartiGuid (EFI_GUID *Ptype) {
  if (Ptype) *Ptype = gEfiMiscPartitionGuid;
  return EFI_SUCCESS;
}

EFI_STATUS WriteRecoveryMessage (CHAR8 *Command) {
  CHAR8 msg[128];
  snprintf (msg, sizeof (msg), "WriteRecoveryMessage(%s)", Command ? Command : "");
  RecordEvent (msg);
  return EFI_SUCCESS;
}

EFI_STATUS GetKeyPress (UINT32 *KeyPressed) {
  if (!KeyPressed) return EFI_INVALID_PARAMETER;
  *KeyPressed = gSimKeyPressed;
  return EFI_SUCCESS;
}

VOID RebootDevice (UINT8 RebootReason) {
  const char *name = "UNKNOWN";
  switch (RebootReason) {
  case NORMAL_MODE: name = "NORMAL_MODE"; break;
  case RECOVERY_MODE: name = "RECOVERY_MODE"; break;
  case FASTBOOT_MODE: name = "FASTBOOT_MODE"; break;
  case EMERGENCY_DLOAD: name = "EMERGENCY_DLOAD (9008 EDL)"; break;
  default: break;
  }
  CHAR8 ev[128];
  snprintf (ev, sizeof (ev), "Intercepted RebootDevice(%s)", name);
  RecordEvent (ev);
  DEBUG ((EFI_D_WARN, "[Sim] %a\n", ev));
  gNeedResumeMenu = TRUE;
}

VOID ShutdownDevice (VOID) {
  RecordEvent ("Intercepted ShutdownDevice (Power Off)");
  DEBUG ((EFI_D_WARN, "[Sim] Intercepted ShutdownDevice\n"));
  gNeedResumeMenu = TRUE;
}

EFI_STATUS VerifiedBootMenuShowScreen (OPTION_MENU_INFO *OptionMenuInfo, DISPLAY_MENU_TYPE Type) {
  (void)OptionMenuInfo; (void)Type;
  return EFI_SUCCESS;
}

EFI_STATUS VerifiedBootMenuUpdateShowScreen (OPTION_MENU_INFO *OptionMenuInfo) {
  (void)OptionMenuInfo;
  return EFI_SUCCESS;
}

/* =========================================================================
 * Trailing Boot & Super Partition Shims
 * ========================================================================= */
EFI_STATUS ResolveBootPartitionForSlot (
  IN  CONST CHAR16 *SlotSuffix OPTIONAL,
  OUT CHAR16       *BootPartName,
  IN  UINTN        BootPartNameMaxChars
  )
{
  (void)SlotSuffix;
  if (!BootPartName || BootPartNameMaxChars < 8U) return EFI_INVALID_PARAMETER;
  if (strcmp (gCfg.TrailingBootState, "unavailable") == 0) {
    return EFI_NOT_FOUND;
  }
  BootPartName[0] = L'b'; BootPartName[1] = L'o'; BootPartName[2] = L'o'; BootPartName[3] = L't';
  BootPartName[4] = 0;
  return EFI_SUCCESS;
}

EFI_STATUS ReadTrailingBootMeta (
  IN  CONST CHAR16            *BootPartName,
  OUT PABL_TRAILING_BOOT_META *OutMeta
  )
{
  (void)BootPartName;
  if (!OutMeta) return EFI_INVALID_PARAMETER;
  memset (OutMeta, 0, sizeof (*OutMeta));
  if (strcmp (gCfg.TrailingBootState, "present") == 0) {
    OutMeta->Magic = PABL_TRAILING_BOOT_MAGIC;
    OutMeta->Version = PABL_TRAILING_BOOT_VERSION;
    OutMeta->PayloadSize = gCfg.TrailingBootKb * 1024ULL;
    OutMeta->HeaderVersion = gCfg.TrailingBootHdrVer;
    return EFI_SUCCESS;
  }
  if (strcmp (gCfg.TrailingBootState, "corrupt") == 0) {
    return EFI_COMPROMISED_DATA;
  }
  return EFI_NOT_FOUND;
}

BOOLEAN IsStockAblUnlockedHandoff (VOID) { return gCfg.Avb2Mode && gCfg.IsUnlocked; }
BOOLEAN HasStockAblVerifiedBootHandoff (VOID) { return gCfg.Avb2Mode; }
BOOLEAN IsAvb2ModeDetected (VOID) { return gCfg.Avb2Mode; }
BOOLEAN IsAvb2PassthroughActive (VOID) { return gCfg.Avb2Mode && IsAvb2PassthroughEnabled (); }
BOOLEAN IsNoAvbRealOrangeEligible (VOID) {
  if (!gCfg.SupportsNoAvb) {
    return FALSE;
  }
  return !gCfg.Avb2Mode && gCfg.IsUnlocked &&
         (gCfg.DeviceInfoSource == DEVICE_INFO_SOURCE_RPMB ||
          gCfg.DeviceInfoSource == DEVICE_INFO_SOURCE_DEVINFO_PART);
}
BOOLEAN IsNoAvbRealOrangeActive (VOID) {
  return IsNoAvbRealOrangeEligible () && IsNoAvbOrangeModeEnabled ();
}
CONST CHAR8 *GetEffectiveVerifiedBootModeName (VOID) {
  if (gCfg.Avb2Mode) {
    return IsAvb2PassthroughEnabled () ? "avb2-passthrough" : "avb2-blocked";
  }
  if (!gCfg.SupportsNoAvb) {
    return "noavb-unsupported";
  }
  return IsNoAvbRealOrangeActive () ? "noavb-orange" : "noavb-green";
}

EFI_STATUS InspectNoAvbOemRot (
  IN  CONST VOID          *BootBuf OPTIONAL,
  IN  UINTN               BootSize,
  OUT NO_AVB_OEM_ROT_INFO *OutInfo
  )
{
  (void)BootBuf;
  (void)BootSize;
  if (!OutInfo) return EFI_INVALID_PARAMETER;
  memset (OutInfo, 0, sizeof (*OutInfo));
  snprintf (OutInfo->SourceName, sizeof (OutInfo->SourceName), "%s",
            gCfg.TrailingBootOemSrc[0] ? gCfg.TrailingBootOemSrc : "vendor_boot");

  if (strcmp (gCfg.TrailingBootOemKey, "match") == 0 ||
      strcmp (gCfg.TrailingBootOemKey, "ready") == 0) {
    OutInfo->HasPublicKey = TRUE;
    OutInfo->FromOemPartition = TRUE;
    OutInfo->TrailingBootPkMatchesOem = TRUE;
    OutInfo->HasVbh = TRUE;
    OutInfo->VbhAllChainKeysMatch = TRUE;
    OutInfo->VbhAlgorithmType = 2U;
    OutInfo->VbhSliceCount = 4U;
    OutInfo->VbhTotalSize = 17664U;
    OutInfo->VbhCmdlineDigestLen = 32U;
    snprintf (OutInfo->VbhSourceName, sizeof (OutInfo->VbhSourceName), "avb2-live-chain");
    return EFI_SUCCESS;
  }
  if (strcmp (gCfg.TrailingBootOemKey, "mismatch") == 0) {
    OutInfo->HasPublicKey = TRUE;
    OutInfo->FromOemPartition = TRUE;
    OutInfo->HasTrailingBootAvb = TRUE;
    OutInfo->TrailingBootPkLen = 520U;
    return EFI_SUCCESS;
  }
  if (strcmp (gCfg.TrailingBootOemKey, "noavb") == 0) {
    OutInfo->HasPublicKey = TRUE;
    OutInfo->FromOemPartition = TRUE;
    return EFI_SUCCESS;
  }
  if (strcmp (gCfg.TrailingBootOemKey, "fallback") == 0) {
    OutInfo->HasPublicKey = TRUE;
    OutInfo->FromOemPartition = FALSE;
    return EFI_SUCCESS;
  }
  return EFI_NOT_FOUND;
}

static SUPER_PARTITION_STATE gSuperState;

EFI_STATUS InspectSuperPartitionState (
  IN  BOOLEAN                     ForceRefresh,
  OUT CONST SUPER_PARTITION_STATE **OutState
  )
{
  (void)ForceRefresh;
  if (!OutState) return EFI_INVALID_PARAMETER;
  *OutState = NULL;
  if (strcmp (gCfg.SuperState, "unavailable") == 0) {
    return EFI_NOT_FOUND;
  }
  memset (&gSuperState, 0, sizeof (gSuperState));
  gSuperState.Valid = TRUE;
  gSuperState.SuperFound = TRUE;
  snprintf (gSuperState.ActiveSlotSuffix, sizeof (gSuperState.ActiveSlotSuffix), "%s", gCfg.CurrentSlot);
  gSuperState.PartitionCount = gCfg.SuperParts;

  if (strcmp (gCfg.SuperState, "healthy") == 0) {
    gSuperState.Healthy = TRUE;
    gSuperState.VabUnmergedCount = 0U;
  } else if (strcmp (gCfg.SuperState, "vab_unmerged") == 0) {
    gSuperState.Healthy = TRUE;
    gSuperState.VabUnmergedCount = 1U;
    if (strcmp (gCfg.SuperVabStatus, "merging") == 0) {
      gSuperState.SnapshotMergeStatus = MERGING;
    } else if (strcmp (gCfg.SuperVabStatus, "cancelled") == 0) {
      gSuperState.SnapshotMergeStatus = CANCELLED;
    } else {
      gSuperState.SnapshotMergeStatus = SNAPSHOTTED;
    }
  } else {
    gSuperState.Healthy = FALSE;
    snprintf (gSuperState.SummaryReason, sizeof (gSuperState.SummaryReason), "%s",
              gCfg.SuperReason[0] ? gCfg.SuperReason : "metadata corrupt");
  }
  *OutState = &gSuperState;
  return EFI_SUCCESS;
}

CONST CHAR8 *SuperSnapshotStatusToString (IN VirtualAbMergeStatus Status) {
  switch (Status) {
  case SNAPSHOTTED: return "snapshotted";
  case MERGING: return "merging";
  case CANCELLED: return "cancelled";
  case NONE_MERGE_STATUS: return "none";
  default: return "unknown";
  }
}

/* =========================================================================
 * Sync Config -> Virtual misc & OemPayload & Framebuffer
 * ========================================================================= */
static void SyncConfigToVirtualStorage (void) {
  memset (gMiscMem, 0, sizeof (gMiscMem));

  /* POST_ABL_MISC_CFG at 0x1000 (32 bytes, CRC32 at offset 28) */
  uint8_t *cfg = gMiscMem + 0x1000U;
  uint32_t magic = 0x4C424150U;
  uint16_t ver = 1U;
  memcpy (cfg + 0, &magic, 4);
  memcpy (cfg + 4, &ver, 2);
  cfg[6] = gCfg.PrimaryBootTarget;
  cfg[7] = POST_ABL_ONESHOT_NONE;
  cfg[8] = gCfg.ScreenLogEnabled ? 0U : 1U;
  cfg[9] = 0U;
  cfg[10] = gCfg.UiLanguage;
  cfg[11] = POST_ABL_BOOT_WDOG_DEFAULT;
  cfg[14] = (strcmp (gCfg.SceneMode, "license_terms") == 0 ||
             strcmp (gCfg.SceneMode, "fastboot_declined") == 0)
                ? 0U
                : 1U;
  uint32_t crc = CalcCrc32Bytes (cfg, 28);
  memcpy (cfg + 28, &crc, 4);

  /* PABL_UPDATE_HINT at 0x2000 (128 bytes) */
  if (gCfg.UpdateAvailable) {
    PABL_UPDATE_HINT hint;
    memset (&hint, 0, sizeof (hint));
    hint.Magic = PABL_UPD_MISC_MAGIC;
    hint.StructVersion = PABL_UPD_MISC_VERSION;
    hint.Flags = PABL_UPD_FLAG_ENABLED;
    hint.LatestPablVerCode = gCfg.UpdateVerCode;
    hint.DismissedVerCode = 0U;
    snprintf (hint.LatestPablVerName, sizeof (hint.LatestPablVerName), "%s", gCfg.UpdateVerName);
    hint.Crc32 = CalcCrc32Bytes (&hint, OFFSET_OF (PABL_UPDATE_HINT, Crc32));
    memcpy (gMiscMem + PABL_UPD_MISC_OFFSET, &hint, sizeof (hint));
  }

  /* PABL_RTC_ANCHOR at 0x2100 (64 bytes) */
  if (gCfg.LateNightEnabled) {
    PABL_RTC_ANCHOR anc;
    memset (&anc, 0, sizeof (anc));
    anc.Magic = PABL_RTC_MISC_MAGIC;
    anc.StructVersion = PABL_RTC_MISC_VERSION;
    anc.Flags = PABL_RTC_FLAG_VALID;
    anc.AnchorRtcRaw = 1000U;
    anc.TzOffsetSec = 0;
    anc.AnchorUtcSec = 1700006400LL; /* 1700006400 % 86400 == 00:00:00 UTC */
    anc.Crc32 = CalcCrc32Bytes (&anc, OFFSET_OF (PABL_RTC_ANCHOR, Crc32));
    memcpy (gMiscMem + PABL_RTC_MISC_OFFSET, &anc, sizeof (anc));
  }

  /* Virtual DevInfo OemPayload (LENOVO_OEM_REGION_INFO) */
  memset (gDevInfoOemPayload, 0, sizeof (gDevInfoOemPayload));
  gDevInfoOemPayloadReadable = TRUE;
  if (strcmp (gCfg.RpmbRegionMode, "unavailable") == 0) {
    gDevInfoOemPayloadReadable = FALSE;
  } else if (strcmp (gCfg.RpmbRegionMode, "unset") == 0) {
    memset (gDevInfoOemPayload, 0x00, sizeof (gDevInfoOemPayload));
  } else if (strcmp (gCfg.RpmbRegionMode, "corrupt") == 0) {
    memcpy (gDevInfoOemPayload, "deadbeef", 8);
    gDevInfoOemPayload[8] = 99; /* >= LENOVO_REGION_MAX_VER */
  } else if (strcmp (gCfg.RpmbRegionMode, "invalid") == 0) {
    uint32_t rver = 1U;
    memcpy (gDevInfoOemPayload + 0, "deadbeef", 8);
    memcpy (gDevInfoOemPayload + 8, &rver, 4);
    memcpy (gDevInfoOemPayload + 12, "XYZ", 3);
    memcpy (gDevInfoOemPayload + 28, "beefdead", 8);
  } else {
    uint32_t rver = 1U;
    memcpy (gDevInfoOemPayload + 0, "deadbeef", 8);
    memcpy (gDevInfoOemPayload + 8, &rver, 4);
    snprintf ((char *)(gDevInfoOemPayload + 12), 16, "%s", gCfg.RpmbRegionMode);
    memcpy (gDevInfoOemPayload + 28, "beefdead", 8);
  }
}

static void ClearBootLogoBuffer (void) {
  if (gBootLogoMem != NULL) {
    UINT32 total = gCfg.Width * gCfg.Height;
    UINT32 *dst = (UINT32 *)gBootLogoMem;
    for (UINT32 i = 0U; i < total; i++) {
      dst[i] = 0xFF000000U;
    }
  }
  gBootLogoLoaded = FALSE;
}

static BOOLEAN LoadBootLogoFromFile (const char *Path) {
  if (!gBootLogoMem || !Path || Path[0] == '\0') {
    return FALSE;
  }
  FILE *fp = fopen (Path, "rb");
  if (!fp) {
    return FALSE;
  }
  size_t expected = (size_t)gCfg.Width * (size_t)gCfg.Height * 4U;
  UINT8 *tmp = (UINT8 *)malloc (expected);
  if (!tmp) {
    fclose (fp);
    return FALSE;
  }
  size_t got = fread (tmp, 1, expected, fp);
  int extra = fgetc (fp);
  fclose (fp);
  if (got != expected || extra != EOF) {
    free (tmp);
    return FALSE;
  }
  memcpy (gBootLogoMem, tmp, expected);
  free (tmp);
  gBootLogoLoaded = TRUE;
  return TRUE;
}

static void BlitBootLogoToFramebufferAndBackup (void) {
  if (!gDisplayMem) {
    return;
  }
  size_t totalBytes = (size_t)gCfg.Width * (size_t)gCfg.Height * 4U;
  if (gBootLogoMem != NULL && gBootLogoLoaded) {
    memcpy (gDisplayMem, gBootLogoMem, totalBytes);
  } else {
    UINT32 total = gCfg.Width * gCfg.Height;
    UINT32 *fb = (UINT32 *)gDisplayMem;
    for (UINT32 i = 0U; i < total; i++) {
      fb[i] = 0xFF000000U;
    }
  }
  FreeBootLogoBltBuffer ();
  BackUpBootLogoBltBuffer ();
}

static void ResetAndRedrawMenu (void) {
  UINT8 oneShot = POST_ABL_ONESHOT_NONE;
  SyncConfigToVirtualStorage ();
  if (gActiveKeyEvent != NULL) {
    gBS->CloseEvent (gActiveKeyEvent);
  }
  BlitBootLogoToFramebufferAndBackup ();

  if (strcmp (gCfg.SceneMode, "fastboot") == 0) {
    gSuppressFbSerial = FALSE;
    ConsumePostAblOneShotAndInitCfg (&oneShot);
    SetLicenseTermsDeclined (FALSE);
    DisplayFastbootMenu ();
    /* Prime key release state */
    if (gActiveKeyCallback) {
      gSimKeyPressed = SCAN_NULL;
      gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);
    }
  } else if (strcmp (gCfg.SceneMode, "license_terms") == 0) {
    gSuppressFbSerial = FALSE;
    ConsumePostAblOneShotAndInitCfg (&oneShot);
    SetLicenseTermsDeclined (FALSE);
    gSimTimerMs = 1000ULL;
    DisplayLicenseTermsMenu (FALSE);
    if (gCfg.TermsElapsedSec > 0U) {
      gSimTimerMs += (UINT64)gCfg.TermsElapsedSec * 1000ULL;
    }
    if (gActiveKeyCallback) {
      gSimKeyPressed = SCAN_NULL;
      gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);
    }
  } else if (strcmp (gCfg.SceneMode, "fastboot_declined") == 0) {
    gSuppressFbSerial = FALSE;
    ConsumePostAblOneShotAndInitCfg (&oneShot);
    SetLicenseTermsDeclined (TRUE);
    DisplayFastbootMenu ();
    if (gActiveKeyCallback) {
      gSimKeyPressed = SCAN_NULL;
      gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);
    }
  } else {
    gSuppressFbSerial = TRUE;
    ConsumePostAblOneShotAndInitCfg (&oneShot);
    RestoreBootLogoBitBuffer ();
    if (strcmp (gCfg.SceneMode, "boot_executing") == 0) {
      DisplayBootExecutingOverlay ();
    } else if (strcmp (gCfg.SceneMode, "boot_update") == 0) {
      DisplayBootUpdateHintOverlay ();
    }
  }
}

static void SimSendKey (UINT32 ScanCode) {
  gNeedResumeMenu = FALSE;

  if (gActiveKeyCallback) {
    gSimKeyPressed = SCAN_NULL;
    gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);

    gSimKeyPressed = ScanCode;
    gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);

    gSimKeyPressed = SCAN_NULL;
    gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);
  }

  if (gNeedResumeMenu) {
    gNeedResumeMenu = FALSE;
    ResumeFastbootMenu ();
  } else if (gActiveKeyEvent == NULL) {
    if (IsBootToEspRequested ()) {
      RecordEvent ("Intercepted Boot to UEFI ESP (staying in simulator)");
      ClearBootToEspRequest ();
      DEBUG ((EFI_D_WARN, "[Sim] Intercepted Boot to UEFI ESP\n"));
      ResumeFastbootMenu ();
    } else if (IsBootToAndroidRequested ()) {
      RecordEvent ("Intercepted Boot to Android / Trailing Boot (staying in simulator)");
      ClearBootToAndroidRequest ();
      DEBUG ((EFI_D_WARN, "[Sim] Intercepted Boot to Android\n"));
      ResumeFastbootMenu ();
    } else if (IsBootToRecoveryRequested ()) {
      RecordEvent ("Intercepted Boot to Recovery (staying in simulator)");
      ClearBootToRecoveryRequest ();
      DEBUG ((EFI_D_WARN, "[Sim] Intercepted Boot to Recovery\n"));
      ResumeFastbootMenu ();
    } else if (strcmp (gCfg.SceneMode, "license_terms") == 0) {
      if (IsLicenseTermsDeclined ()) {
        RecordEvent ("License terms declined -> Stock Restore Only Fastboot");
      } else {
        RecordEvent ("License terms accepted -> Normal Fastboot");
      }
      DisplayFastbootMenu ();
    }
  }

  if (gActiveKeyCallback) {
    gSimKeyPressed = SCAN_NULL;
    gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);
  }
}

/* =========================================================================
 * Framebuffer Dump & JSON Telemetry Output
 * ========================================================================= */
static BOOLEAN WriteFramebufferToFile (void) {
  if (!gDisplayMem || gCfg.FbPath[0] == '\0') return FALSE;
  FILE *fp = fopen (gCfg.FbPath, "wb");
  if (!fp) return FALSE;
  size_t totalBytes = (size_t)gCfg.Width * (size_t)gCfg.Height * 4U;
  size_t written = fwrite (gDisplayMem, 1, totalBytes, fp);
  fclose (fp);
  return written == totalBytes;
}

static void PrintJsonEscaped (const char *s) {
  putchar ('"');
  if (s) {
    while (*s) {
      unsigned char c = (unsigned char)*s++;
      if (c == '"' || c == '\\') {
        putchar ('\\');
        putchar ((int)c);
      } else if (c == '\n') {
        fputs ("\\n", stdout);
      } else if (c == '\r') {
        fputs ("\\r", stdout);
      } else if (c == '\t') {
        fputs ("\\t", stdout);
      } else if (c < 0x20U) {
        printf ("\\u%04x", c);
      } else {
        putchar ((int)c);
      }
    }
  }
  putchar ('"');
}

static UINT32 ComputeSimScaleFactor (void) {
  UINT32 numPerRow = (gCfg.Width < gCfg.Height) ? CHAR_NUM_PERROW_POR : CHAR_NUM_PERROW_HOR;
  UINT32 maxRow    = (gCfg.Width < gCfg.Height) ? MAX_ROW_FOR_POR : MAX_ROW_FOR_HOR;
  UINT32 sf1 = (gCfg.Width / EDK2_GLYPH_WIDTH) / numPerRow;
  UINT32 sf2 = (gCfg.Height / EDK2_GLYPH_HEIGHT) / maxRow;
  UINT32 sf  = (sf1 > sf2) ? sf2 : sf1;
  if (sf < 2U) sf = 1U;
  else if (sf > 4U) sf = 4U;
  return sf;
}

static void EmitStateJson (BOOLEAN Ok, const char *ErrMsg) {
  UINT32 sf = ComputeSimScaleFactor ();
  UINT32 maxCols = gCfg.Width / (EDK2_GLYPH_WIDTH * sf);
  UINT32 maxRows = gCfg.Height / (EDK2_GLYPH_HEIGHT * sf);

  printf ("{\"ok\":%s", Ok ? "true" : "false");
  if (ErrMsg) {
    printf (",\"error\":");
    PrintJsonEscaped (ErrMsg);
  }
  printf (",\"width\":%u,\"height\":%u", gCfg.Width, gCfg.Height);
  printf (",\"display_mode\":%s", (gCfg.Width < gCfg.Height) ? "\"portrait\"" : "\"horizontal\"");
  printf (",\"scale_factor\":%u,\"max_cols\":%u,\"max_rows\":%u", sf, maxCols, maxRows);
  printf (",\"ui_language\":%u,\"primary_boot_target\":%u", PablI18nGetLanguage (), GetPrimaryBootTarget ());
  printf (",\"terms_accepted\":%s,\"terms_declined\":%s,\"terms_delay_elapsed\":%s",
          IsLicenseTermsAccepted () ? "true" : "false",
          IsLicenseTermsDeclined () ? "true" : "false",
          IsLicenseTermsDelayElapsed () ? "true" : "false");
  printf (",\"is_unlocked\":%s,\"is_unlock_critical\":%s,\"allow_unlock\":%s",
          IsUnlocked () ? "true" : "false",
          IsUnlockCritical () ? "true" : "false",
          gCfg.AllowUnlock ? "true" : "false");
  printf (",\"screen_log_enabled\":%s", IsScreenLogDisplayEnabled () ? "true" : "false");
  printf (",\"scene_mode\":");
  PrintJsonEscaped (gCfg.SceneMode);
  printf (",\"boot_logo_loaded\":%s", gBootLogoLoaded ? "true" : "false");
  printf (",\"pabl_version_name\":");
  PrintJsonEscaped (PABL_FB_VERSION_NAME);
  printf (",\"pabl_version_code\":%u", (UINT32)PABL_FB_VERSION_CODE);
  printf (",\"boot_update_visible\":%s",
          (IsPostAblUpdateAvailable (NULL, 0, NULL) || PABL_FB_ALWAYS_SHOW_UPDATE_PROMPT) ? "true" : "false");
  printf (",\"rpmb_region\":");
  PrintJsonEscaped (gCfg.RpmbRegionMode);
  printf (",\"last_event\":");
  PrintJsonEscaped (gLastEvent);
  printf (",\"recent_logs\":[");
  for (UINT32 i = 0; i < gRecentLogCount; i++) {
    UINT32 idx = (gRecentLogHead + SIM_LOG_RING_LINES - gRecentLogCount + i) % SIM_LOG_RING_LINES;
    if (i > 0) putchar (',');
    PrintJsonEscaped (gRecentLogs[idx]);
  }
  printf ("]}\n");
  fflush (stdout);
}

/* =========================================================================
 * Default Config & Key-Value Setter
 * ========================================================================= */
static void InitDefaultConfig (UINT32 W, UINT32 H, const char *FbPath) {
  memset (&gCfg, 0, sizeof (gCfg));
  gCfg.Width = W;
  gCfg.Height = H;
  snprintf (gCfg.FbPath, sizeof (gCfg.FbPath), "%s", FbPath ? FbPath : "sim_fb.bgra");

  gCfg.OemLibrary = SIM_OEM_LENOVO;
  gCfg.HasOemOwnInfo = TRUE;
  gCfg.HasRpmbRegion = TRUE;
  gCfg.HasBoardIdDxe = TRUE;
  gCfg.HasBlUnlockSn = TRUE;
  gCfg.WifiOnlyNoImei = TRUE;
  gCfg.BootHwWdogGuard = FALSE;
  gCfg.SupportsNoAvb = TRUE;

  snprintf (gCfg.BannerModel, sizeof (gCfg.BannerModel), "TB522FU");
  snprintf (gCfg.AblProduct, sizeof (gCfg.AblProduct), "mojito");
  snprintf (gCfg.HwPlatform, sizeof (gCfg.HwPlatform), "QRD");
  snprintf (gCfg.RootDeviceType, sizeof (gCfg.RootDeviceType), "UFS");
  snprintf (gCfg.SerialNo, sizeof (gCfg.SerialNo), "DEMO00001234");
  snprintf (gCfg.Psn, sizeof (gCfg.Psn), "DEMOPSN0001");
  snprintf (gCfg.BuildDisplayId, sizeof (gCfg.BuildDisplayId), "ZUXOS_2.0_DEMO_USER");
  gCfg.OemOwnInfoPresent = TRUE;

  gCfg.SecureBoot = FALSE;
  gCfg.IsUnlocked = TRUE;
  gCfg.IsUnlockCritical = FALSE;
  gCfg.AllowUnlock = TRUE;
  gCfg.DeviceInfoSource = DEVICE_INFO_SOURCE_RPMB;
  snprintf (gCfg.CurrentSlot, sizeof (gCfg.CurrentSlot), "_a");
  gCfg.PrimaryBootTarget = POST_ABL_PRIMARY_BOOT_FASTBOOT;
  gCfg.UiLanguage = PABL_UI_LANG_EN;
  gCfg.ScreenLogEnabled = TRUE;

  gCfg.UpdateAvailable = FALSE;
  snprintf (gCfg.UpdateVerName, sizeof (gCfg.UpdateVerName), "v2.1.0");
  gCfg.UpdateVerCode = 999U;

  snprintf (gCfg.RpmbRegionMode, sizeof (gCfg.RpmbRegionMode), "PRC");
  snprintf (gCfg.OemOwnInfoCountry, sizeof (gCfg.OemOwnInfoCountry), "CNXX");

  snprintf (gCfg.TrailingBootState, sizeof (gCfg.TrailingBootState), "present");
  gCfg.TrailingBootKb = 34816ULL; /* 34.0 MiB */
  gCfg.TrailingBootHdrVer = 4U;
  snprintf (gCfg.TrailingBootOemKey, sizeof (gCfg.TrailingBootOemKey), "match");
  snprintf (gCfg.TrailingBootOemSrc, sizeof (gCfg.TrailingBootOemSrc), "vendor_boot");

  snprintf (gCfg.SuperState, sizeof (gCfg.SuperState), "healthy");
  gCfg.SuperParts = 12U;
  snprintf (gCfg.SuperVabStatus, sizeof (gCfg.SuperVabStatus), "snapshotted");
  snprintf (gCfg.SuperReason, sizeof (gCfg.SuperReason), "metadata corrupt");

  snprintf (gCfg.BatteryMode, sizeof (gCfg.BatteryMode), "flash_ok");
  gCfg.BatteryMv = 4180U;
  gCfg.BatteryReqMv = 3600U;

  gCfg.LateNightEnabled = FALSE;
  gCfg.LateNightHour = 2U;
  gCfg.LateNightMin = 30U;
  snprintf (gCfg.SceneMode, sizeof (gCfg.SceneMode), "fastboot");
}

static BOOLEAN ParseBoolVal (const char *v) {
  return (strcmp (v, "1") == 0 || AsciiStriCmp (v, "true") == 0 || AsciiStriCmp (v, "yes") == 0);
}

static void SetConfigKV (const char *Key, const char *Val) {
  if (!Key || !Val) return;

  if (strcmp (Key, "oem_library") == 0) {
    if (strcmp (Val, "lenovo") == 0) gCfg.OemLibrary = SIM_OEM_LENOVO;
    else if (strcmp (Val, "xiaomi") == 0) gCfg.OemLibrary = SIM_OEM_XIAOMI;
    else gCfg.OemLibrary = SIM_OEM_NULL;
  } else if (strcmp (Key, "has_oemowninfo") == 0) gCfg.HasOemOwnInfo = ParseBoolVal (Val);
  else if (strcmp (Key, "has_rpmb_region") == 0) gCfg.HasRpmbRegion = ParseBoolVal (Val);
  else if (strcmp (Key, "has_boardid_dxe") == 0) gCfg.HasBoardIdDxe = ParseBoolVal (Val);
  else if (strcmp (Key, "has_bl_unlock_sn") == 0) gCfg.HasBlUnlockSn = ParseBoolVal (Val);
  else if (strcmp (Key, "wifi_only_no_imei") == 0) gCfg.WifiOnlyNoImei = ParseBoolVal (Val);
  else if (strcmp (Key, "boot_hw_wdog_guard") == 0) gCfg.BootHwWdogGuard = ParseBoolVal (Val);
  else if (strcmp (Key, "supports_no_avb") == 0) {
    gCfg.SupportsNoAvb = ParseBoolVal (Val);
    if (!gCfg.SupportsNoAvb) {
      gCfg.Avb2Mode = TRUE;
    }
  }
  else if (strcmp (Key, "banner_model") == 0) snprintf (gCfg.BannerModel, sizeof (gCfg.BannerModel), "%s", Val);
  else if (strcmp (Key, "abl_product") == 0) snprintf (gCfg.AblProduct, sizeof (gCfg.AblProduct), "%s", Val);
  else if (strcmp (Key, "hw_platform") == 0) snprintf (gCfg.HwPlatform, sizeof (gCfg.HwPlatform), "%s", Val);
  else if (strcmp (Key, "root_device_type") == 0) snprintf (gCfg.RootDeviceType, sizeof (gCfg.RootDeviceType), "%s", Val);
  else if (strcmp (Key, "serial_no") == 0) snprintf (gCfg.SerialNo, sizeof (gCfg.SerialNo), "%s", Val);
  else if (strcmp (Key, "psn") == 0) snprintf (gCfg.Psn, sizeof (gCfg.Psn), "%s", Val);
  else if (strcmp (Key, "build_display_id") == 0) snprintf (gCfg.BuildDisplayId, sizeof (gCfg.BuildDisplayId), "%s", Val);
  else if (strcmp (Key, "oemowninfo_present") == 0) gCfg.OemOwnInfoPresent = ParseBoolVal (Val);
  else if (strcmp (Key, "secure_boot") == 0) gCfg.SecureBoot = ParseBoolVal (Val);
  else if (strcmp (Key, "is_unlocked") == 0) gCfg.IsUnlocked = ParseBoolVal (Val);
  else if (strcmp (Key, "is_unlock_critical") == 0) gCfg.IsUnlockCritical = ParseBoolVal (Val);
  else if (strcmp (Key, "allow_unlock") == 0) gCfg.AllowUnlock = ParseBoolVal (Val);
  else if (strcmp (Key, "avb2_mode") == 0) gCfg.Avb2Mode = ParseBoolVal (Val);
  else if (strcmp (Key, "device_info_source") == 0) {
    if (strcmp (Val, "devinfo") == 0) gCfg.DeviceInfoSource = DEVICE_INFO_SOURCE_DEVINFO_PART;
    else if (strcmp (Val, "defaults") == 0) gCfg.DeviceInfoSource = DEVICE_INFO_SOURCE_DEFAULTS;
    else gCfg.DeviceInfoSource = DEVICE_INFO_SOURCE_RPMB;
  } else if (strcmp (Key, "current_slot") == 0) {
    snprintf (gCfg.CurrentSlot, sizeof (gCfg.CurrentSlot), "%s", strcmp (Val, "non-AB") == 0 ? "" : Val);
  } else if (strcmp (Key, "primary_boot_target") == 0) gCfg.PrimaryBootTarget = (UINT8)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "ui_language") == 0) gCfg.UiLanguage = (UINT8)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "screen_log_enabled") == 0) gCfg.ScreenLogEnabled = ParseBoolVal (Val);
  else if (strcmp (Key, "update_available") == 0) gCfg.UpdateAvailable = ParseBoolVal (Val);
  else if (strcmp (Key, "update_ver_name") == 0) snprintf (gCfg.UpdateVerName, sizeof (gCfg.UpdateVerName), "%s", Val);
  else if (strcmp (Key, "update_ver_code") == 0) gCfg.UpdateVerCode = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "rpmb_region_mode") == 0) snprintf (gCfg.RpmbRegionMode, sizeof (gCfg.RpmbRegionMode), "%s", Val);
  else if (strcmp (Key, "oemowninfo_country_mode") == 0) snprintf (gCfg.OemOwnInfoCountry, sizeof (gCfg.OemOwnInfoCountry), "%s", Val);
  else if (strcmp (Key, "trailing_boot_state") == 0) snprintf (gCfg.TrailingBootState, sizeof (gCfg.TrailingBootState), "%s", Val);
  else if (strcmp (Key, "trailing_boot_kb") == 0) gCfg.TrailingBootKb = (UINT64)strtoull (Val, NULL, 10);
  else if (strcmp (Key, "trailing_boot_hdr_ver") == 0) gCfg.TrailingBootHdrVer = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "trailing_boot_oem_key") == 0) snprintf (gCfg.TrailingBootOemKey, sizeof (gCfg.TrailingBootOemKey), "%s", Val);
  else if (strcmp (Key, "trailing_boot_oem_src") == 0) snprintf (gCfg.TrailingBootOemSrc, sizeof (gCfg.TrailingBootOemSrc), "%s", Val);
  else if (strcmp (Key, "super_state") == 0) snprintf (gCfg.SuperState, sizeof (gCfg.SuperState), "%s", Val);
  else if (strcmp (Key, "super_parts") == 0) gCfg.SuperParts = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "super_vab_status") == 0) snprintf (gCfg.SuperVabStatus, sizeof (gCfg.SuperVabStatus), "%s", Val);
  else if (strcmp (Key, "super_reason") == 0) snprintf (gCfg.SuperReason, sizeof (gCfg.SuperReason), "%s", Val);
  else if (strcmp (Key, "battery_mode") == 0) snprintf (gCfg.BatteryMode, sizeof (gCfg.BatteryMode), "%s", Val);
  else if (strcmp (Key, "battery_mv") == 0) gCfg.BatteryMv = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "battery_req_mv") == 0) gCfg.BatteryReqMv = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "late_night_enabled") == 0) gCfg.LateNightEnabled = ParseBoolVal (Val);
  else if (strcmp (Key, "late_night_hour") == 0) gCfg.LateNightHour = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "late_night_min") == 0) gCfg.LateNightMin = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "terms_elapsed_sec") == 0) gCfg.TermsElapsedSec = (UINT32)strtoul (Val, NULL, 10);
  else if (strcmp (Key, "scene_mode") == 0) {
    if (strcmp (Val, "boot_clean") == 0 ||
        strcmp (Val, "boot_executing") == 0 ||
        strcmp (Val, "boot_update") == 0 ||
        strcmp (Val, "license_terms") == 0 ||
        strcmp (Val, "fastboot_declined") == 0) {
      snprintf (gCfg.SceneMode, sizeof (gCfg.SceneMode), "%s", Val);
    } else {
      snprintf (gCfg.SceneMode, sizeof (gCfg.SceneMode), "fastboot");
    }
  }
}

int main (int argc, char **argv) {
  UINT32 width = 3840U;
  UINT32 height = 2560U;
  const char *fbPath = "sim_fb.bgra";

  for (int i = 1; i < argc; i++) {
    if (strcmp (argv[i], "--width") == 0 && i + 1 < argc) {
      width = (UINT32)strtoul (argv[++i], NULL, 10);
    } else if (strcmp (argv[i], "--height") == 0 && i + 1 < argc) {
      height = (UINT32)strtoul (argv[++i], NULL, 10);
    } else if (strcmp (argv[i], "--fb") == 0 && i + 1 < argc) {
      fbPath = argv[++i];
    }
  }

  if (width < 320U || width > SIM_MAX_RES_DIM || height < 240U || height > SIM_MAX_RES_DIM) {
    fprintf (stderr, "Invalid resolution %ux%u (supported 320..%u x 240..%u)\n",
             width, height, SIM_MAX_RES_DIM, SIM_MAX_RES_DIM);
    return 2;
  }

  gDisplayMem = (UINT8 *)calloc (1, (size_t)SIM_FB_ARENA_BYTES);
  if (!gDisplayMem) {
    fprintf (stderr, "Failed to allocate display arena\n");
    return 1;
  }

  gBootLogoMem = (UINT8 *)calloc (1, (size_t)width * (size_t)height * 4U);
  if (!gBootLogoMem) {
    free (gDisplayMem);
    fprintf (stderr, "Failed to allocate boot logo buffer\n");
    return 1;
  }

  InitDefaultConfig (width, height, fbPath);
  ClearBootLogoBuffer ();

  gGopInfo.Version = 0U;
  gGopInfo.HorizontalResolution = width;
  gGopInfo.VerticalResolution = height;
  gGopInfo.PixelsPerScanLine = width;
  gGopMode.MaxMode = 1U;
  gGopMode.Mode = 0U;
  gGopMode.Info = &gGopInfo;
  gGopMode.SizeOfInfo = sizeof (gGopInfo);
  gGopMode.FrameBufferBase = (UINT64)(uintptr_t)gDisplayMem;
  gGopMode.FrameBufferSize = (UINTN)((size_t)width * (size_t)height * 4U);

  /* Override FrameBufferSerialPortLib.c runtime dimensions before SerialPortInitialize */
  gWidth = width;
  gHeight = height;
  gBpp = 32U;
  if (!RETURN_ERROR (SerialPortInitialize ())) {
    gSerialReady = TRUE;
  }

  DrawMenuInit ();
  ResetAndRedrawMenu ();
  WriteFramebufferToFile ();
  EmitStateJson (TRUE, NULL);

  char line[2048];
  while (fgets (line, sizeof (line), stdin) != NULL) {
    size_t n = strlen (line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
      line[--n] = '\0';
    }
    if (n == 0) continue;

    if (strcmp (line, "QUIT") == 0) {
      break;
    } else if (strncmp (line, "SET ", 4) == 0) {
      char *sp = strchr (line + 4, ' ');
      if (sp) {
        *sp = '\0';
        SetConfigKV (line + 4, sp + 1);
      }
      /* SET does not print; caller batches SETs then sends APPLY */
    } else if (strncmp (line, "BOOTLOGO ", 9) == 0) {
      if (!LoadBootLogoFromFile (line + 9)) {
        ClearBootLogoBuffer ();
        RecordEvent ("Warning: failed to load boot logo buffer, using black background");
      }
    } else if (strcmp (line, "BOOTLOGO_CLEAR") == 0) {
      ClearBootLogoBuffer ();
    } else if (strcmp (line, "APPLY") == 0 || strcmp (line, "RESET") == 0) {
      if (strcmp (line, "RESET") == 0) {
        RecordEvent ("Menu reset to initial state");
      } else {
        RecordEvent ("Applied simulator configuration");
      }
      ResetAndRedrawMenu ();
      WriteFramebufferToFile ();
      EmitStateJson (TRUE, NULL);
    } else if (strncmp (line, "KEY ", 4) == 0) {
      const char *k = line + 4;
      if (strcmp (gCfg.SceneMode, "fastboot") != 0 &&
          strcmp (gCfg.SceneMode, "license_terms") != 0 &&
          strcmp (gCfg.SceneMode, "fastboot_declined") != 0) {
        RecordEvent ("Keys are only active in Fastboot/Terms scenes");
        EmitStateJson (TRUE, NULL);
        continue;
      }
      if (strcmp (k, "UP") == 0) {
        RecordEvent ("Key: Volume Up (ArrowUp)");
        SimSendKey (SCAN_UP);
      } else if (strcmp (k, "DOWN") == 0) {
        RecordEvent ("Key: Volume Down (ArrowDown)");
        SimSendKey (SCAN_DOWN);
      } else if (strcmp (k, "ENTER") == 0) {
        RecordEvent ("Key: Power (Enter)");
        SimSendKey (SCAN_SUSPEND);
      } else if (strcmp (k, "WAIT10") == 0) {
        gSimTimerMs += 10000ULL;
        RecordEvent ("Advanced simulated clock +10s");
        if (gActiveKeyCallback) {
          gSimKeyPressed = SCAN_NULL;
          gActiveKeyCallback (gActiveKeyEvent, gActiveKeyContext);
        }
      } else {
        EmitStateJson (FALSE, "Unknown key");
        continue;
      }
      WriteFramebufferToFile ();
      EmitStateJson (TRUE, NULL);
    } else if (strncmp (line, "LOG ", 4) == 0) {
      DEBUG ((EFI_D_WARN, "%a\n", line + 4));
      RecordEvent ("Injected log line into bottom 1/3 console");
      WriteFramebufferToFile ();
      EmitStateJson (TRUE, NULL);
    } else {
      EmitStateJson (FALSE, "Unknown command");
    }
  }

  FreeBootLogoBltBuffer ();
  free (gBootLogoMem);
  free (gDisplayMem);
  return 0;
}
