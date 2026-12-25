#ifndef PABL_OTA_COMMON_H
#define PABL_OTA_COMMON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PABL_BOOT_RESERVED_SIZE     0x00800000ULL
#define PABL_BOOT_META_OFFSET       0x007FF000ULL
#define PABL_BOOT_PAYLOAD_OFFSET    0x00800000ULL
#define PABL_BOOT_PAGE_SIZE         4096ULL

#define PABL_TRAILING_BOOT_MAGIC    0x54424150U /* 'PABT' */
#define PABL_TRAILING_BOOT_VERSION  1U

#define PABL_TB_FLAG_AVB_STRIPPED   0x00000001U
#define PABL_TB_FLAG_ZERO_TRIMMED   0x00000002U
#define PABL_TB_FLAG_AVB_COMPACTED  0x00000004U
#define PABL_TB_FLAG_LOSSLESS_AVB   0x00000008U

#define AVB_FOOTER_SIZE             64ULL
#define AVB_FOOTER_MAGIC            "AVBf"
#define AVB_VBMETA_MAGIC            "AVB0"
#define AVB_GKI_MAX_EXTRA_SIZE      0x10000ULL
#define PABL_TB_MAX_VBMETA_SIZE     0x00100000ULL

#define PABL_SECTOR_SIZE            4096ULL

#define PABL_RUN_DIR                "/dev/pabl_ota"
#define PABL_SOCK_PATH              "/dev/pabl_ota/pabld.sock"
#define PABL_SHIM_PATH              "/dev/pabl_ota/pabl_ue_shim"
#define PABL_LIB64_LAYER_DIR        "/dev/pabl_ota/lib64_layer"
#define PABL_LIB64_HOOK_FILE        "/dev/pabl_ota/lib64_layer/libpabl_ue_hook.so"
#define PABL_SYS_UE_PATH            "/system/bin/update_engine"
#define PABL_LOOPS_STATE_PATH       "/dev/pabl_ota/loops.state"
#define PABL_PID_PATH               "/dev/pabl_ota/pabld.pid"
#define PABL_ARCH_VER_PATH          "/dev/pabl_ota/arch_ver"
#define PABL_UE_PREF_BOOT_ID_PATH   "/data/misc/update_engine/prefs/update-completed-on-boot-id"
#define PABL_KERNEL_BOOT_ID_PATH    "/proc/sys/kernel/random/boot_id"
#define PABL_SRC_BOOT_META_PATH     "/data/adb/pabl_ota/work/src_boot.meta"
#define PABL_HOOK_SO_PATH           "/system/lib64/libpabl_ue_hook.so"

#define PABL_DATA_DIR               "/data/adb/pabl_ota"
#define PABL_CONFIG_PATH            "/data/adb/pabl_ota/config.conf"
#define PABL_PINNED_DIR             "/data/adb/pabl_ota/pinned"
#define PABL_STOCK_DIR              "/data/adb/pabl_ota/stock"
#define PABL_WORK_DIR               "/data/adb/pabl_ota/work"
#define PABL_STAGE_TMP_PATH         "/data/adb/pabl_ota/work/pabl_stage.img.tmp"
#define PABL_STAGE_IMG_PATH         "/data/adb/pabl_ota/work/pabl_stage.img"
#define PABL_IMPORT_STAGE_TMP_PATH  "/data/adb/pabl_ota/work/import_stage.img.tmp"
#define PABL_IMPORT_STAGE_IMG_PATH  "/data/adb/pabl_ota/work/import_stage.img"
#define PABL_IMPORT_MAX_SIZE        (128ULL * 1024ULL * 1024ULL)
#define PABL_PLUGIN_STAGE_TMP_PATH  "/data/adb/pabl_ota/work/plugin_stage.zip.tmp"
#define PABL_PLUGIN_STAGE_ZIP_PATH  "/data/adb/pabl_ota/work/plugin_stage.zip"
#define PABL_PLUGIN_ZIP_MAX_SIZE    (32ULL * 1024ULL * 1024ULL)
#define PABL_PLUGIN_ZIP_MAX_UNCOMP  (48ULL * 1024ULL * 1024ULL)
#define PABL_PLUGIN_ZIP_MAX_ENTRIES 256U
#define PABL_PLUGIN_PROP_FILENAME   "pabl-fb-ota-plugin.prop"
#define PABL_PLUGIN_CUSTOMIZE_SH    "customize.sh"
#define PABL_PLUGIN_CUSTOMIZE_DEF_TIMEOUT_SEC 90
#define PABL_PLUGIN_CUSTOMIZE_MAX_TIMEOUT_SEC 120
#define PABL_LOGS_DIR               "/data/adb/pabl_ota/logs"
#define PABL_LOG_FILE               "/data/adb/pabl_ota/logs/pabld.log"
#define PABL_KSUD_LOG_FILE          "/data/adb/pabl_ota/logs/ksud_patch.log"
#define PABL_KSUD_TMP_DIR           "/data/adb/pabl_ota/work/ksud_tmp"
#define PABL_KSUD_RESTORE_LOG_FILE  "/data/adb/pabl_ota/logs/ksud_restore.log"
#define PABL_KSUD_RESTORE_TMP_DIR   "/data/adb/pabl_ota/work/ksud_restore_tmp"
#define PABL_LAST_MIG_FILE          "/data/adb/pabl_ota/last_migration.txt"
#define PABL_LAST_ERR_FILE          "/data/adb/pabl_ota/last_error.txt"
#define PABL_DEFAULT_MODULE_PROP    "/data/adb/modules/pabl_ota_bridge/module.prop"

#define PABL_MOD_DIR_DEFAULT        "/data/adb/modules/pabl_ota_bridge"
#define PABL_MOD_PLUGINS_SUBDIR     "plugins"
#define PABL_USER_PLUGINS_DIR       "/data/adb/pabl_ota/plugins"
#define PABL_PLUGIN_OVERRIDES_DIR   "/data/adb/pabl_ota/plugin_overrides"
#define PABL_PLUGIN_DATA_DIR        "/data/adb/pabl_ota/plugin_data"
#define PABL_PLUGIN_LOGS_DIR        "/data/adb/pabl_ota/logs/plugins"
#define PABL_PLUGIN_STATE_DIR       "/dev/pabl_ota/plugin_state"

#define PABL_PLUGIN_API_VERSION       1U
#define PABL_MAX_PLUGINS              32U
#define PABL_MAX_PLUGIN_SHADOWS       16U
#define PABL_MAX_PLUGIN_MANAGED_PARTS 8U
#define PABL_MAX_PLUGIN_META          16U
#define PABL_PLUGIN_LOG_MAX_BYTES     (512U * 1024U)
#define PABL_PLUGIN_CTL_MAX_LINE      1024U
#define PABL_PLUGIN_CTL_MAX_MSGS      128U
#define PABL_PRE_OTA_BUDGET_MS        120000
#define PABL_MIGRATE_PLUGIN_BUDGET_MS 150000
#define PABL_SHADOW_PREP_BUDGET_MS    60000
#define PABL_ROLLBACK_BUDGET_MS       12000
#define PABL_SHUTDOWN_BUDGET_MS       2000

#define PABL_PLUGIN_SCHEMA_MAX_BYTES  (64U * 1024U)
#define PABL_PLUGIN_WEBUI_MAX_BYTES   (256U * 1024U)
#define PABL_PLUGIN_MAX_SETTINGS      64U
#define PABL_NOTIFY_MAX_PER_EVENT     4U
#define PABL_NOTIFY_TIMEOUT_MS        3000
#define PABL_NOTIFY_DEFAULT_UID       2000U

#define PABL_CFG_MISC_OFFSET        0x1000ULL
#define PABL_CFG_MISC_BLOCK_SIZE    4096ULL
#define PABL_CFG_MISC_MAGIC         0x4C424150U /* 'PABL' */
#define PABL_CFG_MISC_VERSION       1U
#define PABL_PRIMARY_BOOT_FASTBOOT  0U
#define PABL_PRIMARY_BOOT_ESP       1U
#define PABL_PRIMARY_BOOT_ANDROID   2U
#define PABL_ONESHOT_NONE           0U
#define PABL_ONESHOT_FASTBOOT_MENU  1U
#define PABL_CFG_STATE_CORRUPT      -1
#define PABL_CFG_STATE_EMPTY        0
#define PABL_CFG_STATE_VALID        1

#define PABL_UPD_MISC_OFFSET        0x2000ULL
#define PABL_UPD_MISC_BLOCK_SIZE    4096ULL
#define PABL_UPD_MISC_MAGIC         0x55424150U /* 'PABU' */
#define PABL_UPD_MISC_VERSION       1U
#define PABL_UPD_FLAG_ENABLED       0x0001U
#define PABL_UPD_FLAG_MODULE_UPD    0x0002U
#define PABL_DEFAULT_UPDATE_JSON_URL \
    "https://raw.githubusercontent.com/WASDDestroy/post-abl-fastboot/main/update.json"

#define PABL_HINT_STATE_CORRUPT     -1
#define PABL_HINT_STATE_EMPTY       0
#define PABL_HINT_STATE_VALID       1

#define PABL_RTC_MISC_OFFSET        0x2100ULL
#define PABL_RTC_MISC_MAGIC         0x52424150U /* 'PABR' */
#define PABL_RTC_MISC_VERSION       1U
#define PABL_RTC_FLAG_VALID         0x0001U
#define PABL_RTC_STATE_CORRUPT      -1
#define PABL_RTC_STATE_EMPTY        0
#define PABL_RTC_STATE_VALID        1
#define PABL_RTC_MIN_UTC_SEC        1700000000LL
#define PABL_RTC_MIN_TZ_OFFSET_SEC  (-43200)
#define PABL_RTC_MAX_TZ_OFFSET_SEC  50400

#define PABL_VER_MISC_OFFSET        0x2200ULL
#define PABL_VER_MISC_MAGIC         0x56424150U /* 'PABV' */
#define PABL_VER_MISC_VERSION       1U
#define PABL_VER_FLAG_VALID         0x0001U
#define PABL_VER_FLAG_RECOVERY      0x0002U
#define PABL_VER_SLOT_NONE          0xFFU
#define PABL_VER_STATE_CORRUPT      -1
#define PABL_VER_STATE_EMPTY        0
#define PABL_VER_STATE_VALID        1

#define PABL_BYNAME_DIR_A           "/dev/block/by-name"
#define PABL_BYNAME_DIR_B           "/dev/block/platform/soc/1d84000.ufshc/by-name"

#define SELINUX_CTX_BOOT_BLK        "u:object_r:boot_block_device:s0"
#define SELINUX_CTX_RECOVERY_BLK    "u:object_r:recovery_block_device:s0"
#define SELINUX_CTX_VENDOR_AB_BLK   "u:object_r:vendor_custom_ab_block_device:s0"
#define SELINUX_CTX_XBL_BLK         "u:object_r:vendor_xbl_block_device:s0"
#define SELINUX_CTX_LNK             "u:object_r:block_device:s0"
#define SELINUX_CTX_UE_EXEC         "u:object_r:update_engine_exec:s0"
#define SELINUX_CTX_SYS_LIB         "u:object_r:system_lib_file:s0"
#define SELINUX_CTX_LOOP_BACKING    "u:object_r:media_rw_data_file:s0"

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;
    uint64_t payload_offset;
    uint64_t payload_size;
    uint32_t header_version;
    uint32_t flags;
    uint32_t payload_crc32;
    uint64_t orig_image_size;
    uint64_t orig_vbmeta_offset;
    uint64_t orig_partition_size;
    uint32_t meta_crc32;
} pabl_trailing_boot_meta_t;

#ifndef __cplusplus
_Static_assert(sizeof(pabl_trailing_boot_meta_t) == 64, "pabl_trailing_boot_meta_t must be 64 bytes");
#endif

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint8_t  primary_boot_esp;
    uint8_t  one_shot_action;
    uint8_t  disable_screen_log;
    uint8_t  record_early_klog;
    uint8_t  reserved[18];
    uint32_t crc32;
} pabl_misc_cfg_t;

#ifndef __cplusplus
_Static_assert(sizeof(pabl_misc_cfg_t) == 32, "pabl_misc_cfg_t must be 32 bytes");
_Static_assert(offsetof(pabl_misc_cfg_t, crc32) == 28, "pabl_misc_cfg_t crc32 offset must be 28");
#endif

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t struct_version;
    uint16_t flags;
    uint32_t latest_pabl_ver_code;
    uint32_t dismissed_ver_code;
    uint32_t latest_mod_ver_code;
    uint32_t checked_unix_time;
    char     latest_pabl_ver_name[32];
    char     latest_mod_ver_name[32];
    uint8_t  reserved[36];
    uint32_t crc32;
} pabl_update_hint_t;

#ifndef __cplusplus
_Static_assert(sizeof(pabl_update_hint_t) == 128, "pabl_update_hint_t must be 128 bytes");
_Static_assert(offsetof(pabl_update_hint_t, crc32) == 124, "pabl_update_hint_t crc32 offset must be 124");
#endif

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t struct_version;
    uint16_t flags;
    uint32_t anchor_rtc_raw;
    int32_t  tz_offset_sec;
    int64_t  anchor_utc_sec;
    uint8_t  reserved[36];
    uint32_t crc32;
} pabl_rtc_anchor_t;

#ifndef __cplusplus
_Static_assert(sizeof(pabl_rtc_anchor_t) == 64, "pabl_rtc_anchor_t must be 64 bytes");
_Static_assert(offsetof(pabl_rtc_anchor_t, crc32) == 60, "pabl_rtc_anchor_t crc32 offset must be 60");
#endif

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t struct_version;
    uint16_t flags;
    uint32_t ver_code;
    uint8_t  boot_slot;
    uint8_t  reserved0[3];
    char     ver_name[32];
    uint8_t  reserved[12];
    uint32_t crc32;
} pabl_boot_ver_stamp_t;

#ifndef __cplusplus
_Static_assert(sizeof(pabl_boot_ver_stamp_t) == 64, "pabl_boot_ver_stamp_t must be 64 bytes");
_Static_assert(offsetof(pabl_boot_ver_stamp_t, crc32) == 60, "pabl_boot_ver_stamp_t crc32 offset must be 60");
#endif

typedef struct {
    char     name[36];
    uint64_t first_lba;
    uint64_t num_lbas;
    char     selinux_ctx[96];
    int      slot_hint; /* -1 = global, 0 = _a, 1 = _b */
} pabl_gpt_hole_def_t;

#define PABL_MAX_GPT_HOLES 8

/* crypto_util.c */
uint32_t pabl_crc32_update(uint32_t prev_crc, const void *data, size_t len);

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t  data[64];
    size_t   datalen;
} pabl_sha256_ctx_t;

void pabl_sha256_init(pabl_sha256_ctx_t *ctx);
void pabl_sha256_update(pabl_sha256_ctx_t *ctx, const void *data, size_t len);
void pabl_sha256_final(pabl_sha256_ctx_t *ctx, uint8_t hash[32]);
void pabl_sha256_hex(const uint8_t hash[32], char out_hex[65]);
int  pabl_sha256_fd(int fd, uint64_t offset, uint64_t len, uint8_t hash[32]);

typedef struct {
    uint64_t state[8];
    uint64_t bitlen_lo;
    uint64_t bitlen_hi;
    uint8_t  data[128];
    size_t   datalen;
} pabl_sha512_ctx_t;

void pabl_sha512_init(pabl_sha512_ctx_t *ctx);
void pabl_sha512_update(pabl_sha512_ctx_t *ctx, const void *data, size_t len);
void pabl_sha512_final(pabl_sha512_ctx_t *ctx, uint8_t hash[64]);
void pabl_sha512_hex(const uint8_t hash[64], char out_hex[129]);

/* trailing_boot_host.c */
typedef struct {
    uint64_t pure_payload_end;
    uint32_t header_version;
    int      has_avb_footer;
    uint64_t orig_image_size;
    uint64_t orig_vbmeta_offset;
    uint64_t vbmeta_size;
    uint64_t partition_size;
    int      has_pubkey;
    uint8_t  pubkey_sha256[32];
} pabl_boot_avb_info_t;

int pabl_parse_front_boot(const uint8_t *buf, size_t size, uint64_t *out_pure_end,
                          uint32_t *out_hdr_ver, char *err, size_t err_sz);
int pabl_inspect_stock_boot_fd(int fd, pabl_boot_avb_info_t *info, char *err, size_t err_sz);
int pabl_inspect_phys_boot_fd(int fd, pabl_trailing_boot_meta_t *out_meta,
                              uint64_t *out_front_end, int *out_has_pk,
                              uint8_t out_pk_sha256[32], char *err, size_t err_sz);
int pabl_read_phys_boot_meta_fast(int phys_fd, pabl_trailing_boot_meta_t *out_meta,
                                  uint8_t out_fp_sha256[32], char *err, size_t err_sz);
int pabl_reconstruct_stock_boot_fd(int phys_fd, int out_fd, uint8_t out_sha256[32],
                                   char *err, size_t err_sz);
int pabl_pack_lossless_trailing_boot(const uint8_t *front_buf, size_t front_len,
                                     int stock_fd, int target_fd,
                                     const uint8_t *expected_pk_sha256,
                                     uint8_t out_reconstructed_sha256[32],
                                     char *err, size_t err_sz);
int pabl_validate_front_pabl_buf(const uint8_t *buf, size_t size, uint64_t *out_pure_end,
                                 uint32_t *out_hdr_ver, char *err, size_t err_sz);
int pabl_slot_hosts_pabl_fb_fd(int fd, uint64_t *out_front_end, int *out_had_trailing,
                               pabl_trailing_boot_meta_t *out_meta, char *err, size_t err_sz);
int pabl_flash_front_pabl_fd(int fd, const uint8_t *img_buf, size_t img_size, uint64_t pure_end,
                             int *out_trailing_preserved, uint64_t *out_trailing_size,
                             char *err, size_t err_sz);

/* misc_hint.c */
const char *pabl_primary_boot_name(uint8_t target);
int pabl_read_misc_cfg_fd(int fd, pabl_misc_cfg_t *out_cfg, int *out_state,
                          char *err, size_t err_sz);
int pabl_arm_oneshot_pabl_fd(int fd, pabl_misc_cfg_t *out_cfg,
                             char *err, size_t err_sz);
int pabl_prop_requests_pabl_reboot(const char *prop_name, const char *prop_val);
int pabl_extract_kmsg_powerctl(const char *kmsg_record, char *out_val, size_t out_sz);
int pabl_powerctl_is_shutdown_cmd(const char *val);

int pabl_validate_ver_name(const char *s, int allow_empty);
void pabl_sanitize_ver_name(char *s, size_t sz);
int pabl_read_update_hint_fd(int fd, pabl_update_hint_t *out_hint, int *out_state,
                             char *err, size_t err_sz);
int pabl_write_update_hint_fd(int fd, const pabl_update_hint_t *hint_in,
                              char *err, size_t err_sz);
int pabl_clear_update_hint_fd(int fd, char *err, size_t err_sz);

int pabl_read_rtc_anchor_fd(int fd, pabl_rtc_anchor_t *out_anchor, int *out_state,
                            char *err, size_t err_sz);
int pabl_write_rtc_anchor_fd(int fd, const pabl_rtc_anchor_t *anchor_in,
                             char *err, size_t err_sz);
int pabl_clear_rtc_anchor_fd(int fd, char *err, size_t err_sz);

int pabl_read_boot_ver_stamp_fd(int fd, pabl_boot_ver_stamp_t *out_stamp, int *out_state,
                                char *err, size_t err_sz);
int pabl_write_boot_ver_stamp_fd(int fd, const pabl_boot_ver_stamp_t *stamp_in,
                                 char *err, size_t err_sz);

/* lun4_gpt.c */
int pabl_extract_sd_parent_name(const char *part_base, char *out_disk, size_t out_sz);
size_t pabl_builtin_gpt_holes_for_device(const char *device_key,
                                         pabl_gpt_hole_def_t *out,
                                         size_t max_out);
int pabl_parse_gpt_holes_spec(const char *spec,
                              pabl_gpt_hole_def_t *out,
                              size_t max_out,
                              size_t *out_count,
                              char *err,
                              size_t err_sz);
int pabl_validate_lun4_gpt_holes_fd(int fd, const char *dev_path,
                                    const pabl_gpt_hole_def_t *holes, size_t hole_count,
                                    uint64_t *out_disk_sz, char *err, size_t err_sz);
int pabl_validate_lun4_gpt_fd(int fd, const char *dev_path, uint64_t *out_disk_sz,
                              char *err, size_t err_sz);

#ifdef __cplusplus
}
#endif

#endif /* PABL_OTA_COMMON_H */
