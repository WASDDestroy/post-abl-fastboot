#define _GNU_SOURCE
#include "pabld_util.h"

#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void json_escape_to_str(const char *in, char *out, size_t out_sz)
{
    char *buf = NULL;
    size_t len = 0;
    FILE *fp = open_memstream(&buf, &len);
    assert(fp != NULL);
    pabld_fprint_json_escaped(fp, in);
    fclose(fp);
    assert(buf != NULL);
    snprintf(out, out_sz, "%s", buf);
    free(buf);
}

static void rm_rf_simple(const char *dir)
{
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\"", dir);
    assert(system(cmd) == 0);
}

int main(void)
{
    /* 1. Whitespace trimming & basic slot/context helpers */
    char ws1[] = "  \t hello world \r\n ";
    assert(strcmp(pabld_trim_ws(ws1), "hello world") == 0);
    char ws2[] = "   \t\r\n";
    assert(strcmp(pabld_trim_ws(ws2), "") == 0);
    char ws3[] = "";
    assert(strcmp(pabld_trim_ws(ws3), "") == 0);

    assert(strcmp(pabld_slot_suffix(0), "_a") == 0);
    assert(strcmp(pabld_slot_suffix(1), "_b") == 0);
    assert(strcmp(pabld_slot_name(0), "slot_a") == 0);
    assert(strcmp(pabld_slot_name(1), "slot_b") == 0);

    assert(strcmp(pabld_default_ctx_for_part("boot"), SELINUX_CTX_BOOT_BLK) == 0);
    assert(strcmp(pabld_default_ctx_for_part("init_boot"), SELINUX_CTX_BOOT_BLK) == 0);
    assert(strcmp(pabld_default_ctx_for_part("vendor_boot"), SELINUX_CTX_BOOT_BLK) == 0);
    assert(strcmp(pabld_default_ctx_for_part("recovery"), SELINUX_CTX_RECOVERY_BLK) == 0);
    assert(strcmp(pabld_default_ctx_for_part("xbl"), SELINUX_CTX_XBL_BLK) == 0);
    assert(strcmp(pabld_default_ctx_for_part("xbl_config"), SELINUX_CTX_XBL_BLK) == 0);
    assert(strcmp(pabld_default_ctx_for_part("abl"), SELINUX_CTX_VENDOR_AB_BLK) == 0);
    assert(strcmp(pabld_default_ctx_for_part("dtbo"), SELINUX_CTX_VENDOR_AB_BLK) == 0);

    assert(pabld_is_abl_or_xbl_part("abl") == 1);
    assert(pabld_is_abl_or_xbl_part("xbl") == 1);
    assert(pabld_is_abl_or_xbl_part("xbl_config") == 0);
    assert(pabld_is_abl_or_xbl_part("boot") == 0);
    assert(pabld_is_abl_or_xbl_part(NULL) == 0);

    /* 2. JSON escaping */
    char jbuf[256];
    json_escape_to_str(NULL, jbuf, sizeof(jbuf));
    assert(strcmp(jbuf, "\"\"") == 0);
    json_escape_to_str("a\"b\\c\nd\re\tf\x01中文", jbuf, sizeof(jbuf));
    assert(strcmp(jbuf, "\"a\\\"b\\\\c\\nd\\re\\tf\\u0001中文\"") == 0);

    /* 3. Hex SHA-256 parsing */
    const char *valid_hex = "0123456789abcdefABCDEF0123456789abcdef0123456789abcdef0123456789";
    const char *valid_hex_nl = "0123456789abcdefABCDEF0123456789abcdef0123456789abcdef0123456789\n";
    uint8_t hbytes[32];
    assert(pabld_parse_hex_sha256(valid_hex, hbytes) == 0);
    assert(hbytes[0] == 0x01 && hbytes[8] == 0xAB && hbytes[31] == 0x89);
    assert(pabld_parse_hex64_to_bytes(valid_hex_nl, hbytes) == 0);
    assert(pabld_parse_hex_sha256(valid_hex_nl, hbytes) != 0); /* exact 64 required */
    assert(pabld_parse_hex_sha256("0123", hbytes) != 0);
    assert(pabld_parse_hex64_to_bytes("0123", hbytes) != 0);
    assert(pabld_parse_hex_sha256("g123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", hbytes) != 0);

    /* 4. Base64 decoder */
    uint8_t b64_out[64];
    size_t b64_len = 0;
    assert(pabld_decode_b64_to_buf("  QUJD\nREVG  ", b64_out, sizeof(b64_out), &b64_len) == 0);
    assert(b64_len == 6 && memcmp(b64_out, "ABCDEF", 6) == 0);
    assert(pabld_decode_b64_to_buf("QUI=", b64_out, sizeof(b64_out), &b64_len) == 0);
    assert(b64_len == 2 && memcmp(b64_out, "AB", 2) == 0);
    assert(pabld_decode_b64_to_buf("QQ==", b64_out, sizeof(b64_out), &b64_len) == 0);
    assert(b64_len == 1 && b64_out[0] == 'A');
    assert(pabld_decode_b64_to_buf("QQ===", b64_out, sizeof(b64_out), &b64_len) != 0);
    assert(pabld_decode_b64_to_buf("QUI=QUI=", b64_out, sizeof(b64_out), &b64_len) != 0);
    assert(pabld_decode_b64_to_buf("QU$D", b64_out, sizeof(b64_out), &b64_len) != 0);
    assert(pabld_decode_b64_to_buf("QUJDREVG", b64_out, 3, &b64_len) != 0); /* cap overflow */

    /* 5. Path & extension helpers */
    assert(pabld_has_file_ext("boot.img", ".img") == 1);
    assert(pabld_has_file_ext("BOOT.IMG", ".img") == 1);
    assert(pabld_has_file_ext(".img", ".img") == 0); /* empty basename before ext */
    assert(pabld_has_file_ext("boot.zip", ".img") == 0);

    char p1[] = "/storage/emulated/0///";
    pabld_strip_trailing_slashes(p1);
    assert(strcmp(p1, "/storage/emulated/0") == 0);
    char p2[] = "///";
    pabld_strip_trailing_slashes(p2);
    assert(strcmp(p2, "/") == 0);

    const char *sfx = NULL;
    assert(pabld_path_matches_prefix("/sdcard/Download", "/sdcard", &sfx) == 1 && strcmp(sfx, "/Download") == 0);
    assert(pabld_path_matches_prefix("/sdcard", "/sdcard", &sfx) == 1 && strcmp(sfx, "") == 0);
    assert(pabld_path_matches_prefix("/sdcard2/foo", "/sdcard", &sfx) == 0);

    /* 6. /proc/bootconfig & /proc/cmdline token parser */
    char tok[64];
    const char *bc_sample = "androidboot.slot_suffix = \"_a\"\nandroidboot.pabl_fb.ver_name = \"v0.5.1\"\n";
    assert(pabld_parse_proc_kv_token(bc_sample, "androidboot.pabl_fb.ver_name",
                                     "androidboot.pabl_fb.ver_name=", tok, sizeof(tok)) == 0);
    assert(strcmp(tok, "v0.5.1") == 0);
    const char *cmd_sample = "console=ttyMSM0 androidboot.pabl_fb.ver_code=321 rootwait\n";
    assert(pabld_parse_proc_kv_token(cmd_sample, "no_such_bc",
                                     "androidboot.pabl_fb.ver_code=", tok, sizeof(tok)) == 0);
    assert(strcmp(tok, "321") == 0);
    assert(pabld_parse_proc_kv_token(cmd_sample, "missing_bc", "missing_cmd=", tok, sizeof(tok)) != 0);

    /* 7. Filesystem, FD copy/zero, sidecar cache, boot image validator & module.prop reader */
    char td_tmpl[] = "/tmp/pabl_test_util_XXXXXX";
    char *td = mkdtemp(td_tmpl);
    assert(td != NULL);

    char nested[PATH_MAX];
    snprintf(nested, sizeof(nested), "%s/a/b/c", td);
    assert(pabld_mkdir_p(nested, 0700) == 0);
    assert(pabld_is_dir_path(nested) == 1);

    char kv_path[PATH_MAX];
    snprintf(kv_path, sizeof(kv_path), "%s/meta.txt", nested);
    assert(pabld_write_kv_meta(kv_path, "  hello_meta  \nsecond=2\n") == 0);
    char line_out[64];
    assert(pabld_read_trimmed_line_file(kv_path, line_out, sizeof(line_out)) == 0);
    assert(strcmp(line_out, "hello_meta") == 0);

    /* Copy & zero region tests */
    char f_src[PATH_MAX], f_dst[PATH_MAX];
    snprintf(f_src, sizeof(f_src), "%s/src.bin", td);
    snprintf(f_dst, sizeof(f_dst), "%s/dst.bin", td);
    uint8_t pattern[8192];
    for (size_t i = 0; i < sizeof(pattern); i++) pattern[i] = (uint8_t)((i * 17U + 3U) & 0xFFU);
    int sfd = open(f_src, O_RDWR | O_CREAT | O_TRUNC, 0600);
    int dfd = open(f_dst, O_RDWR | O_CREAT | O_TRUNC, 0600);
    assert(sfd >= 0 && dfd >= 0);
    assert(write(sfd, pattern, sizeof(pattern)) == (ssize_t)sizeof(pattern));
    uint64_t fsz = 0;
    assert(pabld_get_fd_byte_size(sfd, &fsz) == 0 && fsz == sizeof(pattern));
    assert(pabld_copy_fd_region(sfd, 1024, dfd, 0, 4096) == 0);
    assert(pabld_write_zeros_fd(dfd, 4096, 4096) == 0);
    assert(pabld_verify_zeros_fd(dfd, 4096, 4096) == 0);
    assert(pabld_verify_zeros_fd(dfd, 0, 4096) != 0);
    close(sfd);
    close(dfd);

    /* SHA-256 sidecar & fast mtime-cached sidecar tests */
    uint8_t real_sha[32], out_sha[32];
    char err[256] = {0};
    assert(pabld_hash_path_sha256(f_src, real_sha, err, sizeof(err)) == 0);
    assert(pabld_verify_optional_sha256_sidecar(f_src, out_sha, err, sizeof(err)) == 0);
    assert(memcmp(real_sha, out_sha, 32) == 0);

    assert(pabld_write_sha256_sidecar(f_src, real_sha) == 0);
    assert(pabld_verify_optional_sha256_sidecar(f_src, out_sha, err, sizeof(err)) == 0);
    assert(memcmp(real_sha, out_sha, 32) == 0);

    /* Plant synthetic valid 64-hex in sidecar with newer mtime -> fast cache hit */
    char sidecar[PATH_MAX];
    snprintf(sidecar, sizeof(sidecar), "%s.sha256", f_src);
    uint8_t fake_sha[32];
    memset(fake_sha, 0xAB, sizeof(fake_sha));
    assert(pabld_write_sha256_sidecar(f_src, fake_sha) == 0);
    struct timespec ts_old[2] = { { 1700000100, 0 }, { 1700000100, 0 } };
    struct timespec ts_new[2] = { { 1700000200, 0 }, { 1700000200, 0 } };
    assert(utimensat(AT_FDCWD, f_src, ts_old, 0) == 0);
    assert(utimensat(AT_FDCWD, sidecar, ts_new, 0) == 0);
    assert(pabld_read_cached_sha256_fast(f_src, out_sha, err, sizeof(err)) == 0);
    assert(memcmp(out_sha, fake_sha, 32) == 0);
    /* Full verify must detect mismatch */
    assert(pabld_verify_optional_sha256_sidecar(f_src, out_sha, err, sizeof(err)) != 0);
    /* Make file newer than sidecar -> fast reader falls back to full verification and catches mismatch */
    assert(utimensat(AT_FDCWD, f_src, ts_new, 0) == 0);
    assert(utimensat(AT_FDCWD, sidecar, ts_old, 0) == 0);
    assert(pabld_read_cached_sha256_fast(f_src, out_sha, err, sizeof(err)) != 0);

    /* Atomic padded import & boot image validation */
    char boot_in[PATH_MAX], boot_pad[PATH_MAX];
    snprintf(boot_in, sizeof(boot_in), "%s/boot_in.img", td);
    snprintf(boot_pad, sizeof(boot_pad), "%s/boot_padded.img", td);
    uint8_t boot_buf[4096];
    memset(boot_buf, 0x55, sizeof(boot_buf));
    memcpy(boot_buf, "ANDROID!", 8);
    int bfd = open(boot_in, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(bfd >= 0 && write(bfd, boot_buf, sizeof(boot_buf)) == (ssize_t)sizeof(boot_buf));
    close(bfd);

    assert(pabld_validate_android_boot_img_file(boot_in, 8192, err, sizeof(err)) == 0);
    assert(pabld_validate_android_boot_img_file(boot_in, 2048, err, sizeof(err)) != 0); /* exceeds max */
    assert(pabld_validate_android_boot_img_file(f_src, 16384, err, sizeof(err)) != 0);  /* bad magic */
    assert(pabld_validate_android_boot_img_file(td, 16384, err, sizeof(err)) != 0);     /* not regular */

    assert(pabld_atomic_import_padded_image(boot_in, boot_pad, 8192, err, sizeof(err)) == 0);
    assert(pabld_atomic_import_padded_image(boot_in, boot_pad, 2048, err, sizeof(err)) != 0);
    assert(pabld_verify_optional_sha256_sidecar(boot_pad, out_sha, err, sizeof(err)) == 0);
    int pfd = open(boot_pad, O_RDONLY);
    assert(pfd >= 0);
    assert(pabld_get_fd_byte_size(pfd, &fsz) == 0 && fsz == 8192);
    assert(pabld_verify_zeros_fd(pfd, 4096, 4096) == 0);
    close(pfd);

    /* module.prop metadata reader */
    char mprop[PATH_MAX];
    snprintf(mprop, sizeof(mprop), "%s/module.prop", td);
    assert(pabld_write_kv_meta(mprop,
                               "id=pabl_ota_bridge\nversion=v0.9.9-test\nversionCode=777\nupdateJson=https://example.com/u.json\n") == 0);
    setenv("PABL_MODULE_PROP", mprop, 1);
    char mver[64], muj[256];
    uint32_t mcode = 0;
    pabld_read_module_prop_meta(mver, sizeof(mver), &mcode, muj, sizeof(muj));
    unsetenv("PABL_MODULE_PROP");
    assert(strcmp(mver, "v0.9.9-test") == 0);
    assert(mcode == 777U);
    assert(strcmp(muj, "https://example.com/u.json") == 0);

    pabld_cleanup_dir_files(nested);
    assert(access(kv_path, F_OK) != 0);

    /* 8. Preinit fstab mountinfo parser + PABV misc+0x2200 running version detector */
    {
        const char *mi_loop =
            "11021 10961 254:5 / /vendor ro,relatime master:13 - erofs /dev/block/dm-5 ro,seclabel\n"
            "11022 11021 7:232 /fstab /vendor/etc/fstab.qcom ro,relatime master:14 - erofs /data/lb ro,seclabel\n";
        int qcom_m = 0, def_m = 0, has_lmin = 0;
        unsigned int lmin = 0;
        assert(pabld_parse_preinit_fstab_mountinfo(mi_loop, &qcom_m, &def_m, &lmin, &has_lmin) == 1);
        assert(qcom_m == 1 && def_m == 0 && has_lmin == 1 && lmin == 232U);

        const char *mi_tmpfs =
            "11021 10961 254:5 / /vendor ro,relatime - erofs /dev/block/dm-5 ro\n"
            "11023 11021 0:26 /fstab.raw /vendor/etc/fstab.default ro,relatime - tmpfs tmpfs ro\n";
        assert(pabld_parse_preinit_fstab_mountinfo(mi_tmpfs, &qcom_m, &def_m, &lmin, &has_lmin) == 1);
        assert(qcom_m == 0 && def_m == 1 && has_lmin == 0);

        const char *mi_clean =
            "10961 10960 254:2 / / ro,relatime - erofs /dev/block/dm-2 ro\n"
            "11021 10961 254:5 / /vendor ro,relatime - erofs /dev/block/dm-5 ro\n";
        assert(pabld_parse_preinit_fstab_mountinfo(mi_clean, &qcom_m, &def_m, &lmin, &has_lmin) == 0);
        assert(qcom_m == 0 && def_m == 0 && has_lmin == 0);

        char misc_sim[PATH_MAX];
        snprintf(misc_sim, sizeof(misc_sim), "%s/misc_sim.img", td);
        int mfd = open(misc_sim, O_RDWR | O_CREAT | O_TRUNC, 0600);
        assert(mfd >= 0);
        assert(ftruncate(mfd, 16384) == 0);
        pabl_boot_ver_stamp_t vst;
        memset(&vst, 0, sizeof(vst));
        vst.magic = PABL_VER_MISC_MAGIC;
        vst.struct_version = PABL_VER_MISC_VERSION;
        vst.flags = PABL_VER_FLAG_VALID;
        vst.ver_code = 198U;
        vst.boot_slot = PABL_VER_SLOT_NONE;
        snprintf(vst.ver_name, sizeof(vst.ver_name), "v2.2.0");
        vst.crc32 = pabl_crc32_update(0U, &vst, offsetof(pabl_boot_ver_stamp_t, crc32));
        assert(pwrite(mfd, &vst, sizeof(vst), (off_t)PABL_VER_MISC_OFFSET) == (ssize_t)sizeof(vst));
        close(mfd);

        setenv("PABL_MISC_DEV_OVERRIDE", misc_sim, 1);
        uint32_t det_code = 0;
        char det_name[64] = {0};
        pabld_detect_running_pabl_version(&det_code, det_name, sizeof(det_name));
        unsetenv("PABL_MISC_DEV_OVERRIDE");
        assert(det_code == 198U);
        assert(strcmp(det_name, "v2.2.0") == 0);
    }

    rm_rf_simple(td);
    printf("test_pabld_util: ALL PASSED\n");
    return 0;
}
