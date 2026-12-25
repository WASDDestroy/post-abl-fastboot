#define _GNU_SOURCE
#include "gpt_migrate.h"
#include "common.h"
#include "pabld_util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define GPT_HDR_SIZE         92U
#define GPT_ENTRY_SIZE       128U
#define GPT_MAX_ENTRIES      128U
#define GPT_MAX_GAPS         64U
#define GPT_MIN_PVMFW_BYTES  (64ULL * 1024ULL)

/* Standard Qualcomm LUN4 raw little-endian partition TypeGUIDs */
static const uint8_t INACTIVE_TYPE_GUID[16] = {
    0xd4, 0x6c, 0x03, 0x77, 0xd5, 0x03, 0xbb, 0x42,
    0x8e, 0xd1, 0x37, 0xe5, 0xa8, 0x8b, 0xaa, 0x34
};
static const uint8_t PVMFW_A_TYPE_GUID[16] = {
    0x94, 0x5b, 0x6e, 0xf2, 0xec, 0x3e, 0x9e, 0x48,
    0xbd, 0xda, 0x0f, 0xfe, 0x33, 0xab, 0x82, 0xa8
};
static const uint8_t PVMFW_B_TYPE_GUID[16] = {
    0xc2, 0x54, 0x55, 0x6e, 0xf7, 0xea, 0x75, 0x4e,
    0xbf, 0x14, 0xba, 0x2e, 0x3c, 0xc1, 0x3d, 0x3c
};

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd_le64(const uint8_t *p)
{
    return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4U) << 32);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void wr_le64(uint8_t *p, uint64_t v)
{
    wr_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr_le32(p + 4U, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

static int pread_all_off(int fd, void *buf, size_t len, uint64_t off)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = ENODATA;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int pwrite_all_off(int fd, const void *buf, size_t len, uint64_t off)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int is_entry_empty(const uint8_t *ent)
{
    for (size_t i = 0; i < 16U; i++) {
        if (ent[i] != 0U) return 0;
    }
    return 1;
}

static void entry_name_to_ascii(const uint8_t *ent, char *out, size_t out_sz)
{
    size_t pos = 0;
    for (size_t i = 0; i < 36U && pos + 1U < out_sz; i++) {
        uint16_t ch = (uint16_t)ent[56U + i * 2U] |
                      ((uint16_t)ent[56U + i * 2U + 1U] << 8);
        if (ch == 0U) break;
        out[pos++] = (ch < 0x80U) ? (char)ch : '?';
    }
    out[pos] = '\0';
}

static void set_entry_ascii_name(uint8_t *ent, const char *name)
{
    memset(ent + 56U, 0, 72U);
    for (size_t i = 0; i < 36U && name[i] != '\0'; i++) {
        ent[56U + i * 2U] = (uint8_t)name[i];
        ent[56U + i * 2U + 1U] = 0U;
    }
}

static int ends_with_slot(const char *name, char slot_ch)
{
    size_t len = strlen(name);
    return (len >= 3U && name[len - 2U] == '_' && name[len - 1U] == slot_ch);
}

static int names_are_ab_mirror(const char *na, const char *nb)
{
    size_t la = strlen(na);
    size_t lb = strlen(nb);
    if (la != lb || la < 3U) return 0;
    if (!ends_with_slot(na, 'a') || !ends_with_slot(nb, 'b')) return 0;
    return (memcmp(na, nb, la - 2U) == 0);
}

static void swap_b_to_a(const char *src, char *dst, size_t dst_sz)
{
    snprintf(dst, dst_sz, "%s", src);
    size_t len = strlen(dst);
    if (len >= 3U && dst[len - 2U] == '_' && dst[len - 1U] == 'b') {
        dst[len - 1U] = 'a';
    }
}

static void derive_unique_guid(const uint8_t disk_guid[16], const char *name,
                               uint64_t first_lba, uint8_t out_guid[16])
{
    pabl_sha256_ctx_t ctx;
    uint8_t hash[32];
    uint8_t lba_le[8];
    wr_le64(lba_le, first_lba);
    pabl_sha256_init(&ctx);
    pabl_sha256_update(&ctx, "PABL-GPT-MIGRATE-V1", 19U);
    pabl_sha256_update(&ctx, disk_guid, 16U);
    pabl_sha256_update(&ctx, lba_le, sizeof(lba_le));
    pabl_sha256_update(&ctx, name, strlen(name));
    pabl_sha256_final(&ctx, hash);
    memcpy(out_guid, hash, 16U);
    out_guid[7] = (uint8_t)((out_guid[7] & 0x0FU) | 0x40U);
    out_guid[8] = (uint8_t)((out_guid[8] & 0x3FU) | 0x80U);
}

static int verify_hdr_crc(const uint8_t *hdr, uint32_t hdr_sz)
{
    if (hdr_sz < GPT_HDR_SIZE || hdr_sz > PABL_SECTOR_SIZE) return 0;
    uint8_t copy[PABL_SECTOR_SIZE];
    memcpy(copy, hdr, hdr_sz);
    uint32_t stored = rd_le32(copy + 16U);
    wr_le32(copy + 16U, 0U);
    uint32_t calc = pabl_crc32_update(0U, copy, hdr_sz);
    return (calc == stored);
}

static void recompute_hdr_crcs(uint8_t *hdr, uint32_t hdr_sz,
                               const uint8_t *entries, size_t entries_bytes)
{
    uint32_t pcrc = pabl_crc32_update(0U, entries, entries_bytes);
    wr_le32(hdr + 88U, pcrc);
    wr_le32(hdr + 16U, 0U);
    uint32_t hcrc = pabl_crc32_update(0U, hdr, hdr_sz);
    wr_le32(hdr + 16U, hcrc);
}

typedef struct {
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t sectors;
    char     prev_name[40];
    char     next_name[40];
} gap_info_t;

static int gap_looks_like_pvmfw(int fd, uint32_t sec_sz, const gap_info_t *g)
{
    uint8_t head[8];
    if (pread_all_off(fd, head, sizeof(head), g->first_lba * (uint64_t)sec_sz) == 0 &&
        memcmp(head, "ANDROID!", 8) == 0) {
        return 1;
    }
    uint64_t tail_end = (g->last_lba + 1ULL) * (uint64_t)sec_sz;
    if (tail_end >= 64ULL) {
        uint8_t ftr[4];
        if (pread_all_off(fd, ftr, sizeof(ftr), tail_end - 64ULL) == 0 &&
            memcmp(ftr, "AVBf", 4) == 0) {
            return 1;
        }
    }
    return 0;
}

static int write_backup_blob(const char *path, const uint8_t *data, size_t len,
                             char *err, size_t err_sz)
{
    int bfd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (bfd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "create backup %s failed: %s", path, strerror(errno));
        return -1;
    }
    if (pwrite_all_off(bfd, data, len, 0ULL) != 0 || fsync(bfd) != 0) {
        int e = errno;
        close(bfd);
        if (err && err_sz) snprintf(err, err_sz, "write backup %s failed: %s", path, strerror(e));
        return -1;
    }
    close(bfd);
    return 0;
}

int pabl_migrate_gpt_fd(int fd,
                        const char *disk_label,
                        int dry_run,
                        const char *backup_dir,
                        pabl_gpt_migrate_plan_t *out_plan,
                        char *err,
                        size_t err_sz)
{
    const char *label = (disk_label && disk_label[0]) ? disk_label : "<disk>";
    if (err && err_sz) err[0] = '\0';
    if (out_plan) memset(out_plan, 0, sizeof(*out_plan));

    uint64_t disk_sz = 0;
    if (pabld_get_fd_byte_size(fd, &disk_sz) != 0 || disk_sz < 6ULL * PABL_SECTOR_SIZE) {
        if (err && err_sz) snprintf(err, err_sz, "disk %s invalid or too small", label);
        return -1;
    }

    uint32_t sec_sz = 0;
    uint8_t probe[PABL_SECTOR_SIZE * 2U];
    if (pread_all_off(fd, probe, sizeof(probe), 0ULL) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "read GPT header on %s failed: %s", label, strerror(errno));
        return -1;
    }
    if (memcmp(probe + 4096U, "EFI PART", 8) == 0) {
        sec_sz = 4096U;
    } else if (memcmp(probe + 512U, "EFI PART", 8) == 0) {
        sec_sz = 512U;
    } else {
        if (err && err_sz) snprintf(err, err_sz, "missing EFI PART signature on %s", label);
        return -1;
    }

    uint64_t disk_sectors = disk_sz / sec_sz;
    uint8_t pri_hdr[PABL_SECTOR_SIZE];
    memcpy(pri_hdr, probe + sec_sz, sec_sz);

    uint32_t pri_hdr_sz   = rd_le32(pri_hdr + 12U);
    uint64_t pri_cur_lba  = rd_le64(pri_hdr + 24U);
    uint64_t pri_bak_lba  = rd_le64(pri_hdr + 32U);
    uint64_t first_usable = rd_le64(pri_hdr + 40U);
    uint64_t last_usable  = rd_le64(pri_hdr + 48U);
    uint64_t pri_ent_lba  = rd_le64(pri_hdr + 72U);
    uint32_t num_entries  = rd_le32(pri_hdr + 80U);
    uint32_t entry_size   = rd_le32(pri_hdr + 84U);
    uint32_t pri_arr_crc  = rd_le32(pri_hdr + 88U);

    if (pri_cur_lba != 1ULL || pri_ent_lba != 2ULL ||
        pri_hdr_sz < GPT_HDR_SIZE || pri_hdr_sz > sec_sz ||
        !verify_hdr_crc(pri_hdr, pri_hdr_sz) ||
        entry_size != GPT_ENTRY_SIZE ||
        num_entries == 0U || num_entries > GPT_MAX_ENTRIES ||
        first_usable > last_usable || pri_bak_lba >= disk_sectors) {
        if (err && err_sz) snprintf(err, err_sz, "invalid primary GPT header on %s", label);
        return -1;
    }

    size_t arr_bytes = (size_t)num_entries * (size_t)entry_size;
    size_t arr_secs = (arr_bytes + sec_sz - 1U) / sec_sz;
    size_t arr_alloc = arr_secs * sec_sz;

    uint8_t *pri_ents = (uint8_t *)calloc(1, arr_alloc);
    uint8_t *bak_ents = (uint8_t *)calloc(1, arr_alloc);
    uint8_t *new_ents = (uint8_t *)calloc(1, arr_alloc);
    uint8_t *verify_buf = (uint8_t *)calloc(1, arr_alloc + sec_sz);
    uint8_t bak_hdr[PABL_SECTOR_SIZE];
    int rc = -1;

    if (!pri_ents || !bak_ents || !new_ents || !verify_buf) {
        if (err && err_sz) snprintf(err, err_sz, "oom allocating GPT buffers");
        goto done;
    }

    if (pread_all_off(fd, pri_ents, arr_alloc, pri_ent_lba * (uint64_t)sec_sz) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "read primary GPT entries on %s failed", label);
        goto done;
    }
    if (pabl_crc32_update(0U, pri_ents, arr_bytes) != pri_arr_crc) {
        if (err && err_sz) snprintf(err, err_sz, "primary GPT entry array CRC mismatch on %s", label);
        goto done;
    }

    if (pread_all_off(fd, bak_hdr, sec_sz, pri_bak_lba * (uint64_t)sec_sz) != 0 ||
        memcmp(bak_hdr, "EFI PART", 8) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "invalid backup GPT header on %s", label);
        goto done;
    }
    uint32_t bak_hdr_sz  = rd_le32(bak_hdr + 12U);
    uint64_t bak_ent_lba = rd_le64(bak_hdr + 72U);
    uint32_t bak_num_ent = rd_le32(bak_hdr + 80U);
    uint32_t bak_ent_sz  = rd_le32(bak_hdr + 84U);
    uint32_t bak_arr_crc = rd_le32(bak_hdr + 88U);
    if (bak_hdr_sz != pri_hdr_sz || !verify_hdr_crc(bak_hdr, bak_hdr_sz) ||
        bak_num_ent != num_entries || bak_ent_sz != entry_size ||
        bak_ent_lba + arr_secs > pri_bak_lba) {
        if (err && err_sz) snprintf(err, err_sz, "backup GPT geometry mismatch on %s", label);
        goto done;
    }
    if (pread_all_off(fd, bak_ents, arr_alloc, bak_ent_lba * (uint64_t)sec_sz) != 0 ||
        pabl_crc32_update(0U, bak_ents, arr_bytes) != bak_arr_crc ||
        memcmp(pri_ents, bak_ents, arr_bytes) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "primary and backup GPT entries differ on %s", label);
        goto done;
    }

    uint32_t valid_idx[GPT_MAX_ENTRIES];
    uint32_t valid_cnt = 0;
    int seen_empty = 0, has_mid_hole = 0;
    int has_vb_a = 0, has_xb_a = 0, has_vb_b = 0;
    int has_pv_a = 0, has_pv_b = 0, has_qv_a = 0, has_qv_b = 0;
    uint64_t attr_a_ref = 0, attr_b_ref = 0;
    int slot_a_active = 1;

    for (uint32_t i = 0; i < num_entries; i++) {
        const uint8_t *e = pri_ents + (size_t)i * entry_size;
        if (is_entry_empty(e)) {
            seen_empty = 1;
            continue;
        }
        if (seen_empty) has_mid_hole = 1;
        valid_idx[valid_cnt++] = i;

        char name[40];
        entry_name_to_ascii(e, name, sizeof(name));
        if (strcmp(name, "vbmeta_a") == 0) has_vb_a = 1;
        else if (strcmp(name, "xbmeta_a") == 0) has_xb_a = 1;
        else if (strcmp(name, "vbmeta_b") == 0) has_vb_b = 1;
        else if (strcmp(name, "pvmfw_a") == 0) has_pv_a = 1;
        else if (strcmp(name, "pvmfw_b") == 0) has_pv_b = 1;
        else if (strcmp(name, "qvmfw_a") == 0) has_qv_a = 1;
        else if (strcmp(name, "qvmfw_b") == 0) has_qv_b = 1;
        else if (strcmp(name, "dtbo_a") == 0) attr_a_ref = rd_le64(e + 48U);
        else if (strcmp(name, "dtbo_b") == 0) attr_b_ref = rd_le64(e + 48U);
        else if (strcmp(name, "boot_b") == 0) {
            uint64_t ba = rd_le64(e + 48U);
            if (((ba >> 50) & 1ULL) != 0ULL) slot_a_active = 0;
        }
    }

    if (out_plan) {
        out_plan->sector_size = sec_sz;
        out_plan->disk_sectors = disk_sectors;
        out_plan->num_entries = num_entries;
        out_plan->entry_size = entry_size;
        out_plan->valid_count = valid_cnt;
        out_plan->has_mid_zero_hole = has_mid_hole;
    }

    if (has_vb_a) {
        if (out_plan) out_plan->layout = PABL_GPT_LAYOUT_STOCK;
        rc = 1;
        goto done;
    }
    if (has_xb_a && !has_pv_a && !has_pv_b && !has_mid_hole) {
        if (out_plan) out_plan->layout = PABL_GPT_LAYOUT_RENAMED;
        rc = 2;
        goto done;
    }
    if (!has_vb_b || has_xb_a || has_pv_a || has_pv_b || has_qv_a || has_qv_b) {
        if (out_plan) out_plan->layout = PABL_GPT_LAYOUT_UNKNOWN;
        if (err && err_sz) {
            snprintf(err, err_sz, "unsupported partial GPT state on %s; use gpt_tool.py", label);
        }
        goto done;
    }
    if (out_plan) out_plan->layout = PABL_GPT_LAYOUT_LEGACY_HOLE;

    /* Sort valid partition indices by StartingLBA ascending. */
    for (uint32_t i = 1; i < valid_cnt; i++) {
        uint32_t key = valid_idx[i];
        uint64_t kstart = rd_le64(pri_ents + (size_t)key * entry_size + 32U);
        uint32_t j = i;
        while (j > 0) {
            uint64_t pstart = rd_le64(pri_ents + (size_t)valid_idx[j - 1U] * entry_size + 32U);
            if (pstart <= kstart) break;
            valid_idx[j] = valid_idx[j - 1U];
            j--;
        }
        valid_idx[j] = key;
    }

    /* Collect unallocated LBA gaps and locate vbmeta_b sorted index. */
    gap_info_t gaps[GPT_MAX_GAPS];
    uint32_t gap_cnt = 0;
    int vbb_pos = -1;
    uint64_t cursor = first_usable;
    char prev_name[40] = "";

    for (uint32_t i = 0; i < valid_cnt; i++) {
        const uint8_t *e = pri_ents + (size_t)valid_idx[i] * entry_size;
        uint64_t fl = rd_le64(e + 32U);
        uint64_t ll = rd_le64(e + 40U);
        if (ll < fl || fl < first_usable || ll > last_usable) {
            if (err && err_sz) snprintf(err, err_sz, "out-of-bounds GPT entry at idx %u", valid_idx[i]);
            goto done;
        }
        if (i > 0 && fl < cursor) {
            if (err && err_sz) snprintf(err, err_sz, "overlapping GPT entries detected on %s", label);
            goto done;
        }
        char cur_name[40];
        entry_name_to_ascii(e, cur_name, sizeof(cur_name));
        if (strcmp(cur_name, "vbmeta_b") == 0) vbb_pos = (int)i;
        if (fl > cursor && gap_cnt < GPT_MAX_GAPS) {
            gaps[gap_cnt].first_lba = cursor;
            gaps[gap_cnt].last_lba = fl - 1ULL;
            gaps[gap_cnt].sectors = fl - cursor;
            snprintf(gaps[gap_cnt].prev_name, sizeof(gaps[gap_cnt].prev_name), "%s", prev_name);
            snprintf(gaps[gap_cnt].next_name, sizeof(gaps[gap_cnt].next_name), "%s", cur_name);
            gap_cnt++;
        }
        cursor = ll + 1ULL;
        snprintf(prev_name, sizeof(prev_name), "%s", cur_name);
    }

    if (vbb_pos < 0) {
        if (err && err_sz) snprintf(err, err_sz, "vbmeta_b missing on %s", label);
        goto done;
    }

    /* 1. Locate xbmeta_a by pure A/B topological symmetry with vbmeta_b (zero content requirement). */
    const uint8_t *vbb_ent = pri_ents + (size_t)valid_idx[vbb_pos] * entry_size;
    uint64_t vbb_secs = rd_le64(vbb_ent + 40U) - rd_le64(vbb_ent + 32U) + 1ULL;
    char exp_prev[40] = "", exp_next[40] = "";
    if (vbb_pos > 0) {
        char tmp[40];
        entry_name_to_ascii(pri_ents + (size_t)valid_idx[vbb_pos - 1] * entry_size, tmp, sizeof(tmp));
        swap_b_to_a(tmp, exp_prev, sizeof(exp_prev));
    }
    if ((uint32_t)(vbb_pos + 1) < valid_cnt) {
        char tmp[40];
        entry_name_to_ascii(pri_ents + (size_t)valid_idx[vbb_pos + 1] * entry_size, tmp, sizeof(tmp));
        swap_b_to_a(tmp, exp_next, sizeof(exp_next));
    }

    int xb_gap = -1;
    uint32_t xb_hits = 0;
    for (uint32_t i = 0; i < gap_cnt; i++) {
        if (gaps[i].sectors != vbb_secs) continue;
        if (exp_prev[0] && strcmp(gaps[i].prev_name, exp_prev) != 0) continue;
        if (exp_next[0] && strcmp(gaps[i].next_name, exp_next) != 0) continue;
        xb_gap = (int)i;
        xb_hits++;
    }
    if (xb_hits != 1U) {
        if (err && err_sz) {
            snprintf(err, err_sz, "unable to uniquely identify vbmeta_a hole via A/B symmetry (hits=%u)", xb_hits);
        }
        goto done;
    }

    /* 2. Locate optional symmetric (qvmfw_a, qvmfw_b) pair via A/B mirror symmetry. */
    int pair_a[GPT_MAX_GAPS], pair_b[GPT_MAX_GAPS];
    uint32_t pair_cnt = 0;
    for (uint32_t i = 0; i < gap_cnt; i++) {
        if ((int)i == xb_gap) continue;
        if (gaps[i].sectors * (uint64_t)sec_sz < GPT_MIN_PVMFW_BYTES) continue;
        if (!ends_with_slot(gaps[i].prev_name, 'a') || !ends_with_slot(gaps[i].next_name, 'a')) continue;
        for (uint32_t j = 0; j < gap_cnt; j++) {
            if ((int)j == xb_gap || j == i) continue;
            if (gaps[j].sectors != gaps[i].sectors) continue;
            if (names_are_ab_mirror(gaps[i].prev_name, gaps[j].prev_name) &&
                names_are_ab_mirror(gaps[i].next_name, gaps[j].next_name)) {
                if (pair_cnt < GPT_MAX_GAPS) {
                    pair_a[pair_cnt] = (int)i;
                    pair_b[pair_cnt] = (int)j;
                    pair_cnt++;
                }
            }
        }
    }

    int qva_gap = -1, qvb_gap = -1;
    if (pair_cnt == 1U) {
        qva_gap = pair_a[0];
        qvb_gap = pair_b[0];
    } else if (pair_cnt > 1U) {
        uint32_t chits = 0;
        for (uint32_t i = 0; i < pair_cnt; i++) {
            if (gap_looks_like_pvmfw(fd, sec_sz, &gaps[pair_a[i]]) ||
                gap_looks_like_pvmfw(fd, sec_sz, &gaps[pair_b[i]])) {
                qva_gap = pair_a[i];
                qvb_gap = pair_b[i];
                chits++;
            }
        }
        if (chits != 1U) {
            if (err && err_sz) {
                snprintf(err, err_sz, "multiple symmetric LUN4 holes (%u pairs); cannot safely disambiguate pvmfw",
                         pair_cnt);
            }
            goto done;
        }
    }

    uint32_t add_cnt = (qva_gap >= 0 && qvb_gap >= 0) ? 3U : 1U;
    if (valid_cnt + add_cnt > num_entries) {
        if (err && err_sz) snprintf(err, err_sz, "insufficient free GPT slots (%u + %u > %u)",
                                    valid_cnt, add_cnt, num_entries);
        goto done;
    }

    if (out_plan) {
        out_plan->has_xbmeta_a = 1;
        out_plan->xb_first_lba = gaps[xb_gap].first_lba;
        out_plan->xb_last_lba = gaps[xb_gap].last_lba;
        if (qva_gap >= 0 && qvb_gap >= 0) {
            out_plan->has_qvmfw_pair = 1;
            out_plan->qva_first_lba = gaps[qva_gap].first_lba;
            out_plan->qva_last_lba = gaps[qva_gap].last_lba;
            out_plan->qvb_first_lba = gaps[qvb_gap].first_lba;
            out_plan->qvb_last_lba = gaps[qvb_gap].last_lba;
        }
    }

    if (dry_run) {
        rc = 0;
        goto done;
    }

    /* Build new contiguous entries sorted by StartingLBA ascending. */
    if (attr_a_ref == 0) attr_a_ref = slot_a_active ? 0x007F000000000000ULL : 0x1040000000000000ULL;
    if (attr_b_ref == 0) attr_b_ref = slot_a_active ? 0x1040000000000000ULL : 0x007F000000000000ULL;

    uint8_t added[3][GPT_ENTRY_SIZE];
    memset(added, 0, sizeof(added));
    /* xbmeta_a */
    memcpy(added[0], INACTIVE_TYPE_GUID, 16U);
    derive_unique_guid(pri_hdr + 56U, "xbmeta_a", gaps[xb_gap].first_lba, added[0] + 16U);
    wr_le64(added[0] + 32U, gaps[xb_gap].first_lba);
    wr_le64(added[0] + 40U, gaps[xb_gap].last_lba);
    wr_le64(added[0] + 48U, attr_a_ref);
    set_entry_ascii_name(added[0], "xbmeta_a");

    if (add_cnt == 3U) {
        const uint8_t *ga = slot_a_active ? PVMFW_A_TYPE_GUID : PVMFW_B_TYPE_GUID;
        const uint8_t *gb = slot_a_active ? PVMFW_B_TYPE_GUID : PVMFW_A_TYPE_GUID;
        memcpy(added[1], ga, 16U);
        derive_unique_guid(pri_hdr + 56U, "qvmfw_a", gaps[qva_gap].first_lba, added[1] + 16U);
        wr_le64(added[1] + 32U, gaps[qva_gap].first_lba);
        wr_le64(added[1] + 40U, gaps[qva_gap].last_lba);
        wr_le64(added[1] + 48U, attr_a_ref);
        set_entry_ascii_name(added[1], "qvmfw_a");

        memcpy(added[2], gb, 16U);
        derive_unique_guid(pri_hdr + 56U, "qvmfw_b", gaps[qvb_gap].first_lba, added[2] + 16U);
        wr_le64(added[2] + 32U, gaps[qvb_gap].first_lba);
        wr_le64(added[2] + 40U, gaps[qvb_gap].last_lba);
        wr_le64(added[2] + 48U, attr_b_ref);
        set_entry_ascii_name(added[2], "qvmfw_b");
    }

    uint32_t total = 0;
    for (uint32_t i = 0; i < valid_cnt; i++) {
        memcpy(new_ents + (size_t)(total++) * entry_size,
               pri_ents + (size_t)valid_idx[i] * entry_size, entry_size);
    }
    for (uint32_t i = 0; i < add_cnt; i++) {
        memcpy(new_ents + (size_t)(total++) * entry_size, added[i], entry_size);
    }
    for (uint32_t i = 1; i < total; i++) {
        uint8_t key[GPT_ENTRY_SIZE];
        memcpy(key, new_ents + (size_t)i * entry_size, entry_size);
        uint64_t kstart = rd_le64(key + 32U);
        uint32_t j = i;
        while (j > 0) {
            uint8_t *pe = new_ents + (size_t)(j - 1U) * entry_size;
            if (rd_le64(pe + 32U) <= kstart) break;
            memcpy(new_ents + (size_t)j * entry_size, pe, entry_size);
            j--;
        }
        memcpy(new_ents + (size_t)j * entry_size, key, entry_size);
    }

    /* Post-build sanity: no overlaps, within usable bounds, zero mid-array holes. */
    uint64_t prev_end = first_usable - 1ULL;
    for (uint32_t i = 0; i < total; i++) {
        const uint8_t *e = new_ents + (size_t)i * entry_size;
        uint64_t fl = rd_le64(e + 32U);
        uint64_t ll = rd_le64(e + 40U);
        if (is_entry_empty(e) || ll < fl || fl < first_usable || ll > last_usable || fl <= prev_end) {
            if (err && err_sz) snprintf(err, err_sz, "internal sanity check failed at entry %u", i);
            goto done;
        }
        prev_end = ll;
    }

    /* Backup pre-migration Primary & Backup GPT if requested. */
    if (backup_dir && backup_dir[0]) {
        if (pabld_mkdir_p(backup_dir, 0700) != 0) {
            if (err && err_sz) snprintf(err, err_sz, "mkdir %s failed: %s", backup_dir, strerror(errno));
            goto done;
        }
        long long ts = (long long)time(NULL);
        char main_p[512], bak_p[512];
        snprintf(main_p, sizeof(main_p), "%s/gpt4_legacy_main_%lld.bin", backup_dir, ts);
        snprintf(bak_p, sizeof(bak_p), "%s/gpt4_legacy_backup_%lld.bin", backup_dir, ts);

        size_t main_blob_sz = (size_t)(2U * sec_sz) + arr_alloc;
        uint8_t *main_blob = (uint8_t *)malloc(main_blob_sz);
        size_t bak_blob_sz = arr_alloc + sec_sz;
        uint8_t *bak_blob = (uint8_t *)malloc(bak_blob_sz);
        if (!main_blob || !bak_blob) {
            free(main_blob);
            free(bak_blob);
            if (err && err_sz) snprintf(err, err_sz, "oom allocating GPT backup buffers");
            goto done;
        }
        memcpy(main_blob, probe, sec_sz);
        memcpy(main_blob + sec_sz, pri_hdr, sec_sz);
        memcpy(main_blob + (2U * sec_sz), pri_ents, arr_alloc);
        memcpy(bak_blob, bak_ents, arr_alloc);
        memcpy(bak_blob + arr_alloc, bak_hdr, sec_sz);

        int brc = write_backup_blob(main_p, main_blob, main_blob_sz, err, err_sz);
        if (brc == 0) brc = write_backup_blob(bak_p, bak_blob, bak_blob_sz, err, err_sz);
        free(main_blob);
        free(bak_blob);
        if (brc != 0) goto done;

        if (out_plan) {
            snprintf(out_plan->backup_main_path, sizeof(out_plan->backup_main_path), "%s", main_p);
            snprintf(out_plan->backup_bak_path, sizeof(out_plan->backup_bak_path), "%s", bak_p);
        }
    }

    uint8_t new_pri_hdr[PABL_SECTOR_SIZE];
    uint8_t new_bak_hdr[PABL_SECTOR_SIZE];
    memcpy(new_pri_hdr, pri_hdr, sec_sz);
    memcpy(new_bak_hdr, bak_hdr, sec_sz);
    recompute_hdr_crcs(new_pri_hdr, pri_hdr_sz, new_ents, arr_bytes);
    recompute_hdr_crcs(new_bak_hdr, bak_hdr_sz, new_ents, arr_bytes);

    /* Phase 1: Write and fsync Backup GPT first. */
    if (pwrite_all_off(fd, new_ents, arr_alloc, bak_ent_lba * (uint64_t)sec_sz) != 0 ||
        pwrite_all_off(fd, new_bak_hdr, sec_sz, pri_bak_lba * (uint64_t)sec_sz) != 0 ||
        fsync(fd) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "write backup GPT failed on %s: %s", label, strerror(errno));
        goto done;
    }

    /* Phase 2: Write and fsync Primary GPT. */
    if (pwrite_all_off(fd, new_ents, arr_alloc, pri_ent_lba * (uint64_t)sec_sz) != 0 ||
        pwrite_all_off(fd, new_pri_hdr, sec_sz, (uint64_t)sec_sz) != 0 ||
        fsync(fd) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "write primary GPT failed on %s: %s", label, strerror(errno));
        goto done;
    }

    (void)ioctl(fd, BLKFLSBUF, 0);

    /* Full readback verification of both Backup and Primary GPT. */
    if (pread_all_off(fd, verify_buf, sec_sz, (uint64_t)sec_sz) != 0 ||
        memcmp(verify_buf, new_pri_hdr, sec_sz) != 0 ||
        pread_all_off(fd, verify_buf, arr_alloc, pri_ent_lba * (uint64_t)sec_sz) != 0 ||
        memcmp(verify_buf, new_ents, arr_alloc) != 0 ||
        pread_all_off(fd, verify_buf, arr_alloc, bak_ent_lba * (uint64_t)sec_sz) != 0 ||
        memcmp(verify_buf, new_ents, arr_alloc) != 0 ||
        pread_all_off(fd, verify_buf, sec_sz, pri_bak_lba * (uint64_t)sec_sz) != 0 ||
        memcmp(verify_buf, new_bak_hdr, sec_sz) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "readback verification mismatch on %s", label);
        goto done;
    }

    if (out_plan) out_plan->migrated = 1;
    rc = 0;

done:
    free(pri_ents);
    free(bak_ents);
    free(new_ents);
    free(verify_buf);
    return rc;
}

pabl_gpt_layout_t pabld_detect_runtime_gpt_layout(void)
{
    char dev[PATH_MAX];
    int has_vb_a = (pabld_resolve_real_part_dev("vbmeta_a", dev, sizeof(dev)) == 0);
    int has_xb_a = (pabld_resolve_real_part_dev("xbmeta_a", dev, sizeof(dev)) == 0);
    int has_vb_b = (pabld_resolve_real_part_dev("vbmeta_b", dev, sizeof(dev)) == 0);
    int has_pv_a = (pabld_resolve_real_part_dev("pvmfw_a", dev, sizeof(dev)) == 0);
    int has_pv_b = (pabld_resolve_real_part_dev("pvmfw_b", dev, sizeof(dev)) == 0);

    if (has_vb_a) return PABL_GPT_LAYOUT_STOCK;
    if (has_xb_a && !has_pv_a && !has_pv_b) return PABL_GPT_LAYOUT_RENAMED;
    if (!has_vb_a && !has_xb_a && has_vb_b) return PABL_GPT_LAYOUT_LEGACY_HOLE;
    return PABL_GPT_LAYOUT_UNKNOWN;
}

static void strip_legacy_gpt_holes_from_config(const char *cfg_path)
{
    FILE *fp = fopen(cfg_path, "r");
    if (!fp) return;
    char *buf = (char *)malloc(65536);
    if (!buf) {
        fclose(fp);
        return;
    }
    size_t out_len = 0;
    int changed = 0;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char tmp[1024];
        snprintf(tmp, sizeof(tmp), "%s", line);
        char *t = pabld_trim_ws(tmp);
        if (strncmp(t, "gpt_holes=", 10) == 0) {
            changed = 1;
            continue;
        }
        size_t l = strlen(line);
        if (out_len + l < 65535U) {
            memcpy(buf + out_len, line, l);
            out_len += l;
        }
    }
    fclose(fp);
    if (changed) {
        buf[out_len] = '\0';
        char tmp_p[PATH_MAX];
        snprintf(tmp_p, sizeof(tmp_p), "%s.tmp", cfg_path);
        int fd = open(tmp_p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd >= 0) {
            if (pwrite_all_off(fd, buf, out_len, 0ULL) == 0 && fsync(fd) == 0) {
                close(fd);
                (void)rename(tmp_p, cfg_path);
            } else {
                close(fd);
                unlink(tmp_p);
            }
        }
    }
    free(buf);
}

int pabld_cmd_migrate_gpt(int argc, char **argv)
{
    int dry_run = 1;
    int json_out = 0;
    const char *disk_override = NULL;
    const char *backup_dir = PABL_DATA_DIR "/backups";
    int no_backup = 0;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--dry-run") == 0 || strcmp(argv[i], "--check") == 0) {
            dry_run = 1;
        } else if (strcmp(argv[i], "--apply") == 0) {
            dry_run = 0;
        } else if (strcmp(argv[i], "--json") == 0) {
            json_out = 1;
        } else if (strcmp(argv[i], "--no-backup") == 0) {
            no_backup = 1;
        } else if (strcmp(argv[i], "--disk") == 0 && i + 1 < argc) {
            disk_override = argv[++i];
        } else if (strcmp(argv[i], "--backup-dir") == 0 && i + 1 < argc) {
            backup_dir = argv[++i];
        } else {
            fprintf(stderr,
                    "Usage: %s migrate-gpt [--dry-run|--apply] [--disk <path>] [--backup-dir <dir>] [--no-backup] [--json]\n",
                    argv[0]);
            return 2;
        }
    }

    char disk_path[PATH_MAX] = {0};
    char err[256] = {0};
    if (disk_override && disk_override[0]) {
        snprintf(disk_path, sizeof(disk_path), "%s", disk_override);
    } else {
        if (pabld_resolve_lun4_whole_disk(disk_path, sizeof(disk_path), NULL, err, sizeof(err)) != 0) {
            if (json_out) {
                printf("{\"ok\":false,\"status\":\"error\",\"error\":");
                pabld_print_json_escaped(err);
                printf("}\n");
            } else {
                fprintf(stderr, "migrate-gpt: %s\n", err);
            }
            return 1;
        }
    }

    int had_fro = 0, old_fro = 0, old_blkro = 0;
    int is_live_dev = (!disk_override || strncmp(disk_path, "/dev/", 5) == 0);
    if (!dry_run && is_live_dev) {
        pabld_prepare_block_rw(disk_path, &had_fro, &old_fro, &old_blkro);
    }

    int fd = open(disk_path, (dry_run ? O_RDONLY : O_RDWR) | O_CLOEXEC);
    if (fd < 0) {
        snprintf(err, sizeof(err), "open %s failed: %s", disk_path, strerror(errno));
        if (!dry_run && is_live_dev) {
            pabld_restore_block_ro(disk_path, had_fro, old_fro, old_blkro);
        }
        if (json_out) {
            printf("{\"ok\":false,\"status\":\"error\",\"error\":");
            pabld_print_json_escaped(err);
            printf("}\n");
        } else {
            fprintf(stderr, "migrate-gpt: %s\n", err);
        }
        return 1;
    }

    pabl_gpt_migrate_plan_t plan;
    int rc = pabl_migrate_gpt_fd(fd, disk_path, dry_run,
                                 no_backup ? NULL : backup_dir,
                                 &plan, err, sizeof(err));
    close(fd);
    if (!dry_run && is_live_dev) {
        pabld_restore_block_ro(disk_path, had_fro, old_fro, old_blkro);
    }

    if (rc == 0 && !dry_run && !disk_override) {
        strip_legacy_gpt_holes_from_config(PABL_CONFIG_PATH);
        pabld_log_msg("INFO", "Migrated legacy hole LUN4 GPT (%s) -> xbmeta_a%s (reboot required)",
                      disk_path, plan.has_qvmfw_pair ? " + qvmfw_a + qvmfw_b" : "");
    }

    if (json_out) {
        const char *st_str = (rc == 0) ? (dry_run ? "needs_migration" : "migrated")
                           : (rc == 1) ? "stock"
                           : (rc == 2) ? "already_migrated"
                                       : "error";
        printf("{\"ok\":%s,\"status\":\"%s\",\"disk\":", (rc >= 0) ? "true" : "false", st_str);
        pabld_print_json_escaped(disk_path);
        if (rc == 0) {
            printf(",\"xbmeta_a\":[%llu,%llu]",
                   (unsigned long long)plan.xb_first_lba, (unsigned long long)plan.xb_last_lba);
            if (plan.has_qvmfw_pair) {
                printf(",\"qvmfw_a\":[%llu,%llu],\"qvmfw_b\":[%llu,%llu]",
                       (unsigned long long)plan.qva_first_lba, (unsigned long long)plan.qva_last_lba,
                       (unsigned long long)plan.qvb_first_lba, (unsigned long long)plan.qvb_last_lba);
            }
            if (plan.backup_main_path[0]) {
                printf(",\"backup_main\":");
                pabld_print_json_escaped(plan.backup_main_path);
                printf(",\"backup_bak\":");
                pabld_print_json_escaped(plan.backup_bak_path);
            }
        } else if (rc < 0) {
            printf(",\"error\":");
            pabld_print_json_escaped(err);
        }
        printf("}\n");
    } else {
        if (rc == 1) {
            printf("migrate-gpt: stock GPT detected on %s (vbmeta_a present); no migration needed.\n", disk_path);
        } else if (rc == 2) {
            printf("migrate-gpt: %s already uses zero-hole renamed layout (xbmeta_a).\n", disk_path);
        } else if (rc == 0) {
            if (dry_run) {
                printf("migrate-gpt: [DRY-RUN] %s can be migrated:\n", disk_path);
            } else {
                printf("migrate-gpt: SUCCESS on %s (reboot required to activate new partitions):\n", disk_path);
            }
            printf("  xbmeta_a : LBA %llu..%llu\n",
                   (unsigned long long)plan.xb_first_lba, (unsigned long long)plan.xb_last_lba);
            if (plan.has_qvmfw_pair) {
                printf("  qvmfw_a  : LBA %llu..%llu\n",
                       (unsigned long long)plan.qva_first_lba, (unsigned long long)plan.qva_last_lba);
                printf("  qvmfw_b  : LBA %llu..%llu\n",
                       (unsigned long long)plan.qvb_first_lba, (unsigned long long)plan.qvb_last_lba);
            }
            if (plan.backup_main_path[0]) {
                printf("  backups  : %s , %s\n", plan.backup_main_path, plan.backup_bak_path);
            }
        } else {
            fprintf(stderr, "migrate-gpt: FAILED on %s: %s\n", disk_path, err);
        }
    }

    if (rc < 0) return 1;
    if (rc == 1) return 3;
    return 0;
}
