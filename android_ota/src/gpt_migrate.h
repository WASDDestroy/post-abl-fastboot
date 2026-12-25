#ifndef PABL_GPT_MIGRATE_H
#define PABL_GPT_MIGRATE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PABL_GPT_LAYOUT_UNKNOWN = 0,
    PABL_GPT_LAYOUT_STOCK,       /* vbmeta_a present */
    PABL_GPT_LAYOUT_RENAMED,     /* xbmeta_a present, no vbmeta_a/pvmfw_a/pvmfw_b, contiguous */
    PABL_GPT_LAYOUT_LEGACY_HOLE, /* vbmeta_a and xbmeta_a both absent, vbmeta_b present */
} pabl_gpt_layout_t;

typedef struct {
    pabl_gpt_layout_t layout;
    uint32_t          sector_size;
    uint64_t          disk_sectors;
    uint32_t          num_entries;
    uint32_t          entry_size;
    uint32_t          valid_count;
    int               has_mid_zero_hole;
    int               migrated;
    int               has_xbmeta_a;
    uint64_t          xb_first_lba;
    uint64_t          xb_last_lba;
    int               has_qvmfw_pair;
    uint64_t          qva_first_lba;
    uint64_t          qva_last_lba;
    uint64_t          qvb_first_lba;
    uint64_t          qvb_last_lba;
    char              backup_main_path[512];
    char              backup_bak_path[512];
} pabl_gpt_migrate_plan_t;

/* Core fd-based migrator (works on both regular test images and whole-disk LUN4 block devs).
 * Returns:
 *   0  -> migration succeeded (or dry-run plan ready)
 *   1  -> stock GPT detected (no migration applicable)
 *   2  -> already migrated to zero-hole renamed layout
 *  -1  -> error / fail-safe refusal (err filled)
 */
int pabl_migrate_gpt_fd(int fd,
                        const char *disk_label,
                        int dry_run,
                        const char *backup_dir,
                        pabl_gpt_migrate_plan_t *out_plan,
                        char *err,
                        size_t err_sz);

/* Quick runtime detection via /dev/block/by-name symlinks. */
pabl_gpt_layout_t pabld_detect_runtime_gpt_layout(void);

/* CLI entrypoint: `pabld migrate-gpt [--dry-run|--apply] [--disk <path>] [--backup-dir <dir>] [--json]` */
int pabld_cmd_migrate_gpt(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* PABL_GPT_MIGRATE_H */
