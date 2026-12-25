#define PABL_HOST_BUILD 1
#include "common.h"
#include "noavb_vbh_capture.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static void put_be32(uint8_t *p, uint32_t v) { p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16); p[2]=(uint8_t)(v>>8); p[3]=(uint8_t)v; }
static void put_be64(uint8_t *p, uint64_t v) { put_be32(p, (uint32_t)(v>>32)); put_be32(p+4, (uint32_t)v); }

static size_t append_chain(uint8_t *aux, size_t off, const char *name, uint32_t pk_seed)
{
    size_t nl = strlen(name), pklen = 8;
    size_t follow = 76 + nl + pklen;
    memset(aux + off, 0, 16 + follow);
    put_be64(aux + off, 4);
    put_be64(aux + off + 8, follow);
    uint8_t *b = aux + off + 16;
    put_be32(b + 4, (uint32_t)nl);
    put_be32(b + 8, (uint32_t)pklen);
    memcpy(b + 76, name, nl);
    for (size_t i = 0; i < pklen; i++) b[76 + nl + i] = (uint8_t)(pk_seed + i);
    return off + 16 + follow;
}

static size_t append_prop(uint8_t *aux, size_t off, const char *key, const char *val)
{
    size_t kl = strlen(key), vl = strlen(val);
    size_t follow = 16 + kl + 1 + vl + 1;
    memset(aux + off, 0, 16 + follow);
    put_be64(aux + off, 0);
    put_be64(aux + off + 8, follow);
    uint8_t *b = aux + off + 16;
    put_be64(b, kl);
    put_be64(b + 8, vl);
    memcpy(b + 16, key, kl);
    b[16 + kl] = 0;
    memcpy(b + 17 + kl, val, vl);
    b[17 + kl + vl] = 0;
    return off + 16 + follow;
}

static size_t make_root(uint8_t *buf, size_t total, int mode)
{
    memset(buf, 0xA5, total);
    memset(buf, 0, 256);
    memcpy(buf, "AVB0", 4);
    put_be32(buf + 4, 2);
    put_be64(buf + 12, 0);
    put_be64(buf + 20, total - 256);
    put_be64(buf + 96, 0);
    uint8_t *aux = buf + 256;
    memset(aux, 0, total - 256);
    size_t off = 0;
    off = append_chain(aux, off, "boot", 0x10);
    if (mode == 0) {
        off = append_chain(aux, off, "recovery", 0x20);
        off = append_chain(aux, off, "vbmeta_system", 0x30);
        off = append_prop(aux, off, "com.android.build.vendor.fingerprint", "Xiaomi/dada/dada:15/AQ3A.250226.002/OS4.0.5.0.XOCCN:user/release-keys");
        put_be64(buf + 104, off);
    } else {
        off = append_chain(aux, off, "vendor_boot", 0x20);
        off = append_chain(aux, off, "vbmeta_system", 0x30);
        put_be64(buf + 104, off);
    }
    return off;
}

static size_t make_chain(uint8_t *buf, uint32_t seed)
{
    memset(buf, 0, 512);
    memcpy(buf, "AVB0", 4);
    put_be32(buf + 4, 2);
    put_be64(buf + 12, 0);
    put_be64(buf + 20, 256);
    put_be64(buf + 96, 0);
    put_be64(buf + 104, 0);
    /* Distinct, deterministic non-header content models a signed VBMeta body. */
    for (size_t i = 256; i < 512; i++) buf[i] = (uint8_t)(seed + (uint32_t)i);
    return 512;
}

static size_t make_boot(uint8_t *buf, size_t buf_cap, int good_props)
{
    size_t blen = 4096 + 1024 + 64;
    memset(buf, 0x5A, buf_cap);
    uint8_t *v = buf + 4096;
    memset(v, 0, 1024);
    memcpy(v, "AVB0", 4);
    put_be32(v + 4, 2);
    put_be64(v + 12, 0);
    put_be64(v + 20, 768);
    put_be64(v + 96, 0);
    size_t off = 0;
    uint8_t *aux = v + 256;
    memset(aux, 0, 768);
    if (good_props) {
        off = append_prop(aux, off, "com.android.build.boot.os_version", "15");
        off = append_prop(aux, off, "com.android.build.boot.security_patch", "2026-11-01");
        off = append_prop(aux, off, "com.android.build.boot.fingerprint", "Xiaomi/dada/dada:15/AQ3A.250226.002/OS4.0.5.0.XOCCN:user/release-keys");
    } else {
        off = append_prop(aux, off, "com.android.build.boot.os_version", "15");
        off = append_prop(aux, off, "com.android.build.boot.security_patch", "2026-11-bad");
    }
    put_be64(v + 104, off);
    uint8_t *ftr = buf + 4096 + 1024;
    memset(ftr, 0, 64);
    memcpy(ftr, "AVBf", 4);
    put_be32(ftr + 4, 1);
    put_be32(ftr + 8, 4096);
    put_be64(ftr + 12, 5120);
    put_be64(ftr + 20, 4096);
    put_be64(ftr + 28, 1024);
    return blen;
}

static int make_temp(const void *buf, size_t len)
{
    char path[] = "/tmp/pabl-vbh-test-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) return -1;
    unlink(path);
    if (write(fd, buf, len) != (ssize_t)len) { close(fd); return -1; }
    return fd;
}

typedef struct { char recovery_path[256]; char system_path[256]; unsigned unknown_calls; } open_ctx_t;

static int stub_open(void *vctx, const char *name, char *out, size_t out_sz)
{
    open_ctx_t *c = (open_ctx_t *)vctx;
    if (strcmp(name, "recovery") == 0) { snprintf(out, out_sz, "%s", c->recovery_path); return 0; }
    if (strcmp(name, "vbmeta_system") == 0) { snprintf(out, out_sz, "%s", c->system_path); return 0; }
    c->unknown_calls++;
    return -1;
}

static void sha_all(const uint8_t *a, size_t an, const uint8_t *b, size_t bn,
                    const uint8_t *c, size_t cn, const uint8_t *d, size_t dn, uint8_t out[32])
{
    pabl_sha256_ctx_t s;
    pabl_sha256_init(&s);
    pabl_sha256_update(&s, a, an);
    pabl_sha256_update(&s, b, bn);
    pabl_sha256_update(&s, c, cn);
    pabl_sha256_update(&s, d, dn);
    pabl_sha256_final(&s, out);
}

static void test_record_validation(void)
{
    PABL_NO_AVB_VBH_RECORD r;
    memset(&r, 0, sizeof(r));
    r.OsVersion = 0x3c000;
    r.SecurityPatch = 0x9ab;
    r.SliceCount = 1;
    r.VbhSize = 32;
    r.CapturedUnixTime = 1798099200ULL;
    memset(r.VbhDigest, 0x11, 32);
    memset(r.RootDigest, 0x22, 32);
    r.SliceSizes[0] = 32;
    strcpy(r.SliceNames[0], "vbmeta");
    PablNoAvbVbhSealRecord(&r);
    CHECK(PablNoAvbVbhValidateRecord(&r) == NULL);
    r.VbhDigest[7] ^= 1;
    CHECK(PablNoAvbVbhValidateRecord(&r) != NULL);
    r.VbhDigest[7] ^= 1;
    r.Crc32 ^= 1;
    CHECK(PablNoAvbVbhValidateRecord(&r) != NULL);
    PablNoAvbVbhSealRecord(&r);
    r.SliceSizes[0] = 31;
    CHECK(PablNoAvbVbhValidateRecord(&r) != NULL); /* stale CRC and sum */
    /* Re-sealing can only catch structural errors, never an intentional forge. */
    r.SliceSizes[0] = 32; r.RootDigest[3] ^= 1; PablNoAvbVbhSealRecord(&r);
    CHECK(PablNoAvbVbhValidateRecord(&r) == NULL);
    r.TargetSlot = 2; PablNoAvbVbhSealRecord(&r);
    CHECK(PablNoAvbVbhValidateRecord(&r) != NULL);
    CHECK(strcmp(PablNoAvbVbhSlotName(0), "a") == 0 && strcmp(PablNoAvbVbhSlotName(1), "b") == 0);
}

static void test_capture_synthetic(void)
{
    uint8_t root[10240], boot[8192], recovery[512], system[512];
    uint8_t expect_vbh[32], expect_root[32];
    make_root(root, sizeof(root), 0);
    size_t blen = make_boot(boot, sizeof(boot), 1);
    make_chain(recovery, 0x31);
    make_chain(system, 0x51);
    int rfd = make_temp(root, sizeof(root));
    int bfd = make_temp(boot, blen);
    int recfd = make_temp(recovery, sizeof(recovery));
    int sysfd = make_temp(system, sizeof(system));
    CHECK(rfd >= 0 && bfd >= 0 && recfd >= 0 && sysfd >= 0);
    if (rfd < 0 || bfd < 0 || recfd < 0 || sysfd < 0) goto out;
    open_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    snprintf(ctx.recovery_path, sizeof(ctx.recovery_path), "/proc/self/fd/%d", recfd);
    snprintf(ctx.system_path, sizeof(ctx.system_path), "/proc/self/fd/%d", sysfd);
    PABL_NO_AVB_VBH_RECORD out;
    char err[256] = {0};
    int rc = pabl_noavb_vbh_capture(rfd, bfd, 0, 1798099200ULL, stub_open, &ctx, &out, err, sizeof(err));
    if (rc != 0) fprintf(stderr, "capture err: %s\n", err);
    CHECK(rc == 0);
    CHECK(ctx.unknown_calls == 0);
    CHECK(out.Magic == PABL_NO_AVB_VBH_RECORD_MAGIC && out.Version == 1 && out.Flags == 1);
    CHECK(out.TargetSlot == 0 && out.OsVersion == 0x3c000 && out.SecurityPatch == 0x9ab);
    CHECK(out.SliceCount == 4 && out.VbhSize == 10240 + 1024 + 512 + 512);
    CHECK(out.CapturedUnixTime == 1798099200ULL);
    CHECK(strcmp(out.SliceNames[0], "vbmeta") == 0);
    CHECK(strcmp(out.SliceNames[1], "boot") == 0);
    CHECK(strcmp(out.SliceNames[2], "recovery") == 0);
    CHECK(strcmp(out.SliceNames[3], "vbmeta_system") == 0);
    CHECK(out.SliceSizes[0] == 10240 && out.SliceSizes[1] == 1024 && out.SliceSizes[2] == 512 && out.SliceSizes[3] == 512);
    uint8_t *bootv = boot + 4096;
    sha_all(root, sizeof(root), bootv, 1024, recovery, 512, system, 512, expect_vbh);
    CHECK(memcmp(out.VbhDigest, expect_vbh, 32) == 0);
    sha_all(root, sizeof(root), NULL, 0, NULL, 0, NULL, 0, expect_root);
    CHECK(memcmp(out.RootDigest, expect_root, 32) == 0);
    CHECK(PablNoAvbVbhValidateRecord(&out) == NULL);
    /* Slot B capture with the same synthetic stock fixture must bind slot 1. */
    rc = pabl_noavb_vbh_capture(rfd, bfd, 1, 1798099201ULL, stub_open, &ctx, &out, err, sizeof(err));
    CHECK(rc == 0 && out.TargetSlot == 1 && out.CapturedUnixTime == 1798099201ULL);
    CHECK(memcmp(out.VbhDigest, expect_vbh, 32) == 0);
    /* Tampered record is detected by CRC. */
    out.VbhDigest[0] ^= 0x80;
    CHECK(PablNoAvbVbhValidateRecord(&out) != NULL);
out:
    if (rfd >= 0) close(rfd);
    if (bfd >= 0) close(bfd);
    if (recfd >= 0) close(recfd);
    if (sysfd >= 0) close(sysfd);
}

static void test_capture_rejects_bad_inputs(void)
{
    uint8_t root[10240], boot[8192];
    int rfd, bfd;
    PABL_NO_AVB_VBH_RECORD out;
    char err[256] = {0};
    open_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    /* Missing / unsupported target chain member. */
    make_root(root, sizeof(root), 1);
    size_t blen = make_boot(boot, sizeof(boot), 1);
    rfd = make_temp(root, sizeof(root)); bfd = make_temp(boot, blen);
    CHECK(rfd >= 0 && bfd >= 0);
    memset(&out, 0x5a, sizeof(out));
    int rc = pabl_noavb_vbh_capture(rfd, bfd, 0, 1798099200ULL, stub_open, &ctx, &out, err, sizeof(err));
    CHECK(rc != 0 && ctx.unknown_calls == 1 && out.Magic == 0);
    close(rfd); close(bfd);
    /* Invalid boot security_patch must fail; no partial record escaped. */
    make_root(root, sizeof(root), 0);
    blen = make_boot(boot, sizeof(boot), 0);
    rfd = make_temp(root, sizeof(root)); bfd = make_temp(boot, blen);
    CHECK(rfd >= 0 && bfd >= 0);
    memset(&out, 0x5a, sizeof(out));
    rc = pabl_noavb_vbh_capture(rfd, bfd, 0, 1798099200ULL, stub_open, &ctx, &out, err, sizeof(err));
    CHECK(rc != 0 && out.Magic == 0);
    close(rfd); close(bfd);
}

int main(void)
{
    test_record_validation();
    test_capture_synthetic();
    test_capture_rejects_bad_inputs();
    if (failures) { fprintf(stderr, "%d VBH capture test(s) failed\n", failures); return 1; }
    printf("noavb_vbh_capture tests: ALL PASSED\n");
    return 0;
}
