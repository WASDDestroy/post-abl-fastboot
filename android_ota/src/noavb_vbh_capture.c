/* Standard AOSP libavb / AVB 2.0 VBMeta chain traversal and VBHash computation
 * for userspace (pabld and host unit tests).
 *
 * Follows external/avb/libavb/avb_slot_verify.c & avb_cmdline.c:
 *  - Top-level vbmeta<slot> loaded at offset 0 (no footer).
 *  - Unless AVB_VBMETA_IMAGE_FLAGS_VERIFICATION_DISABLED is set, walks descriptors
 *    in exact sequential order; for each AVB_DESCRIPTOR_TAG_CHAIN_PARTITION (tag 4):
 *      * Honours AVB_CHAIN_PARTITION_DESCRIPTOR_FLAGS_DO_NOT_USE_AB (bit 0).
 *      * Partitions starting with "vbmeta" read from offset 0 (no footer).
 *      * All other partitions check the 64-byte AVBf footer at end of partition
 *        (and PABL-FB PABT TrailingBoot payload tail), falling back to offset 0
 *        when no AVBf footer is present.
 *      * Verifies AVB0 header structure, internal SHA-256/SHA-512 hash, and
 *        chained public key match against AvbChainPartitionDescriptor.
 *  - KeyMint VbhSha256 is always 32-byte SHA-256 over all vbmeta_images[0..N-1]
 *    (matching Qualcomm ABL ComputeVbMetaDigest); CmdlineDigest is SHA-512 when
 *    top-level algorithm_type is SHA512_RSA*, otherwise SHA-256.
 */
#define _GNU_SOURCE
#define PABL_HOST_BUILD 1
#include "common.h"
#include "noavb_vbh_capture.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/fs.h>
#endif

#define AVB_DESC_TAG_PROPERTY        0ULL
#define AVB_DESC_TAG_CHAIN_PARTITION 4ULL
#define AVB_CHAIN_DESC_HEADER_SIZE   92U /* 16 parent + 4 rloc + 4 name_len + 4 pk_len + 4 flags + 60 reserved */

static void set_vbh_err(char *err, size_t err_sz, const char *fmt, ...)
{
    if (!err || err_sz == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, err_sz, fmt, ap);
    va_end(ap);
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static uint64_t read_be64(const uint8_t *p)
{
    return ((uint64_t)read_be32(p) << 32) | (uint64_t)read_be32(p + 4U);
}

static int pread_exact(int fd, void *buf, size_t len, uint64_t off)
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
            errno = EIO;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int get_fd_size_any(int fd, uint64_t *out_sz)
{
    struct stat st;
    if (fstat(fd, &st) != 0) {
        return -1;
    }
    if (S_ISBLK(st.st_mode)) {
#ifdef BLKGETSIZE64
        uint64_t bsz = 0;
        if (ioctl(fd, BLKGETSIZE64, &bsz) == 0 && bsz > 0) {
            *out_sz = bsz;
            return 0;
        }
#endif
        return -1;
    }
    if (st.st_size > 0) {
        *out_sz = (uint64_t)st.st_size;
        return 0;
    }
    off_t end = lseek(fd, 0, SEEK_END);
    if (end <= 0) {
        return -1;
    }
    *out_sz = (uint64_t)end;
    return 0;
}

static int valid_slice_name(const uint8_t *p, size_t n)
{
    if (n == 0 || n >= PABL_NO_AVB_VBH_SLICE_NAME_LEN) return 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return 0;
        }
    }
    return 1;
}

int pabl_avb_parse_vbmeta_header(const uint8_t *buf, size_t len,
                                 pabl_avb_vbmeta_hdr_t *out_hdr,
                                 char *err, size_t err_sz)
{
    if (err && err_sz) err[0] = '\0';
    if (!buf || !out_hdr || len < PABL_AVB_VBMETA_HEADER_SIZE) {
        set_vbh_err(err, err_sz, "vbmeta buffer shorter than 256 bytes");
        return -1;
    }
    if (memcmp(buf, AVB_VBMETA_MAGIC, 4) != 0) {
        set_vbh_err(err, err_sz, "AVB0 magic not found");
        return -1;
    }

    pabl_avb_vbmeta_hdr_t h;
    memset(&h, 0, sizeof(h));
    h.req_major               = read_be32(buf + 4);
    h.req_minor               = read_be32(buf + 8);
    h.auth_size               = read_be64(buf + 12);
    h.aux_size                = read_be64(buf + 20);
    h.algorithm_type          = read_be32(buf + 28);
    h.hash_offset             = read_be64(buf + 32);
    h.hash_size               = read_be64(buf + 40);
    h.sig_offset              = read_be64(buf + 48);
    h.sig_size                = read_be64(buf + 56);
    h.pk_offset               = read_be64(buf + 64);
    h.pk_size                 = read_be64(buf + 72);
    h.pkm_offset              = read_be64(buf + 80);
    h.pkm_size                = read_be64(buf + 88);
    h.desc_offset             = read_be64(buf + 96);
    h.desc_size               = read_be64(buf + 104);
    h.rollback_index          = read_be64(buf + 112);
    h.flags                   = read_be32(buf + 120);
    h.rollback_index_location = read_be32(buf + 124);

    /* Per AOSP avb_vbmeta_image_verify(): required_libavb_version_major <= AVB_VERSION_MAJOR (1) */
    if (h.req_major > 1U) {
        set_vbh_err(err, err_sz, "unsupported AVB required major version %u", h.req_major);
        return -1;
    }
    if (h.algorithm_type > PABL_AVB_ALG_MAX) {
        set_vbh_err(err, err_sz, "unsupported AVB algorithm_type %u", h.algorithm_type);
        return -1;
    }
    if ((h.auth_size & 63ULL) != 0ULL || (h.aux_size & 63ULL) != 0ULL) {
        set_vbh_err(err, err_sz, "AVB auth/aux block size not 64-byte aligned");
        return -1;
    }
    if (h.auth_size > PABL_AVB_VBMETA_MAX_SIZE || h.aux_size > PABL_AVB_VBMETA_MAX_SIZE) {
        set_vbh_err(err, err_sz, "AVB auth/aux block exceeds 64 KiB limit");
        return -1;
    }
    uint64_t total = (uint64_t)PABL_AVB_VBMETA_HEADER_SIZE + h.auth_size + h.aux_size;
    if (total > (uint64_t)len || total > (uint64_t)PABL_AVB_VBMETA_MAX_SIZE) {
        set_vbh_err(err, err_sz, "AVB total size %llu exceeds buffer %zu",
                    (unsigned long long)total, len);
        return -1;
    }
    if (h.hash_offset > h.auth_size || h.hash_size > (h.auth_size - h.hash_offset) ||
        h.sig_offset > h.auth_size || h.sig_size > (h.auth_size - h.sig_offset) ||
        h.pk_offset > h.aux_size || h.pk_size > (h.aux_size - h.pk_offset) ||
        h.pkm_offset > h.aux_size || h.pkm_size > (h.aux_size - h.pkm_offset) ||
        h.desc_offset > h.aux_size || h.desc_size > (h.aux_size - h.desc_offset)) {
        set_vbh_err(err, err_sz, "AVB header section offsets out of bounds");
        return -1;
    }

    h.total_size = (size_t)total;
    *out_hdr = h;
    return 0;
}

int pabl_avb_verify_vbmeta_hash(const uint8_t *buf, size_t len,
                                const pabl_avb_vbmeta_hdr_t *hdr)
{
    if (!buf || !hdr || len < hdr->total_size) {
        return 0;
    }
    if (hdr->algorithm_type == PABL_AVB_ALG_NONE) {
        return (hdr->hash_size == 0ULL) ? 1 : 0;
    }
    const uint8_t *auth = buf + PABL_AVB_VBMETA_HEADER_SIZE;
    const uint8_t *aux = auth + hdr->auth_size;
    if (PablNoAvbAlgIsSha512(hdr->algorithm_type)) {
        if (hdr->hash_size != 64ULL) {
            return 0;
        }
        pabl_sha512_ctx_t ctx;
        uint8_t digest[64];
        pabl_sha512_init(&ctx);
        pabl_sha512_update(&ctx, buf, PABL_AVB_VBMETA_HEADER_SIZE);
        pabl_sha512_update(&ctx, aux, (size_t)hdr->aux_size);
        pabl_sha512_final(&ctx, digest);
        return (memcmp(digest, auth + hdr->hash_offset, 64U) == 0) ? 1 : 0;
    }
    if (hdr->hash_size != 32ULL) {
        return 0;
    }
    pabl_sha256_ctx_t ctx;
    uint8_t digest[32];
    pabl_sha256_init(&ctx);
    pabl_sha256_update(&ctx, buf, PABL_AVB_VBMETA_HEADER_SIZE);
    pabl_sha256_update(&ctx, aux, (size_t)hdr->aux_size);
    pabl_sha256_final(&ctx, digest);
    return (memcmp(digest, auth + hdr->hash_offset, 32U) == 0) ? 1 : 0;
}

int pabl_avb_vbmeta_matches_pk(const uint8_t *buf, size_t len,
                               const uint8_t *expected_pk, size_t expected_pk_len)
{
    if (!expected_pk || expected_pk_len == 0U) {
        return 1;
    }
    pabl_avb_vbmeta_hdr_t hdr;
    if (pabl_avb_parse_vbmeta_header(buf, len, &hdr, NULL, 0) != 0) {
        return 0;
    }
    if (hdr.pk_size != (uint64_t)expected_pk_len) {
        return 0;
    }
    const uint8_t *pk = buf + PABL_AVB_VBMETA_HEADER_SIZE + hdr.auth_size + hdr.pk_offset;
    return (memcmp(pk, expected_pk, expected_pk_len) == 0) ? 1 : 0;
}

static void parse_boot_hdr_os_spl(const uint8_t *hdr_page,
                                  uint32_t *out_os_ver,
                                  uint32_t *out_spl)
{
    if (out_os_ver) *out_os_ver = 0U;
    if (out_spl) *out_spl = 0U;
    if (!hdr_page || memcmp(hdr_page, "ANDROID!", 8) != 0) {
        return;
    }
    uint32_t ver = read_le32(hdr_page + 40U);
    uint32_t raw = 0U;
    if (ver >= 3U && ver <= 4U) {
        raw = read_le32(hdr_page + 44U); /* boot_img_hdr_v3.os_version */
    } else if (ver <= 2U) {
        raw = read_le32(hdr_page + 48U); /* boot_img_hdr_v0.os_version */
    }
    if (raw != 0U) {
        uint32_t os_v = (raw >> 11) & 0x1fffffU;
        uint32_t spl_v = raw & 0x7ffU;
        if (out_os_ver && os_v != 0U) *out_os_ver = os_v;
        if (out_spl && spl_v != 0U) *out_spl = spl_v;
    }
}

static int parse_avbf_footer(const uint8_t footer[AVB_FOOTER_SIZE], uint64_t region_size,
                             uint64_t *out_vb_off, uint64_t *out_vb_sz)
{
    if (memcmp(footer, AVB_FOOTER_MAGIC, 4) != 0) {
        return -1;
    }
    uint32_t vmaj = read_be32(footer + 4U);
    uint64_t vb_off = read_be64(footer + 20U);
    uint64_t vb_sz = read_be64(footer + 28U);
    if (vmaj != 1U || vb_sz < PABL_AVB_VBMETA_HEADER_SIZE || vb_sz > PABL_AVB_VBMETA_MAX_SIZE ||
        vb_off > region_size || vb_sz > (region_size - vb_off)) {
        return -1;
    }
    *out_vb_off = vb_off;
    *out_vb_sz = vb_sz;
    return 0;
}

int pabl_avb_extract_vbmeta_from_fd(int fd, int look_for_footer,
                                    uint8_t *out_buf, size_t max_buf,
                                    size_t *out_len,
                                    uint32_t *out_boot_hdr_os_ver,
                                    uint32_t *out_boot_hdr_spl,
                                    char *err, size_t err_sz)
{
    if (err && err_sz) err[0] = '\0';
    if (out_len) *out_len = 0;
    if (out_boot_hdr_os_ver) *out_boot_hdr_os_ver = 0U;
    if (out_boot_hdr_spl) *out_boot_hdr_spl = 0U;

    if (fd < 0 || !out_buf || max_buf < PABL_AVB_VBMETA_HEADER_SIZE || !out_len) {
        set_vbh_err(err, err_sz, "invalid extract argument");
        return -1;
    }

    uint64_t fsz = 0;
    if (get_fd_size_any(fd, &fsz) != 0 || fsz < PABL_AVB_VBMETA_HEADER_SIZE) {
        set_vbh_err(err, err_sz, "failed to query partition/file size");
        return -1;
    }

    uint64_t vb_off = 0ULL;
    uint64_t vb_sz = (fsz < (uint64_t)max_buf) ? fsz : (uint64_t)max_buf;
    if (vb_sz > PABL_AVB_VBMETA_MAX_SIZE) {
        vb_sz = PABL_AVB_VBMETA_MAX_SIZE;
    }
    uint64_t boot_hdr_off = 0ULL;

    if (look_for_footer) {
        int found_footer = 0;
        /* 1. Transparently support PABL-FB TrailingBoot container (PABT @ 0x7FF000) */
        if (fsz > PABL_BOOT_PAYLOAD_OFFSET + AVB_FOOTER_SIZE) {
            uint8_t mblk[sizeof(pabl_trailing_boot_meta_t)];
            if (pread_exact(fd, mblk, sizeof(mblk), PABL_BOOT_META_OFFSET) == 0) {
                pabl_trailing_boot_meta_t meta;
                memcpy(&meta, mblk, sizeof(meta));
                if (meta.magic == PABL_TRAILING_BOOT_MAGIC &&
                    meta.version == PABL_TRAILING_BOOT_VERSION &&
                    meta.header_size == sizeof(meta) &&
                    meta.payload_offset == PABL_BOOT_PAYLOAD_OFFSET &&
                    meta.payload_size >= AVB_FOOTER_SIZE &&
                    meta.payload_offset + meta.payload_size <= fsz) {
                    uint32_t calc = pabl_crc32_update(
                        0U, &meta, offsetof(pabl_trailing_boot_meta_t, meta_crc32));
                    if (calc == meta.meta_crc32) {
                        uint8_t tfooter[AVB_FOOTER_SIZE];
                        uint64_t rel_off = 0, rel_sz = 0;
                        if (pread_exact(fd, tfooter, sizeof(tfooter),
                                        meta.payload_offset + meta.payload_size - AVB_FOOTER_SIZE) == 0 &&
                            parse_avbf_footer(tfooter, meta.payload_size, &rel_off, &rel_sz) == 0) {
                            vb_off = meta.payload_offset + rel_off;
                            vb_sz = rel_sz;
                            boot_hdr_off = meta.payload_offset;
                            found_footer = 1;
                        }
                    }
                }
            }
        }

        /* 2. Standard AOSP AVBf footer at partition tail (fsz - 64) */
        if (!found_footer && fsz >= AVB_FOOTER_SIZE) {
            uint8_t footer[AVB_FOOTER_SIZE];
            uint64_t f_off = 0, f_sz = 0;
            if (pread_exact(fd, footer, sizeof(footer), fsz - AVB_FOOTER_SIZE) == 0 &&
                parse_avbf_footer(footer, fsz, &f_off, &f_sz) == 0) {
                vb_off = f_off;
                vb_sz = f_sz;
                boot_hdr_off = 0ULL;
                found_footer = 1;
            }
        }
        /* 3. Per AOSP libavb: if no AVBf footer is found, fall back to offset 0. */
        if ((out_boot_hdr_os_ver || out_boot_hdr_spl) && fsz >= boot_hdr_off + 64ULL) {
            uint8_t bhdr[64];
            if (pread_exact(fd, bhdr, sizeof(bhdr), boot_hdr_off) == 0) {
                parse_boot_hdr_os_spl(bhdr, out_boot_hdr_os_ver, out_boot_hdr_spl);
            }
        }
    }

    if (vb_sz > (uint64_t)max_buf) {
        set_vbh_err(err, err_sz, "vbmeta slice size %llu exceeds buffer", (unsigned long long)vb_sz);
        return -1;
    }
    if (pread_exact(fd, out_buf, (size_t)vb_sz, vb_off) != 0) {
        set_vbh_err(err, err_sz, "read vbmeta @ 0x%llx (%llu B) failed: %s",
                    (unsigned long long)vb_off, (unsigned long long)vb_sz, strerror(errno));
        return -1;
    }

    pabl_avb_vbmeta_hdr_t hdr;
    if (pabl_avb_parse_vbmeta_header(out_buf, (size_t)vb_sz, &hdr, err, err_sz) != 0) {
        return -1;
    }
    /* When read via an AVBf footer, footer.vbmeta_size must match exact AVB0 total_size. */
    if (look_for_footer && vb_off > 0ULL && hdr.total_size != (size_t)vb_sz) {
        set_vbh_err(err, err_sz, "AVBf footer vbmeta_size (%llu) != AVB0 total_size (%zu)",
                    (unsigned long long)vb_sz, hdr.total_size);
        return -1;
    }

    *out_len = hdr.total_size;
    return 0;
}

static int parse_os_version_prop(const uint8_t *v, size_t vl, uint32_t *out_os)
{
    uint32_t major = 0, minor = 0, sub = 0, sep = 0;
    if (!v || vl == 0 || vl > 16U) return -1;
    for (size_t i = 0; i < vl; i++) {
        if (v[i] == '.') {
            if (++sep > 2U) return -1;
        } else if (v[i] >= '0' && v[i] <= '9') {
            uint32_t d = (uint32_t)(v[i] - '0');
            if (sep == 0U) major = major * 10U + d;
            else if (sep == 1U) minor = minor * 10U + d;
            else sub = sub * 10U + d;
        } else {
            return -1;
        }
    }
    if (major == 0U || major >= 128U || minor >= 128U || sub >= 128U) {
        return -1;
    }
    *out_os = (major << 14) | (minor << 7) | sub;
    return 0;
}

static int parse_sec_patch_prop(const uint8_t *v, size_t vl, uint32_t *out_spl)
{
    if (!v || vl != 10U || v[4] != '-' || v[7] != '-') return -1;
    uint32_t year = 0, month = 0, day = 0;
    for (size_t i = 0; i < 10U; i++) {
        if (i == 4U || i == 7U) continue;
        if (v[i] < '0' || v[i] > '9') return -1;
        uint32_t d = (uint32_t)(v[i] - '0');
        if (i < 4U) year = year * 10U + d;
        else if (i < 7U) month = month * 10U + d;
        else day = day * 10U + d;
    }
    if (year < 2000U || year > 2127U || month == 0U || month > 12U || day == 0U || day > 31U) {
        return -1;
    }
    *out_spl = (day << 11) | ((year - 2000U) << 4) | month;
    return 0;
}

static int inspect_boot_props_in_vbmeta(const uint8_t *vbm, const pabl_avb_vbmeta_hdr_t *hdr,
                                        int *out_saw_os, uint32_t *out_os,
                                        int *out_saw_spl, uint32_t *out_spl,
                                        char *err, size_t err_sz)
{
    const uint8_t *aux = vbm + PABL_AVB_VBMETA_HEADER_SIZE + hdr->auth_size;
    size_t pos = (size_t)hdr->desc_offset;
    size_t end = pos + (size_t)hdr->desc_size;

    while (pos + 16U <= end) {
        uint64_t tag = read_be64(aux + pos);
        uint64_t follow = read_be64(aux + pos + 8U);
        if ((follow & 7ULL) != 0ULL || follow > (uint64_t)(end - (pos + 16U))) {
            set_vbh_err(err, err_sz, "malformed descriptor in vbmeta");
            return -1;
        }
        if (tag == AVB_DESC_TAG_PROPERTY && follow >= 18ULL) {
            const uint8_t *body = aux + pos + 16U;
            uint64_t kl = read_be64(body);
            uint64_t vl = read_be64(body + 8U);
            if (kl <= follow - 18ULL && vl <= follow - 18ULL - kl) {
                const uint8_t *kp = body + 16U;
                const uint8_t *vp = kp + kl + 1U;
                if (kp[kl] == 0U && vp[vl] == 0U) {
                    if (kl == strlen("com.android.build.boot.os_version") &&
                        memcmp(kp, "com.android.build.boot.os_version", (size_t)kl) == 0) {
                        if (out_saw_os) *out_saw_os = 1;
                        if (parse_os_version_prop(vp, (size_t)vl, out_os) != 0) {
                            set_vbh_err(err, err_sz, "invalid com.android.build.boot.os_version");
                            return -1;
                        }
                    } else if (kl == strlen("com.android.build.boot.security_patch") &&
                               memcmp(kp, "com.android.build.boot.security_patch", (size_t)kl) == 0) {
                        if (out_saw_spl) *out_saw_spl = 1;
                        if (parse_sec_patch_prop(vp, (size_t)vl, out_spl) != 0) {
                            set_vbh_err(err, err_sz, "invalid com.android.build.boot.security_patch");
                            return -1;
                        }
                    }
                }
            }
        }
        pos += 16U + (size_t)follow;
    }
    return 0;
}

int pabl_noavb_vbh_compute_slot(unsigned target_slot,
                                uint64_t captured_unix,
                                int require_strict_chain_auth,
                                pabl_noavb_read_slice_fn reader,
                                void *reader_ctx,
                                pabl_noavb_vbh_detail_t *out_detail,
                                char *err, size_t err_sz)
{
    if (err && err_sz) err[0] = '\0';
    if (!reader || !out_detail || target_slot > 1U || captured_unix == 0ULL) {
        set_vbh_err(err, err_sz, "compute_slot: invalid argument");
        return -1;
    }
    memset(out_detail, 0, sizeof(*out_detail));
    out_detail->all_chain_keys_match = 1;
    out_detail->all_hashes_ok = 1;

    const char *ab_suffix = (target_slot == 0U) ? "_a" : "_b";
    uint8_t *top_buf = (uint8_t *)malloc(PABL_AVB_VBMETA_MAX_SIZE);
    uint8_t *chain_buf = (uint8_t *)malloc(PABL_AVB_VBMETA_MAX_SIZE);
    if (!top_buf || !chain_buf) {
        free(top_buf);
        free(chain_buf);
        set_vbh_err(err, err_sz, "compute_slot: out of memory");
        return -1;
    }

    int rc = -1;
    size_t top_len = 0;
    char top_src[64] = {0};
    int top_ovr = 0;
    uint64_t hole_lba = 0ULL;
    uint32_t hole_nlba = 0U;
    if (reader(reader_ctx, "vbmeta", ab_suffix, 1, NULL, 0U,
               top_buf, PABL_AVB_VBMETA_MAX_SIZE, &top_len,
               NULL, NULL, top_src, sizeof(top_src), &top_ovr,
               &hole_lba, &hole_nlba, err, err_sz) != 0) {
        goto done;
    }

    pabl_avb_vbmeta_hdr_t top_hdr;
    if (pabl_avb_parse_vbmeta_header(top_buf, top_len, &top_hdr, err, err_sz) != 0) {
        goto done;
    }
    int top_hash_ok = pabl_avb_verify_vbmeta_hash(top_buf, top_hdr.total_size, &top_hdr);
    if (!top_hash_ok) {
        out_detail->all_hashes_ok = 0;
        if (require_strict_chain_auth) {
            set_vbh_err(err, err_sz, "top vbmeta internal hash mismatch");
            goto done;
        }
    }

    int top_saw_os = 0, top_saw_spl = 0;
    uint32_t top_os_ver = 0U, top_spl = 0U;
    if (inspect_boot_props_in_vbmeta(top_buf, &top_hdr, &top_saw_os, &top_os_ver,
                                     &top_saw_spl, &top_spl, err, err_sz) != 0) {
        goto done;
    }

    int use_sha512 = (int)PablNoAvbAlgIsSha512(top_hdr.algorithm_type);
    pabl_sha256_ctx_t all256;
    pabl_sha512_ctx_t all512;
    pabl_sha256_init(&all256);
    if (use_sha512) {
        pabl_sha512_init(&all512);
    }

    pabl_sha256_update(&all256, top_buf, top_hdr.total_size);
    if (use_sha512) {
        pabl_sha512_update(&all512, top_buf, top_hdr.total_size);
    }

    uint8_t root_sha[32];
    {
        pabl_sha256_ctx_t rctx;
        pabl_sha256_init(&rctx);
        pabl_sha256_update(&rctx, top_buf, top_hdr.total_size);
        pabl_sha256_final(&rctx, root_sha);
    }
    uint8_t oem_pk_sha[32];
    memset(oem_pk_sha, 0, sizeof(oem_pk_sha));
    if (top_hdr.pk_size > 0ULL) {
        const uint8_t *pk = top_buf + PABL_AVB_VBMETA_HEADER_SIZE + top_hdr.auth_size + top_hdr.pk_offset;
        pabl_sha256_ctx_t pctx;
        pabl_sha256_init(&pctx);
        pabl_sha256_update(&pctx, pk, (size_t)top_hdr.pk_size);
        pabl_sha256_final(&pctx, oem_pk_sha);
    }

    pabl_noavb_slice_info_t *s0 = &out_detail->slices[0];
    snprintf(s0->part_name, sizeof(s0->part_name), "vbmeta");
    snprintf(s0->source, sizeof(s0->source), "%s", top_src[0] ? top_src : "vbmeta");
    s0->size = (uint32_t)top_hdr.total_size;
    s0->algorithm_type = (uint8_t)top_hdr.algorithm_type;
    s0->pk_matched = (top_hdr.pk_size > 0ULL || top_hdr.algorithm_type == PABL_AVB_ALG_NONE) ? 1 : 0;
    s0->hash_ok = top_hash_ok;
    s0->used_stock_ovr = top_ovr;
    memcpy(s0->sha256, root_sha, 32U);
    out_detail->slice_count = 1U;

    uint64_t total_size = (uint64_t)top_hdr.total_size;
    int any_stock_ovr = top_ovr ? 1 : 0;
    uint32_t boot_ftr_os = 0U, boot_ftr_spl = 0U;
    uint32_t boot_hdr_os = 0U, boot_hdr_spl = 0U;

    /* Per AOSP avb_slot_verify.c: skip descriptor traversal when VERIFICATION_DISABLED is set. */
    if ((top_hdr.flags & PABL_AVB_VBMETA_FLAG_VERIFICATION_DISABLED) == 0U) {
        const uint8_t *aux = top_buf + PABL_AVB_VBMETA_HEADER_SIZE + top_hdr.auth_size;
        size_t pos = (size_t)top_hdr.desc_offset;
        size_t end = pos + (size_t)top_hdr.desc_size;

        while (pos + 16U <= end) {
            uint64_t tag = read_be64(aux + pos);
            uint64_t follow = read_be64(aux + pos + 8U);
            if ((follow & 7ULL) != 0ULL || follow > (uint64_t)(end - (pos + 16U))) {
                set_vbh_err(err, err_sz, "root vbmeta: descriptor overflow or bad 8-byte alignment");
                goto done;
            }
            if (tag == AVB_DESC_TAG_CHAIN_PARTITION) {
                if (follow < (AVB_CHAIN_DESC_HEADER_SIZE - 16U)) {
                    set_vbh_err(err, err_sz, "root vbmeta: short chain partition descriptor");
                    goto done;
                }
                const uint8_t *desc = aux + pos;
                uint32_t rloc     = read_be32(desc + 16U);
                uint32_t name_len = read_be32(desc + 20U);
                uint32_t pk_len   = read_be32(desc + 24U);
                uint32_t cflags   = read_be32(desc + 28U);
                if (rloc == 0U) {
                    set_vbh_err(err, err_sz, "root vbmeta: chain partition rollback_index_location == 0");
                    goto done;
                }
                if (!valid_slice_name(desc + AVB_CHAIN_DESC_HEADER_SIZE, name_len) ||
                    pk_len == 0U ||
                    (uint64_t)name_len + (uint64_t)pk_len > (follow - (AVB_CHAIN_DESC_HEADER_SIZE - 16U))) {
                    set_vbh_err(err, err_sz, "root vbmeta: invalid chain partition descriptor");
                    goto done;
                }
                if (out_detail->slice_count >= PABL_NO_AVB_VBH_MAX_SLICES) {
                    set_vbh_err(err, err_sz, "root vbmeta: too many chain slices (>%u)",
                                PABL_NO_AVB_VBH_MAX_SLICES);
                    goto done;
                }

                char cname[PABL_NO_AVB_VBH_SLICE_NAME_LEN];
                memcpy(cname, desc + AVB_CHAIN_DESC_HEADER_SIZE, name_len);
                cname[name_len] = '\0';
                const uint8_t *exp_pk = desc + AVB_CHAIN_DESC_HEADER_SIZE + name_len;
                const char *csuf = ((cflags & PABL_AVB_CHAIN_FLAG_DO_NOT_USE_AB) != 0U) ? "" : ab_suffix;

                size_t clen = 0;
                char csrc[64] = {0};
                int covr = 0;
                uint32_t ch_hdr_os = 0U, ch_hdr_spl = 0U;
                char cerr[256] = {0};
                if (reader(reader_ctx, cname, csuf, 0, exp_pk, pk_len,
                           chain_buf, PABL_AVB_VBMETA_MAX_SIZE, &clen,
                           &ch_hdr_os, &ch_hdr_spl,
                           csrc, sizeof(csrc), &covr, NULL, NULL,
                           cerr, sizeof(cerr)) != 0) {
                    set_vbh_err(err, err_sz, "chain %s%s: %s",
                                cname, csuf, cerr[0] ? cerr : "partition not found");
                    goto done;
                }

                pabl_avb_vbmeta_hdr_t chdr;
                if (pabl_avb_parse_vbmeta_header(chain_buf, clen, &chdr, cerr, sizeof(cerr)) != 0) {
                    set_vbh_err(err, err_sz, "chain %s%s: %s", cname, csuf, cerr);
                    goto done;
                }
                /* Per AOSP avb_slot_verify.c: chained vbmeta must have flags == 0. */
                if (chdr.flags != 0U) {
                    set_vbh_err(err, err_sz, "chain %s%s: chained vbmeta has non-zero flags 0x%x",
                                cname, csuf, chdr.flags);
                    goto done;
                }

                int chash_ok = pabl_avb_verify_vbmeta_hash(chain_buf, chdr.total_size, &chdr);
                if (!chash_ok) {
                    out_detail->all_hashes_ok = 0;
                    if (require_strict_chain_auth) {
                        set_vbh_err(err, err_sz, "chain %s%s: internal AVB0 hash mismatch", cname, csuf);
                        goto done;
                    }
                }

                int pk_ok = pabl_avb_vbmeta_matches_pk(chain_buf, chdr.total_size, exp_pk, pk_len);
                if (!pk_ok) {
                    out_detail->all_chain_keys_match = 0;
                    if (require_strict_chain_auth) {
                        set_vbh_err(err, err_sz,
                                    "chain %s%s: public key does not match chain descriptor",
                                    cname, csuf);
                        goto done;
                    }
                }
                if (covr) {
                    any_stock_ovr = 1;
                }

                if (strcmp(cname, "boot") == 0) {
                    int saw_os = 0, saw_spl = 0;
                    if (inspect_boot_props_in_vbmeta(chain_buf, &chdr, &saw_os, &boot_ftr_os,
                                                     &saw_spl, &boot_ftr_spl, err, err_sz) != 0) {
                        goto done;
                    }
                    boot_hdr_os = ch_hdr_os;
                    boot_hdr_spl = ch_hdr_spl;
                }

                if (total_size + chdr.total_size > PABL_NO_AVB_VBH_MAX_SIZE) {
                    set_vbh_err(err, err_sz, "vbmeta chain size overflow");
                    goto done;
                }
                pabl_sha256_update(&all256, chain_buf, chdr.total_size);
                if (use_sha512) {
                    pabl_sha512_update(&all512, chain_buf, chdr.total_size);
                }
                total_size += chdr.total_size;

                pabl_noavb_slice_info_t *si = &out_detail->slices[out_detail->slice_count++];
                snprintf(si->part_name, sizeof(si->part_name), "%s", cname);
                snprintf(si->source, sizeof(si->source), "%s", csrc[0] ? csrc : cname);
                si->size = (uint32_t)chdr.total_size;
                si->algorithm_type = (uint8_t)chdr.algorithm_type;
                si->pk_matched = pk_ok;
                si->hash_ok = chash_ok;
                si->used_stock_ovr = covr;
                {
                    pabl_sha256_ctx_t cctx;
                    pabl_sha256_init(&cctx);
                    pabl_sha256_update(&cctx, chain_buf, chdr.total_size);
                    pabl_sha256_final(&cctx, si->sha256);
                }
            }
            pos += 16U + (size_t)follow;
        }
    }

    /* Resolve OsVersion & SecurityPatch matching stock ABL GetOsVerAndSecPactchLevel():
     * 1) Chained boot AVB0 properties
     * 2) Top-level vbmeta AVB0 properties
     * 3) Boot image header os_version
     */
    uint32_t final_os = boot_ftr_os ? boot_ftr_os : (top_os_ver ? top_os_ver : boot_hdr_os);
    uint32_t final_spl = boot_ftr_spl ? boot_ftr_spl : (top_spl ? top_spl : boot_hdr_spl);

    PABL_NO_AVB_VBH_SLOT_RECORD *rec = &out_detail->record;
    uint16_t rflags = PABL_NO_AVB_VBH_FLAG_VALID;
    if (use_sha512) {
        rflags |= PABL_NO_AVB_VBH_FLAG_SHA512;
    }
    if (out_detail->all_chain_keys_match && out_detail->all_hashes_ok) {
        rflags |= PABL_NO_AVB_VBH_FLAG_CHAIN_OK;
    }
    if ((top_hdr.flags & PABL_AVB_VBMETA_FLAG_HASHTREE_DISABLED) != 0U) {
        rflags |= PABL_NO_AVB_VBH_FLAG_HT_DISABLED;
    }
    if ((top_hdr.flags & PABL_AVB_VBMETA_FLAG_VERIFICATION_DISABLED) != 0U) {
        rflags |= PABL_NO_AVB_VBH_FLAG_VER_DISABLED;
    }
    if (any_stock_ovr) {
        rflags |= PABL_NO_AVB_VBH_FLAG_STOCK_OVR;
    }

    rec->Flags = rflags;
    rec->TargetSlot = (uint8_t)target_slot;
    rec->AlgorithmType = (uint8_t)top_hdr.algorithm_type;
    rec->TopVbmetaFlags = top_hdr.flags;
    rec->OsVersion = final_os;
    rec->SecurityPatch = final_spl;
    rec->SliceCount = (uint32_t)out_detail->slice_count;
    rec->VbhSize = (uint32_t)total_size;
    rec->CapturedUnixTime = captured_unix;
    rec->VbmetaHoleFirstLba = hole_lba;
    rec->VbmetaHoleNumLbas = hole_nlba;
    pabl_sha256_final(&all256, rec->VbhSha256);
    if (use_sha512) {
        pabl_sha512_final(&all512, rec->CmdlineDigest);
    } else {
        memcpy(rec->CmdlineDigest, rec->VbhSha256, 32U);
    }
    memcpy(rec->RootDigest, root_sha, 32U);
    memcpy(rec->OemPkSha256, oem_pk_sha, 32U);

    for (size_t i = 0; i < out_detail->slice_count; i++) {
        rec->SliceSizes[i] = out_detail->slices[i].size;
        snprintf(rec->SliceNames[i], sizeof(rec->SliceNames[i]), "%s",
                 out_detail->slices[i].part_name);
    }

    const char *why = PablNoAvbVbhValidateSlotRecord(rec, (uint8_t)target_slot);
    if (why != NULL) {
        set_vbh_err(err, err_sz, "captured slot record invalid: %s", why);
        goto done;
    }

    rc = 0;
done:
    free(top_buf);
    free(chain_buf);
    if (rc != 0) {
        memset(out_detail, 0, sizeof(*out_detail));
    }
    return rc;
}

typedef struct {
    int                     root_fd;
    int                     boot_fd;
    pabl_noavb_open_part_fn open_part;
    void                   *user_ctx;
} fd_capture_wrap_t;

static int fd_capture_reader(void *vctx,
                             const char *part_name,
                             const char *slot_suffix,
                             int is_top_vbmeta,
                             const uint8_t *expected_pk,
                             size_t expected_pk_len,
                             uint8_t *out_vbm,
                             size_t max_vbm,
                             size_t *out_vbm_len,
                             uint32_t *out_boot_hdr_os_ver,
                             uint32_t *out_boot_hdr_spl,
                             char *out_source,
                             size_t out_source_sz,
                             int *out_used_stock_ovr,
                             uint64_t *out_hole_first_lba,
                             uint32_t *out_hole_num_lbas,
                             char *err,
                             size_t err_sz)
{
    (void)expected_pk;
    (void)expected_pk_len;
    if (out_used_stock_ovr) *out_used_stock_ovr = 0;
    if (out_hole_first_lba) *out_hole_first_lba = 0ULL;
    if (out_hole_num_lbas) *out_hole_num_lbas = 0U;

    fd_capture_wrap_t *w = (fd_capture_wrap_t *)vctx;
    int look_for_footer = (strncmp(part_name, "vbmeta", 6) != 0) ? 1 : 0;

    if (is_top_vbmeta) {
        if (out_source && out_source_sz) snprintf(out_source, out_source_sz, "fd:vbmeta");
        return pabl_avb_extract_vbmeta_from_fd(w->root_fd, 0, out_vbm, max_vbm,
                                               out_vbm_len, NULL, NULL, err, err_sz);
    }
    if (strcmp(part_name, "boot") == 0 && w->boot_fd >= 0) {
        if (out_source && out_source_sz) snprintf(out_source, out_source_sz, "fd:boot");
        return pabl_avb_extract_vbmeta_from_fd(w->boot_fd, 1, out_vbm, max_vbm,
                                               out_vbm_len, out_boot_hdr_os_ver,
                                               out_boot_hdr_spl, err, err_sz);
    }

    if (!w->open_part) {
        set_vbh_err(err, err_sz, "no partition resolver provided");
        return -1;
    }
    char path[PATH_MAX] = {0};
    if (w->open_part(w->user_ctx, part_name, slot_suffix, path, sizeof(path)) != 0) {
        set_vbh_err(err, err_sz, "partition not found");
        return -1;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        set_vbh_err(err, err_sz, "open %s failed: %s", path, strerror(errno));
        return -1;
    }
    int rc = pabl_avb_extract_vbmeta_from_fd(fd, look_for_footer, out_vbm, max_vbm,
                                             out_vbm_len, out_boot_hdr_os_ver,
                                             out_boot_hdr_spl, err, err_sz);
    close(fd);
    if (rc == 0 && out_source && out_source_sz) {
        snprintf(out_source, out_source_sz, "path:%s%s", part_name, slot_suffix ? slot_suffix : "");
    }
    return rc;
}

int pabl_noavb_vbh_capture(int root_fd, int boot_fd, unsigned target_slot,
                           uint64_t captured_unix,
                           pabl_noavb_open_part_fn open_part, void *ctx,
                           PABL_NO_AVB_VBH_SLOT_RECORD *out,
                           char *err, size_t err_sz)
{
    if (!out || root_fd < 0 || target_slot > 1U || captured_unix == 0ULL) {
        set_vbh_err(err, err_sz, "capture: invalid argument");
        return -1;
    }
    memset(out, 0, sizeof(*out));

    fd_capture_wrap_t wrap = {
        .root_fd = root_fd,
        .boot_fd = boot_fd,
        .open_part = open_part,
        .user_ctx = ctx,
    };
    pabl_noavb_vbh_detail_t detail;
    if (pabl_noavb_vbh_compute_slot(target_slot, captured_unix, 1 /* strict chain auth */,
                                    fd_capture_reader, &wrap, &detail, err, err_sz) != 0) {
        return -1;
    }
    *out = detail.record;
    return 0;
}
