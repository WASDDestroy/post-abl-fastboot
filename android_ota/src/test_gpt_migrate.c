#define _GNU_SOURCE
#include "common.h"
#include "gpt_migrate.h"
#include "pabld_util.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            return 1;                                                             \
        }                                                                         \
    } while (0)

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void put_le64(uint8_t *p, uint64_t v)
{
    put_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    put_le32(p + 4U, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

static int pwrite_all(int fd, const void *buf, size_t len, uint64_t off)
{
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(fd, (const uint8_t *)buf + done, len - done, (off_t)(off + done));
        if (n <= 0) return -1;
        done += (size_t)n;
    }
    return 0;
}

typedef struct {
    uint32_t idx;
    const char *name;
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t attrs;
} part_spec_t;

static int build_synth_disk(const char *path, uint64_t total_secs,
                            const part_spec_t *parts, size_t nparts)
{
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)(total_secs * PABL_SECTOR_SIZE)) != 0) {
        close(fd);
        return -1;
    }

    const uint32_t num_entries = 96U;
    const uint32_t ent_sz = 128U;
    const size_t arr_bytes = num_entries * ent_sz;
    const size_t arr_secs = (arr_bytes + PABL_SECTOR_SIZE - 1U) / PABL_SECTOR_SIZE;
    const size_t arr_alloc = arr_secs * PABL_SECTOR_SIZE;

    uint8_t pmbr[PABL_SECTOR_SIZE];
    memset(pmbr, 0, sizeof(pmbr));
    pmbr[446 + 4] = 0xEE;
    pmbr[510] = 0x55;
    pmbr[511] = 0xAA;

    uint8_t *ents = (uint8_t *)calloc(1, arr_alloc);
    for (size_t i = 0; i < nparts; i++) {
        uint8_t *e = ents + (size_t)parts[i].idx * ent_sz;
        e[0] = (uint8_t)(0x10U + i);
        e[1] = 0x55;
        e[16] = (uint8_t)(0x20U + i);
        put_le64(e + 32U, parts[i].first_lba);
        put_le64(e + 40U, parts[i].last_lba);
        put_le64(e + 48U, parts[i].attrs);
        for (size_t k = 0; k < 36 && parts[i].name[k]; k++) {
            e[56U + k * 2U] = (uint8_t)parts[i].name[k];
        }
    }

    uint32_t pcrc = pabl_crc32_update(0U, ents, arr_bytes);
    uint64_t bak_lba = total_secs - 1ULL;
    uint64_t bak_ent_lba = bak_lba - arr_secs;
    uint64_t last_usable = bak_ent_lba - 1ULL;

    uint8_t pri[PABL_SECTOR_SIZE], bak[PABL_SECTOR_SIZE];
    memset(pri, 0, sizeof(pri));
    memset(bak, 0, sizeof(bak));
    memcpy(pri, "EFI PART", 8);
    put_le32(pri + 8U, 0x00010000U);
    put_le32(pri + 12U, 92U);
    put_le64(pri + 24U, 1ULL);
    put_le64(pri + 32U, bak_lba);
    put_le64(pri + 40U, 6ULL);
    put_le64(pri + 48U, last_usable);
    pri[56U] = 0xDE;
    pri[57U] = 0xAD;
    put_le64(pri + 72U, 2ULL);
    put_le32(pri + 80U, num_entries);
    put_le32(pri + 84U, ent_sz);
    put_le32(pri + 88U, pcrc);
    put_le32(pri + 16U, pabl_crc32_update(0U, pri, 92U));

    memcpy(bak, pri, 92U);
    put_le64(bak + 24U, bak_lba);
    put_le64(bak + 32U, 1ULL);
    put_le64(bak + 72U, bak_ent_lba);
    put_le32(bak + 16U, 0U);
    put_le32(bak + 16U, pabl_crc32_update(0U, bak, 92U));

    int ok = (pwrite_all(fd, pmbr, sizeof(pmbr), 0ULL) == 0 &&
              pwrite_all(fd, pri, sizeof(pri), PABL_SECTOR_SIZE) == 0 &&
              pwrite_all(fd, ents, arr_alloc, 2ULL * PABL_SECTOR_SIZE) == 0 &&
              pwrite_all(fd, ents, arr_alloc, bak_ent_lba * PABL_SECTOR_SIZE) == 0 &&
              pwrite_all(fd, bak, sizeof(bak), bak_lba * PABL_SECTOR_SIZE) == 0);
    free(ents);
    if (!ok) {
        close(fd);
        return -1;
    }
    return fd;
}

int main(void)
{
    char err[256] = {0};
    pabl_gpt_migrate_plan_t plan;
    const char *disk_p = "/tmp/pabl_test_gpt_migrate.bin";
    const char *bak_dir = "/tmp/pabl_test_gpt_migrate_bak";
    const uint64_t secs = 8192ULL;

    /* 1. Legacy 3-hole GPT with ZEROED hole contents (custom ROM / no AVB footer / no stock key)
     *    AND mid-array zero holes at idx 2, 5, 11 -> must migrate cleanly via pure A/B symmetry! */
    const part_spec_t legacy_3hole[] = {
        { 0,  "boot_a",        100,  599, 0x0077000000000000ULL },
        { 1,  "qupfw_a",       600,  619, 0x007f000000000000ULL },
        /* idx 2 HOLE: vbmeta_a = 620..635 (16 sectors), all-zero payload! */
        { 3,  "dtbo_a",        636,  735, 0x007f000000000000ULL },
        { 4,  "cpucp_dtb_a",   736,  751, 0x007f000000000000ULL },
        /* idx 5 HOLE: pvmfw_a = 752..1007 (256 sectors), all-zero payload! */
        { 6,  "soccp_debug_a", 1008, 1039, 0x007f000000000000ULL },
        { 7,  "boot_b",        2000, 2499, 0x1040000000000000ULL },
        { 8,  "qupfw_b",       2500, 2519, 0x1040000000000000ULL },
        { 9,  "vbmeta_b",      2520, 2535, 0x1040000000000000ULL },
        { 10, "dtbo_b",        2536, 2635, 0x1040000000000000ULL },
        { 11, "cpucp_dtb_b",   2636, 2651, 0x1040000000000000ULL },
        /* idx 12 HOLE: pvmfw_b = 2652..2907 (256 sectors), all-zero payload! */
        { 13, "soccp_debug_b", 2908, 2939, 0x1040000000000000ULL },
        { 14, "last_parti",    2940, 8186, 0x0000000000000000ULL },
    };

    int fd = build_synth_disk(disk_p, secs, legacy_3hole, sizeof(legacy_3hole) / sizeof(legacy_3hole[0]));
    CHECK(fd >= 0);

    /* Dry-run check */
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 1, NULL, &plan, err, sizeof(err)) == 0);
    CHECK(plan.layout == PABL_GPT_LAYOUT_LEGACY_HOLE);
    CHECK(plan.has_mid_zero_hole == 1);
    CHECK(plan.has_xbmeta_a == 1 && plan.xb_first_lba == 620ULL && plan.xb_last_lba == 635ULL);
    CHECK(plan.has_qvmfw_pair == 1);
    CHECK(plan.qva_first_lba == 752ULL && plan.qva_last_lba == 1007ULL);
    CHECK(plan.qvb_first_lba == 2652ULL && plan.qvb_last_lba == 2907ULL);

    /* Apply migration + verify backup created + idempotent second call returns 2 */
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 0, bak_dir, &plan, err, sizeof(err)) == 0);
    CHECK(plan.migrated == 1);
    CHECK(access(plan.backup_main_path, R_OK) == 0);
    CHECK(access(plan.backup_bak_path, R_OK) == 0);

    /* Second run must detect already migrated with zero mid-array holes */
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 0, NULL, &plan, err, sizeof(err)) == 2);
    CHECK(plan.layout == PABL_GPT_LAYOUT_RENAMED);
    CHECK(plan.has_mid_zero_hole == 0);
    CHECK(plan.valid_count == 15U);
    close(fd);

    /* 2. Legacy 1-hole device (no pvmfw, compacted entries) -> adds only xbmeta_a */
    const part_spec_t legacy_1hole[] = {
        { 0, "boot_a",     100,  599, 0x0077000000000000ULL },
        { 1, "qupfw_a",    600,  619, 0x007f000000000000ULL },
        /* vbmeta_a hole: 620..651 (32 sectors) */
        { 2, "dtbo_a",     652,  751, 0x007f000000000000ULL },
        { 3, "boot_b",     2000, 2499, 0x1040000000000000ULL },
        { 4, "qupfw_b",    2500, 2519, 0x1040000000000000ULL },
        { 5, "vbmeta_b",   2520, 2551, 0x1040000000000000ULL },
        { 6, "dtbo_b",     2552, 2651, 0x1040000000000000ULL },
        { 7, "last_parti", 2652, 8186, 0x0000000000000000ULL },
    };
    fd = build_synth_disk(disk_p, secs, legacy_1hole, sizeof(legacy_1hole) / sizeof(legacy_1hole[0]));
    CHECK(fd >= 0);
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 0, NULL, &plan, err, sizeof(err)) == 0);
    CHECK(plan.has_xbmeta_a == 1 && plan.xb_first_lba == 620ULL && plan.xb_last_lba == 651ULL);
    CHECK(plan.has_qvmfw_pair == 0);
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 1, NULL, &plan, err, sizeof(err)) == 2);
    CHECK(plan.valid_count == 9U);
    close(fd);

    /* 3. Stock GPT (vbmeta_a present) -> returns 1 (no-op) */
    const part_spec_t stock_gpt[] = {
        { 0, "boot_a",     100,  599, 0x0077000000000000ULL },
        { 1, "vbmeta_a",   600,  615, 0x007f000000000000ULL },
        { 2, "boot_b",     2000, 2499, 0x1040000000000000ULL },
        { 3, "vbmeta_b",   2500, 2515, 0x1040000000000000ULL },
    };
    fd = build_synth_disk(disk_p, secs, stock_gpt, sizeof(stock_gpt) / sizeof(stock_gpt[0]));
    CHECK(fd >= 0);
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 0, NULL, &plan, err, sizeof(err)) == 1);
    CHECK(plan.layout == PABL_GPT_LAYOUT_STOCK);
    close(fd);

    /* 4. Ambiguous two symmetric pairs without payload signature -> fail-safe reject;
     *    adding ANDROID! magic to one pair disambiguates cleanly! */
    const part_spec_t ambig_gpt[] = {
        { 0,  "boot_a",      100,  599, 0x0077000000000000ULL },
        { 1,  "qupfw_a",     600,  619, 0x007f000000000000ULL },
        /* vbmeta_a hole: 620..635 */
        { 2,  "dtbo_a",      636,  735, 0x007f000000000000ULL },
        /* pair 1a: 736..863 */
        { 3,  "mid_a",       864,  899, 0x007f000000000000ULL },
        /* pair 2a: 900..1155 */
        { 4,  "end_a",       1156, 1199, 0x007f000000000000ULL },
        { 5,  "boot_b",      2000, 2499, 0x1040000000000000ULL },
        { 6,  "qupfw_b",     2500, 2519, 0x1040000000000000ULL },
        { 7,  "vbmeta_b",    2520, 2535, 0x1040000000000000ULL },
        { 8,  "dtbo_b",      2536, 2635, 0x1040000000000000ULL },
        /* pair 1b: 2636..2763 */
        { 9,  "mid_b",       2764, 2799, 0x1040000000000000ULL },
        /* pair 2b: 2800..3055 */
        { 10, "end_b",       3056, 3099, 0x1040000000000000ULL },
    };
    fd = build_synth_disk(disk_p, secs, ambig_gpt, sizeof(ambig_gpt) / sizeof(ambig_gpt[0]));
    CHECK(fd >= 0);
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 1, NULL, &plan, err, sizeof(err)) < 0);
    /* Write ANDROID! magic into pair 2a (LBA 900) -> disambiguates cleanly */
    CHECK(pwrite_all(fd, "ANDROID!", 8, 900ULL * PABL_SECTOR_SIZE) == 0);
    CHECK(pabl_migrate_gpt_fd(fd, disk_p, 1, NULL, &plan, err, sizeof(err)) == 0);
    CHECK(plan.has_qvmfw_pair == 1 && plan.qva_first_lba == 900ULL && plan.qvb_first_lba == 2800ULL);
    close(fd);

    unlink(disk_p);
    printf("test_gpt_migrate: ALL PASSED\n");
    return 0;
}
