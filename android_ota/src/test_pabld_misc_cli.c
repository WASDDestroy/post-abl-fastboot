#define _GNU_SOURCE
#include "pabld_baseline.h"
#include "pabld_config.h"
#include "pabld_misc_ops.h"
#include "pabld_plugin_cli.h"
#include "pabld_status_cli.h"
#include "pabld_util.h"

#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define ARGC_OF(a) ((int)(sizeof(a) / sizeof((a)[0]) - 1))

static void rm_rf_simple(const char *dir)
{
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\"", dir);
    assert(system(cmd) == 0);
}

int main(void)
{
    /* Redirect stdout/stderr to /dev/null during CLI invocations so test output stays concise,
     * restoring original descriptors before reporting completion. */
    fflush(stdout);
    fflush(stderr);
    int saved_stdout = dup(STDOUT_FILENO);
    int saved_stderr = dup(STDERR_FILENO);
    assert(saved_stdout >= 0 && saved_stderr >= 0);
    int devnull = open("/dev/null", O_WRONLY);
    assert(devnull >= 0);
    assert(dup2(devnull, STDOUT_FILENO) >= 0);
    assert(dup2(devnull, STDERR_FILENO) >= 0);

    char td_tmpl[] = "/tmp/pabl_test_mcli_XXXXXX";
    char *td = mkdtemp(td_tmpl);
    assert(td != NULL);

    /* 1. Misc path wrappers: size guards & coexistence across 0x1000 / 0x2000 / 0x2100 */
    char tiny_misc[PATH_MAX], misc_f[PATH_MAX], err[256];
    snprintf(tiny_misc, sizeof(tiny_misc), "%s/tiny_misc.img", td);
    snprintf(misc_f, sizeof(misc_f), "%s/misc.img", td);

    int tfd = open(tiny_misc, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(tfd >= 0 && ftruncate(tfd, 4096) == 0);
    close(tfd);

    int mfd = open(misc_f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(mfd >= 0 && ftruncate(mfd, 65536) == 0);
    close(mfd);

    char resolved[PATH_MAX];
    assert(pabld_resolve_misc_target(misc_f, resolved, sizeof(resolved)) == 0);
    assert(strcmp(resolved, misc_f) == 0);

    pabl_misc_cfg_t mcfg;
    pabl_update_hint_t mhint;
    pabl_rtc_anchor_t mrtc;
    int state = -99;

    /* Too-small misc rejected safely */
    assert(pabld_read_misc_cfg_path(tiny_misc, &mcfg, &state, err, sizeof(err)) != 0);
    assert(pabld_arm_misc_oneshot_pabl_path(tiny_misc, &mcfg, err, sizeof(err)) != 0);
    assert(pabld_read_misc_update_hint_path(tiny_misc, &mhint, &state, err, sizeof(err)) != 0);
    assert(pabld_read_misc_rtc_anchor_path(tiny_misc, &mrtc, &state, err, sizeof(err)) != 0);

    /* CLI update-hint-set -> get -> dismiss -> reboot-pabl -> clear on misc_f */
    char *uh_set[] = {
        "pabld", "update-hint-set",
        "--pabl-code", "500", "--pabl-name", "v0.5.0",
        "--mod-code", "501", "--mod-name", "v0.5.0",
        "--module-upd", "1", "--misc-file", misc_f, NULL
    };
    assert(pabld_cmd_update_hint_set(ARGC_OF(uh_set), uh_set) == 0);
    assert(pabld_read_misc_update_hint_path(misc_f, &mhint, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_VALID && mhint.latest_pabl_ver_code == 500U);
    assert((mhint.flags & (PABL_UPD_FLAG_ENABLED | PABL_UPD_FLAG_MODULE_UPD)) ==
           (PABL_UPD_FLAG_ENABLED | PABL_UPD_FLAG_MODULE_UPD));

    char *uh_get_txt[] = { "pabld", "update-hint-get", "--misc-file", misc_f, NULL };
    assert(pabld_cmd_update_hint_get(ARGC_OF(uh_get_txt), uh_get_txt) == 0);
    char *uh_get_json[] = { "pabld", "update-hint-get", "--json", "--misc-file", misc_f, NULL };
    assert(pabld_cmd_update_hint_get(ARGC_OF(uh_get_json), uh_get_json) == 0);

    char *uh_dis[] = { "pabld", "update-hint-dismiss", "--misc-file", misc_f, NULL };
    assert(pabld_cmd_update_hint_dismiss(ARGC_OF(uh_dis), uh_dis) == 0);
    assert(pabld_read_misc_update_hint_path(misc_f, &mhint, &state, err, sizeof(err)) == 0);
    assert(mhint.dismissed_ver_code == 500U);

    /* Write RTC anchor at 0x2100 and arm reboot-pabl at 0x1000, verify coexistence */
    memset(&mrtc, 0, sizeof(mrtc));
    mrtc.flags = PABL_RTC_FLAG_VALID;
    mrtc.anchor_rtc_raw = 777777U;
    mrtc.tz_offset_sec = 28800;
    mrtc.anchor_utc_sec = 1790000000LL;
    assert(pabld_write_misc_rtc_anchor_path(misc_f, &mrtc, err, sizeof(err)) == 0);

    char *rb_argv[] = { "pabld", "reboot-pabl", "--misc-file", misc_f, NULL };
    assert(pabld_cmd_reboot_pabl(ARGC_OF(rb_argv), rb_argv) == 0);
    assert(pabld_read_misc_cfg_path(misc_f, &mcfg, &state, err, sizeof(err)) == 0);
    assert(state == PABL_CFG_STATE_VALID && mcfg.one_shot_action == PABL_ONESHOT_FASTBOOT_MENU);
    assert(pabld_read_misc_rtc_anchor_path(misc_f, &mrtc, &state, err, sizeof(err)) == 0);
    assert(state == PABL_RTC_STATE_VALID && mrtc.anchor_rtc_raw == 777777U);
    assert(pabld_read_misc_update_hint_path(misc_f, &mhint, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_VALID && mhint.dismissed_ver_code == 500U);

    char *uh_clr[] = { "pabld", "update-hint-clear", "--misc-file", misc_f, NULL };
    assert(pabld_cmd_update_hint_clear(ARGC_OF(uh_clr), uh_clr) == 0);
    assert(pabld_read_misc_update_hint_path(misc_f, &mhint, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_EMPTY);
    /* 0x1000 and 0x2100 remain untouched after clearing 0x2000 */
    assert(pabld_read_misc_cfg_path(misc_f, &mcfg, &state, err, sizeof(err)) == 0 && state == PABL_CFG_STATE_VALID);
    assert(pabld_read_misc_rtc_anchor_path(misc_f, &mrtc, &state, err, sizeof(err)) == 0 && state == PABL_RTC_STATE_VALID);

    /* 2. stage-b64 CLI lifecycle & error handling */
    char work_d[PATH_MAX];
    snprintf(work_d, sizeof(work_d), "%s/work", td);
    char *st_begin[] = { "pabld", "stage-b64", "--target", "pabl", "--work-dir", work_d, "--begin", "QUJD", NULL };
    char *st_app[] = { "pabld", "stage-b64", "--target", "pabl", "--work-dir", work_d, "--append", "REVG", NULL };
    char *st_com[] = { "pabld", "stage-b64", "--target", "pabl", "--work-dir", work_d, "--commit", NULL };
    char *st_abt[] = { "pabld", "stage-b64", "--target", "pabl", "--work-dir", work_d, "--abort", NULL };
    char *st_bad[] = { "pabld", "stage-b64", "--target", "pabl", "--work-dir", work_d, "--begin", "!!!bad!!!", NULL };
    assert(pabld_cmd_stage_b64(ARGC_OF(st_bad), st_bad) != 0);
    assert(pabld_cmd_stage_b64(ARGC_OF(st_begin), st_begin) == 0);
    assert(pabld_cmd_stage_b64(ARGC_OF(st_app), st_app) == 0);
    assert(pabld_cmd_stage_b64(ARGC_OF(st_com), st_com) == 0);
    char staged_p[PATH_MAX];
    snprintf(staged_p, sizeof(staged_p), "%s/pabl_stage.img", work_d);
    char staged_data[16] = {0};
    int sfd = open(staged_p, O_RDONLY);
    assert(sfd >= 0 && read(sfd, staged_data, sizeof(staged_data)) == 6);
    close(sfd);
    assert(memcmp(staged_data, "ABCDEF", 6) == 0);
    assert(pabld_cmd_stage_b64(ARGC_OF(st_abt), st_abt) == 0);
    assert(access(staged_p, F_OK) != 0);

    /* 3. status_cli: config-set / config-get / list-dir validation */
    char cfg_f[PATH_MAX];
    snprintf(cfg_f, sizeof(cfg_f), "%s/config.conf", td);
    char *cs_ok[] = {
        "pabld", "config-set", "--config-file", cfg_f,
        "--manifest-url", "https://example.com/custom_update.json", NULL
    };
    char *cs_bad_url[] = {
        "pabld", "config-set", "--config-file", cfg_f,
        "--manifest-url", "ftp://bad.example.com/u.json", NULL
    };
    assert(pabld_cmd_config_set(ARGC_OF(cs_bad_url), cs_bad_url) != 0);
    assert(pabld_cmd_config_set(ARGC_OF(cs_ok), cs_ok) == 0);
    pabld_load_config_from_path(cfg_f);
    assert(strcmp(pabld_cfg()->update_manifest_url, "https://example.com/custom_update.json") == 0);

    char *cg_txt[] = { "pabld", "config-get", "--config-file", cfg_f, NULL };
    assert(pabld_cmd_config_get(ARGC_OF(cg_txt), cg_txt) == 0);

    char *ld_rel[] = { "pabld", "list-dir", "relative/path", NULL };
    char *ld_badext[] = { "pabld", "list-dir", "--ext", "zip", td, NULL };
    char *ld_txt[] = { "pabld", "list-dir", "--all", td, NULL };
    assert(pabld_cmd_list_dir(ARGC_OF(ld_rel), ld_rel) != 0);
    assert(pabld_cmd_list_dir(ARGC_OF(ld_badext), ld_badext) != 0);
    assert(pabld_cmd_list_dir(ARGC_OF(ld_txt), ld_txt) == 0);

    /* 4. plugin_cli: block-backup & block-write verified zero-padding & SHA guard */
    setenv("PABL_ACTIVE_SLOT", "a", 1);
    char dev_b[PATH_MAX], bak_b[PATH_MAX], new_in[PATH_MAX];
    snprintf(dev_b, sizeof(dev_b), "%s/dev_dtbo_b.bin", td);
    snprintf(bak_b, sizeof(bak_b), "%s/bak_dtbo_b.img", td);
    snprintf(new_in, sizeof(new_in), "%s/new_dtbo.img", td);

    uint8_t orig_blk[8192], small_in[4096];
    memset(orig_blk, 0xCC, sizeof(orig_blk));
    memset(small_in, 0x7E, sizeof(small_in));
    int dfd = open(dev_b, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(dfd >= 0 && write(dfd, orig_blk, sizeof(orig_blk)) == (ssize_t)sizeof(orig_blk));
    close(dfd);
    int ifd = open(new_in, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(ifd >= 0 && write(ifd, small_in, sizeof(small_in)) == (ssize_t)sizeof(small_in));
    close(ifd);

    char *bb_argv[] = { "pabld", "block-backup", "--part", "dtbo", "--slot", "b", "--dev", dev_b, "--out", bak_b, NULL };
    assert(pabld_cmd_block_backup(ARGC_OF(bb_argv), bb_argv) == 0);
    uint8_t bak_sha[32];
    assert(pabld_verify_optional_sha256_sidecar(bak_b, bak_sha, err, sizeof(err)) == 0);

    /* Wrong --sha256 must abort before writing */
    char *bw_badsha[] = {
        "pabld", "block-write", "--part", "dtbo", "--slot", "b", "--dev", dev_b,
        "--in", new_in, "--sha256", "0000000000000000000000000000000000000000000000000000000000000000", NULL
    };
    assert(pabld_cmd_block_write(ARGC_OF(bw_badsha), bw_badsha) != 0);

    /* Valid block-write writes 4096B payload and zero-pads trailing 4096B of 8192B target */
    char *bw_ok[] = {
        "pabld", "block-write", "--part", "dtbo", "--slot", "b", "--dev", dev_b,
        "--in", new_in, "--pad-zero", NULL
    };
    assert(pabld_cmd_block_write(ARGC_OF(bw_ok), bw_ok) == 0);
    int vfd = open(dev_b, O_RDONLY);
    assert(vfd >= 0);
    uint8_t readback[4096];
    assert(pread(vfd, readback, sizeof(readback), 0) == (ssize_t)sizeof(readback));
    assert(memcmp(readback, small_in, sizeof(small_in)) == 0);
    assert(pabld_verify_zeros_fd(vfd, 4096, 4096) == 0);
    close(vfd);
    unsetenv("PABL_ACTIVE_SLOT");

    rm_rf_simple(td);

    fflush(stdout);
    fflush(stderr);
    assert(dup2(saved_stdout, STDOUT_FILENO) >= 0);
    assert(dup2(saved_stderr, STDERR_FILENO) >= 0);
    close(saved_stdout);
    close(saved_stderr);
    close(devnull);
    printf("test_pabld_misc_cli: ALL PASSED\n");
    return 0;
}
