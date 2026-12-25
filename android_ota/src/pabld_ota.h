#ifndef PABL_PABLD_OTA_H
#define PABL_PABLD_OTA_H

#include "common.h"

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_SHADOW_LOOPS   32
#define MAX_SHADOW_ALIASES 8
#define MAX_SYMLINK_ENTS   256

typedef struct {
    char    byname_name[64]; /* e.g. "boot_b", "abl_b" */
    int     loop_nr;
    char    loop_dev[64];
    char    backing_path[PATH_MAX];
    char    selinux_ctx[96];
} shadow_loop_t;

typedef struct {
    char byname_name[64]; /* e.g. "vbmeta_a", "pvmfw_a", "pvmfw_b" */
    char source_part[64]; /* e.g. "xbmeta_a", "qvmfw_a", "qvmfw_b" */
    char real_dev[PATH_MAX];
    char selinux_ctx[96];
} shadow_alias_t;

typedef struct {
    char name[128];
    char target[PATH_MAX];
} symlink_ent_t;

/* Source boot cache & byname symlink helpers (exposed for unit tests & PREPARE_NS) */
int    pabld_read_src_boot_meta_at(const char *meta_path,
                                   char *out_slot, size_t slot_sz,
                                   char *out_fp_hex, size_t fp_sz,
                                   uint64_t *out_orig_part_sz, uint32_t *out_payload_crc,
                                   uint64_t *out_cache_size, uint64_t *out_cache_ino,
                                   long long *out_mtime_sec, long long *out_mtime_nsec,
                                   char *out_stock_sha, size_t sha_sz);
size_t pabld_snapshot_byname_symlinks(const char *dir_path, symlink_ent_t *ents, size_t max_ents);
int    pabld_inject_ns_mount(const char *dir_path, const symlink_ent_t *ents, size_t ent_cnt);

/* Thread-safe OTA state & shadow device lifecycle */
int    pabld_ota_init_on_daemon_start(int active_slot);
int    pabld_ota_get_active_slot(void);
void   pabld_ota_set_active_slot(int slot);
size_t pabld_ota_get_loop_count(void);
void   pabld_ota_get_shadow_status(int *out_holes_ready, size_t *out_loop_count,
                                   char *out_lun4, size_t lun4_sz);
int    pabld_ota_check_busy(char *reason, size_t reason_sz);
void   pabld_ota_shutdown_cleanup(void);

/* OTA daemon protocol handlers */
int pabld_handle_pre_ota(int target_slot, char *err, size_t err_sz);
int pabld_handle_migrate(int target_slot, char *err, size_t err_sz);
int pabld_handle_reload(size_t *out_loops, int *out_reinject_needed, char *err, size_t err_sz);

/* NO_AVB standard AOSP libavb VBH sync & CLI */
int pabld_sync_noavb_vbh(const char *misc_override, const char *part_dir,
                         const char *stock_root, int slot_mode, int force_write,
                         char *err, size_t err_sz);
int pabld_cmd_capture_vbh(int argc, char **argv);
int pabld_cmd_compute_vbh(int argc, char **argv);
int pabld_cmd_sync_vbh(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* PABL_PABLD_OTA_H */
