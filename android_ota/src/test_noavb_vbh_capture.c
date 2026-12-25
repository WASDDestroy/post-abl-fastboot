#define _GNU_SOURCE
#define PABL_HOST_BUILD 1
#include "common.h"
#include "noavb_vbh_capture.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;
#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        failures++; \
    } \
} while (0)

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v);
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static void put_be64(uint8_t *p, uint64_t v)
{
    put_be32(p, (uint32_t)(v >> 32));
    put_be32(p + 4U, (uint32_t)v);
}

static size_t align8(size_t n)  { return (n + 7U) & ~7U; }
static size_t align64(size_t n) { return (n + 63U) & ~63U; }

static size_t append_prop_desc(uint8_t *dst, const char *key, const char *val)
{
    size_t kl = strlen(key), vl = strlen(val);
    size_t follow = align8(16U + kl + 1U + vl + 1U);
    memset(dst, 0, 16U + follow);
    put_be64(dst + 0U, 0ULL);
    put_be64(dst + 8U, (uint64_t)follow);
    put_be64(dst + 16U, (uint64_t)kl);
    put_be64(dst + 24U, (uint64_t)vl);
    memcpy(dst + 32U, key, kl + 1U);
    memcpy(dst + 32U + kl + 1U, val, vl + 1U);
    return 16U + follow;
}

static size_t append_chain_desc(uint8_t *dst, uint32_t rloc, const char *name,
                                const uint8_t *pk, uint32_t pk_len, uint32_t flags)
{
    size_t nl = strlen(name);
    size_t follow = align8((92U - 16U) + nl + pk_len);
    memset(dst, 0, 16U + follow);
    put_be64(dst + 0U, 4ULL);
    put_be64(dst + 8U, (uint64_t)follow);
    put_be32(dst + 16U, rloc);
    put_be32(dst + 20U, (uint32_t)nl);
    put_be32(dst + 24U, pk_len);
    put_be32(dst + 28U, flags);
    memcpy(dst + 92U, name, nl);
    memcpy(dst + 92U + nl, pk, pk_len);
    return 16U + follow;
}

static size_t build_signed_vbmeta(uint8_t *out, uint32_t alg, uint32_t flags,
                                  const uint8_t *pk, size_t pk_len,
                                  const uint8_t *descs, size_t descs_len)
{
    size_t hash_sz = (alg == PABL_AVB_ALG_NONE) ? 0U : (PablNoAvbAlgIsSha512(alg) ? 64U : 32U);
    size_t sig_sz = (alg == PABL_AVB_ALG_NONE) ? 0U : 256U;
    size_t auth_sz = align64(hash_sz + sig_sz);
    size_t aux_sz = align64(descs_len + pk_len);
    size_t total = 256U + auth_sz + aux_sz;

    memset(out, 0, total);
    memcpy(out, "AVB0", 4U);
    put_be32(out + 4U, 1U); /* AVB_VERSION_MAJOR == 1 */
    put_be32(out + 8U, 2U);
    put_be64(out + 12U, (uint64_t)auth_sz);
    put_be64(out + 20U, (uint64_t)aux_sz);
    put_be32(out + 28U, alg);
    put_be64(out + 32U, 0ULL);
    put_be64(out + 40U, (uint64_t)hash_sz);
    put_be64(out + 48U, (uint64_t)hash_sz);
    put_be64(out + 56U, (uint64_t)sig_sz);
    put_be64(out + 64U, (uint64_t)descs_len);
    put_be64(out + 72U, (uint64_t)pk_len);
    put_be64(out + 96U, 0ULL);
    put_be64(out + 104U, (uint64_t)descs_len);
    put_be32(out + 120U, flags);

    uint8_t *auth = out + 256U;
    uint8_t *aux = auth + auth_sz;
    if (descs_len > 0U) memcpy(aux, descs, descs_len);
    if (pk_len > 0U) memcpy(aux + descs_len, pk, pk_len);

    if (alg != PABL_AVB_ALG_NONE) {
        if (PablNoAvbAlgIsSha512(alg)) {
            pabl_sha512_ctx_t ctx;
            pabl_sha512_init(&ctx);
            pabl_sha512_update(&ctx, out, 256U);
            pabl_sha512_update(&ctx, aux, aux_sz);
            pabl_sha512_final(&ctx, auth);
        } else {
            pabl_sha256_ctx_t ctx;
            pabl_sha256_init(&ctx);
            pabl_sha256_update(&ctx, out, 256U);
            pabl_sha256_update(&ctx, aux, aux_sz);
            pabl_sha256_final(&ctx, auth);
        }
        for (size_t i = 0; i < sig_sz; i++) {
            auth[hash_sz + i] = (uint8_t)(0xC0U + (i & 0x3FU));
        }
    }
    return total;
}

/* Wraps an AVB0 slice inside a real Android partition image with ANDROID! header + AVBf footer
 * (models real boot.img / recovery.img where AVB0 is at the tail, NOT offset 0). */
static size_t wrap_footer_partition_img(uint8_t *out, size_t part_size,
                                        const uint8_t *vbm, size_t vbm_len,
                                        uint32_t hdr_os_raw)
{
    memset(out, 0, part_size);
    memcpy(out, "ANDROID!", 8U);
    put_le32(out + 8U, 4096U);
    put_le32(out + 40U, 4U); /* boot header v4 */
    put_le32(out + 44U, hdr_os_raw);
    size_t vb_off = 8192U;
    memcpy(out + vb_off, vbm, vbm_len);
    uint8_t *ftr = out + part_size - 64U;
    memcpy(ftr, "AVBf", 4U);
    put_be32(ftr + 4U, 1U);
    put_be64(ftr + 12U, vb_off);
    put_be64(ftr + 20U, vb_off);
    put_be64(ftr + 28U, (uint64_t)vbm_len);
    return part_size;
}

static int make_temp_file(const void *buf, size_t len, char out_path[64])
{
    snprintf(out_path, 64, "/tmp/pabl-vbh-test-XXXXXX");
    int fd = mkstemp(out_path);
    if (fd < 0) return -1;
    if (write(fd, buf, len) != (ssize_t)len) {
        close(fd);
        unlink(out_path);
        return -1;
    }
    lseek(fd, 0, SEEK_SET);
    return fd;
}

typedef struct {
    char recovery_a_path[64];
    char recovery_noab_path[64];
    char system_a_path[64];
    unsigned calls;
} open_ctx_t;

static int stub_open(void *vctx, const char *name, const char *suffix, char *out, size_t out_sz)
{
    open_ctx_t *c = (open_ctx_t *)vctx;
    c->calls++;
    char full[64];
    snprintf(full, sizeof(full), "%s%s", name, suffix ? suffix : "");
    if (strcmp(full, "recovery_a") == 0 || strcmp(full, "recovery_b") == 0) {
        if (!c->recovery_a_path[0]) return -1;
        snprintf(out, out_sz, "%s", c->recovery_a_path);
        return 0;
    }
    if (strcmp(full, "recovery") == 0) {
        if (!c->recovery_noab_path[0]) return -1;
        snprintf(out, out_sz, "%s", c->recovery_noab_path);
        return 0;
    }
    if (strcmp(full, "vbmeta_system_a") == 0 || strcmp(full, "vbmeta_system_b") == 0) {
        if (!c->system_a_path[0]) return -1;
        snprintf(out, out_sz, "%s", c->system_a_path);
        return 0;
    }
    return -1;
}

static void test_sha512_and_store_records(void)
{
    pabl_sha512_ctx_t s512;
    uint8_t d512[64];
    char hex512[129];
    pabl_sha512_init(&s512);
    pabl_sha512_update(&s512, "abc", 3U);
    pabl_sha512_final(&s512, d512);
    pabl_sha512_hex(d512, hex512);
    CHECK(strcmp(hex512,
        "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a"
        "2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f") == 0);

    /* PVH2 dual-slot store validation & CRC check */
    PABL_NO_AVB_VBH_STORE store;
    memset(&store, 0, sizeof(store));
    store.UpdatedUnixTime = 1798099200ULL;
    store.Slots[0].Flags = PABL_NO_AVB_VBH_FLAG_VALID | PABL_NO_AVB_VBH_FLAG_CHAIN_OK;
    store.Slots[0].TargetSlot = 0U;
    store.Slots[0].AlgorithmType = PABL_AVB_ALG_SHA256_RSA4096;
    store.Slots[0].OsVersion = 0x3c000U;
    store.Slots[0].SecurityPatch = 0x2996U;
    store.Slots[0].SliceCount = 2U;
    store.Slots[0].VbhSize = 4096U + 2048U;
    store.Slots[0].CapturedUnixTime = 1798099200ULL;
    memset(store.Slots[0].VbhSha256, 0x11, 32U);
    memset(store.Slots[0].CmdlineDigest, 0x11, 32U);
    memset(store.Slots[0].RootDigest, 0x22, 32U);
    store.Slots[0].SliceSizes[0] = 4096U;
    store.Slots[0].SliceSizes[1] = 2048U;
    strcpy(store.Slots[0].SliceNames[0], "vbmeta");
    strcpy(store.Slots[0].SliceNames[1], "boot");
    PablNoAvbVbhSealStore(&store);
    CHECK(PablNoAvbVbhValidateStore(&store) == NULL);

    uint8_t blk[PABL_NO_AVB_VBH_MISC_BLOCK_SIZE];
    memset(blk, 0, sizeof(blk));
    const char *why = NULL;
    PABL_NO_AVB_VBH_STORE parsed;
    CHECK(PablNoAvbVbhParseBlock(blk, sizeof(blk), &parsed, &why) == PABL_NO_AVB_VBH_STATE_EMPTY);

    memcpy(blk, &store, sizeof(store));
    CHECK(PablNoAvbVbhParseBlock(blk, sizeof(blk), &parsed, &why) == PABL_NO_AVB_VBH_STATE_VALID);
    CHECK((parsed.Flags & PABL_NO_AVB_STORE_FLAG_SLOT_A) != 0U);
    blk[24] ^= 0x01U;
    CHECK(PablNoAvbVbhParseBlock(blk, sizeof(blk), &parsed, &why) == PABL_NO_AVB_VBH_STATE_CORRUPT);

    /* Legacy PVH1 v1 record transparent upgrade */
    PABL_NO_AVB_VBH_RECORD_V1 v1;
    memset(&v1, 0, sizeof(v1));
    v1.Magic = PABL_NO_AVB_VBH_RECORD_V1_MAGIC;
    v1.Version = PABL_NO_AVB_VBH_RECORD_V1_VERSION;
    v1.Flags = PABL_NO_AVB_VBH_FLAG_VALID;
    v1.TargetSlot = 1U;
    v1.OsVersion = 0x3c000U;
    v1.SecurityPatch = 0x9abU;
    v1.SliceCount = 2U;
    v1.VbhSize = 1024U;
    v1.CapturedUnixTime = 1798099200ULL;
    memset(v1.VbhDigest, 0x44, 32U);
    memset(v1.RootDigest, 0x55, 32U);
    v1.SliceSizes[0] = 512U;
    v1.SliceSizes[1] = 512U;
    strcpy(v1.SliceNames[0], "vbmeta");
    strcpy(v1.SliceNames[1], "boot");
    v1.Crc32 = PablNoAvbVbhCrc32(0U, &v1, offsetof(PABL_NO_AVB_VBH_RECORD_V1, Crc32));
    memset(blk, 0, sizeof(blk));
    memcpy(blk, &v1, sizeof(v1));
    CHECK(PablNoAvbVbhParseBlock(blk, sizeof(blk), &parsed, &why) == PABL_NO_AVB_VBH_STATE_VALID);
    CHECK((parsed.Slots[1].Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U);
    CHECK(memcmp(parsed.Slots[1].VbhSha256, v1.VbhDigest, 32U) == 0);
}

static void test_standard_libavb_chain_and_modes(void)
{
    uint8_t pk_top[64], pk_boot[64], pk_rec[64], pk_sys[64], pk_wrong[64];
    for (size_t i = 0; i < 64U; i++) {
        pk_top[i]   = (uint8_t)(0x10U + i);
        pk_boot[i]  = (uint8_t)(0x30U + i);
        pk_rec[i]   = (uint8_t)(0x50U + i);
        pk_sys[i]   = (uint8_t)(0x70U + i);
        pk_wrong[i] = (uint8_t)(0x90U + i);
    }

    uint8_t boot_descs[256];
    size_t boot_dlen = 0;
    boot_dlen += append_prop_desc(boot_descs + boot_dlen, "com.android.build.boot.os_version", "15");
    boot_dlen += append_prop_desc(boot_descs + boot_dlen, "com.android.build.boot.security_patch", "2026-11-01");

    uint8_t vbm_boot[4096], vbm_rec[4096], vbm_sys[4096], vbm_top[8192];
    size_t len_boot = build_signed_vbmeta(vbm_boot, PABL_AVB_ALG_SHA256_RSA4096, 0U, pk_boot, sizeof(pk_boot), boot_descs, boot_dlen);
    size_t len_rec  = build_signed_vbmeta(vbm_rec,  PABL_AVB_ALG_SHA256_RSA4096, 0U, pk_rec,  sizeof(pk_rec),  NULL, 0U);
    size_t len_sys  = build_signed_vbmeta(vbm_sys,  PABL_AVB_ALG_SHA256_RSA4096, 0U, pk_sys,  sizeof(pk_sys),  NULL, 0U);

    uint8_t top_descs[1024];
    size_t top_dlen = 0;
    top_dlen += append_chain_desc(top_descs + top_dlen, 3U, "boot", pk_boot, sizeof(pk_boot), 0U);
    top_dlen += append_chain_desc(top_descs + top_dlen, 1U, "recovery", pk_rec, sizeof(pk_rec), 0U);
    top_dlen += append_chain_desc(top_descs + top_dlen, 2U, "vbmeta_system", pk_sys, sizeof(pk_sys), 0U);
    size_t len_top = build_signed_vbmeta(vbm_top, PABL_AVB_ALG_SHA256_RSA4096, 0U, pk_top, sizeof(pk_top), top_descs, top_dlen);

    /* Both boot AND recovery are real footer-backed ANDROID! images (NOT offset-0 AVB0!),
     * while vbmeta and vbmeta_system are offset-0 vbmeta partitions. */
    uint8_t boot_img[32768], rec_img[32768], sys_part[16384];
    wrap_footer_partition_img(boot_img, sizeof(boot_img), vbm_boot, len_boot, 0U);
    wrap_footer_partition_img(rec_img, sizeof(rec_img), vbm_rec, len_rec, 0U);
    memset(sys_part, 0xAA, sizeof(sys_part));
    memcpy(sys_part, vbm_sys, len_sys); /* trailing padding after exact vbmeta_size must be ignored */

    char p_top[64] = {0}, p_boot[64] = {0}, p_rec[64] = {0}, p_sys[64] = {0};
    int rfd = make_temp_file(vbm_top, len_top, p_top);
    int bfd = make_temp_file(boot_img, sizeof(boot_img), p_boot);
    int cfd = make_temp_file(rec_img, sizeof(rec_img), p_rec);
    int sfd = make_temp_file(sys_part, sizeof(sys_part), p_sys);
    CHECK(rfd >= 0 && bfd >= 0 && cfd >= 0 && sfd >= 0);

    open_ctx_t octx;
    memset(&octx, 0, sizeof(octx));
    snprintf(octx.recovery_a_path, sizeof(octx.recovery_a_path), "%s", p_rec);
    snprintf(octx.system_a_path, sizeof(octx.system_a_path), "%s", p_sys);

    PABL_NO_AVB_VBH_SLOT_RECORD out;
    char err[256] = {0};
    int rc = pabl_noavb_vbh_capture(rfd, bfd, 0U, 1798099200ULL, stub_open, &octx, &out, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "capture failed: %s\n", err);
    CHECK(rc == 0);
    CHECK(out.SliceCount == 4U);
    CHECK(out.VbhSize == (uint32_t)(len_top + len_boot + len_rec + len_sys));
    CHECK(out.OsVersion == 0x3c000U && out.SecurityPatch == 0x9abU);
    CHECK((out.Flags & (PABL_NO_AVB_VBH_FLAG_VALID | PABL_NO_AVB_VBH_FLAG_CHAIN_OK)) ==
          (PABL_NO_AVB_VBH_FLAG_VALID | PABL_NO_AVB_VBH_FLAG_CHAIN_OK));

    uint8_t exp256[32];
    {
        pabl_sha256_ctx_t s;
        pabl_sha256_init(&s);
        pabl_sha256_update(&s, vbm_top, len_top);
        pabl_sha256_update(&s, vbm_boot, len_boot);
        pabl_sha256_update(&s, vbm_rec, len_rec);
        pabl_sha256_update(&s, vbm_sys, len_sys);
        pabl_sha256_final(&s, exp256);
    }
    CHECK(memcmp(out.VbhSha256, exp256, 32U) == 0);
    CHECK(memcmp(out.CmdlineDigest, exp256, 32U) == 0);

    /* SHA-512 top-level + DO_NOT_USE_AB on recovery + HASHTREE_DISABLED */
    uint8_t top_descs512[1024];
    size_t dlen512 = 0;
    dlen512 += append_chain_desc(top_descs512 + dlen512, 3U, "boot", pk_boot, sizeof(pk_boot), 0U);
    dlen512 += append_chain_desc(top_descs512 + dlen512, 1U, "recovery", pk_rec, sizeof(pk_rec), PABL_AVB_CHAIN_FLAG_DO_NOT_USE_AB);
    dlen512 += append_chain_desc(top_descs512 + dlen512, 2U, "vbmeta_system", pk_sys, sizeof(pk_sys), 0U);
    uint8_t vbm_top512[8192];
    size_t len_top512 = build_signed_vbmeta(vbm_top512, PABL_AVB_ALG_SHA512_RSA4096,
                                            PABL_AVB_VBMETA_FLAG_HASHTREE_DISABLED,
                                            pk_top, sizeof(pk_top), top_descs512, dlen512);
    char p_top512[64] = {0};
    int rfd512 = make_temp_file(vbm_top512, len_top512, p_top512);
    octx.recovery_a_path[0] = '\0'; /* must NOT look up recovery_b when DO_NOT_USE_AB is set! */
    snprintf(octx.recovery_noab_path, sizeof(octx.recovery_noab_path), "%s", p_rec);
    rc = pabl_noavb_vbh_capture(rfd512, bfd, 1U, 1798099201ULL, stub_open, &octx, &out, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "sha512 capture failed: %s\n", err);
    CHECK(rc == 0);
    CHECK((out.Flags & PABL_NO_AVB_VBH_FLAG_SHA512) != 0U);
    CHECK((out.Flags & PABL_NO_AVB_VBH_FLAG_HT_DISABLED) != 0U);
    {
        pabl_sha256_ctx_t c256; uint8_t e256[32];
        pabl_sha512_ctx_t c512; uint8_t e512[64];
        pabl_sha256_init(&c256); pabl_sha512_init(&c512);
        pabl_sha256_update(&c256, vbm_top512, len_top512); pabl_sha512_update(&c512, vbm_top512, len_top512);
        pabl_sha256_update(&c256, vbm_boot, len_boot);     pabl_sha512_update(&c512, vbm_boot, len_boot);
        pabl_sha256_update(&c256, vbm_rec, len_rec);       pabl_sha512_update(&c512, vbm_rec, len_rec);
        pabl_sha256_update(&c256, vbm_sys, len_sys);       pabl_sha512_update(&c512, vbm_sys, len_sys);
        pabl_sha256_final(&c256, e256); pabl_sha512_final(&c512, e512);
        CHECK(memcmp(out.VbhSha256, e256, 32U) == 0);
        CHECK(memcmp(out.CmdlineDigest, e512, 64U) == 0);
    }

    /* VERIFICATION_DISABLED hashes ONLY top-level vbmeta */
    uint8_t vbm_verdis[8192];
    size_t len_verdis = build_signed_vbmeta(vbm_verdis, PABL_AVB_ALG_SHA256_RSA4096,
                                            PABL_AVB_VBMETA_FLAG_VERIFICATION_DISABLED,
                                            pk_top, sizeof(pk_top), top_descs, top_dlen);
    char p_verdis[64] = {0};
    int rfd_vd = make_temp_file(vbm_verdis, len_verdis, p_verdis);
    octx.calls = 0;
    rc = pabl_noavb_vbh_capture(rfd_vd, bfd, 0U, 1798099202ULL, stub_open, &octx, &out, err, sizeof(err));
    CHECK(rc == 0 && octx.calls == 0 && out.SliceCount == 1U && out.VbhSize == (uint32_t)len_verdis);
    CHECK((out.Flags & PABL_NO_AVB_VBH_FLAG_VER_DISABLED) != 0U);

    /* Reject mismatched public key on chained partition (e.g. TWRP without stock backup) */
    uint8_t vbm_bad_rec[4096], bad_rec_img[32768];
    size_t len_bad_rec = build_signed_vbmeta(vbm_bad_rec, PABL_AVB_ALG_SHA256_RSA4096, 0U, pk_wrong, sizeof(pk_wrong), NULL, 0U);
    wrap_footer_partition_img(bad_rec_img, sizeof(bad_rec_img), vbm_bad_rec, len_bad_rec, 0U);
    char p_bad_rec[64] = {0};
    int bad_cfd = make_temp_file(bad_rec_img, sizeof(bad_rec_img), p_bad_rec);
    snprintf(octx.recovery_a_path, sizeof(octx.recovery_a_path), "%s", p_bad_rec);
    rc = pabl_noavb_vbh_capture(rfd, bfd, 0U, 1798099203ULL, stub_open, &octx, &out, err, sizeof(err));
    CHECK(rc != 0);

    /* PABL-FB TrailingBoot PABT container extraction */
    {
        size_t tb_sz = (size_t)PABL_BOOT_PAYLOAD_OFFSET + sizeof(boot_img);
        uint8_t *tb = (uint8_t *)calloc(1, tb_sz);
        CHECK(tb != NULL);
        memcpy(tb, "ANDROID!", 8U);
        memcpy(tb + PABL_BOOT_PAYLOAD_OFFSET, boot_img, sizeof(boot_img));
        pabl_trailing_boot_meta_t meta;
        memset(&meta, 0, sizeof(meta));
        meta.magic = PABL_TRAILING_BOOT_MAGIC;
        meta.version = PABL_TRAILING_BOOT_VERSION;
        meta.header_size = sizeof(meta);
        meta.payload_offset = PABL_BOOT_PAYLOAD_OFFSET;
        meta.payload_size = sizeof(boot_img);
        meta.header_version = 4U;
        meta.flags = PABL_TB_FLAG_AVB_COMPACTED | PABL_TB_FLAG_LOSSLESS_AVB;
        meta.payload_crc32 = pabl_crc32_update(0U, boot_img, sizeof(boot_img));
        meta.meta_crc32 = pabl_crc32_update(0U, &meta, offsetof(pabl_trailing_boot_meta_t, meta_crc32));
        memcpy(tb + PABL_BOOT_META_OFFSET, &meta, sizeof(meta));

        char p_tb[64] = {0};
        int tbfd = make_temp_file(tb, tb_sz, p_tb);
        snprintf(octx.recovery_a_path, sizeof(octx.recovery_a_path), "%s", p_rec);
        rc = pabl_noavb_vbh_capture(rfd, tbfd, 0U, 1798099204ULL, stub_open, &octx, &out, err, sizeof(err));
        CHECK(rc == 0 && memcmp(out.VbhSha256, exp256, 32U) == 0);
        close(tbfd);
        unlink(p_tb);
        free(tb);
    }

    close(rfd); close(bfd); close(cfd); close(sfd);
    close(rfd512); close(rfd_vd); close(bad_cfd);
    unlink(p_top); unlink(p_boot); unlink(p_rec); unlink(p_sys);
    unlink(p_top512); unlink(p_verdis); unlink(p_bad_rec);
}

int main(void)
{
    test_sha512_and_store_records();
    test_standard_libavb_chain_and_modes();
    if (failures) {
        fprintf(stderr, "%d VBH capture test(s) failed\n", failures);
        return 1;
    }
    printf("noavb_vbh_capture tests: ALL PASSED\n");
    return 0;
}
