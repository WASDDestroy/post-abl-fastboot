#define _GNU_SOURCE
#include "pabld_baseline.h"
#include "pabld_config.h"
#include "pabld_misc_ops.h"
#include "pabld_util.h"

#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void write_blob_with_sidecar(const char *path, const void *data, size_t len)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    assert(write(fd, data, len) == (ssize_t)len);
    close(fd);
    uint8_t sha[32];
    assert(pabld_hash_path_sha256(path, sha, NULL, 0) == 0);
    assert(pabld_write_sha256_sidecar(path, sha) == 0);
}

static void rm_rf_simple(const char *dir)
{
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\"", dir);
    assert(system(cmd) == 0);
}

int main(void)
{
    char td_tmpl[] = "/tmp/pabl_test_base_XXXXXX";
    char *td = mkdtemp(td_tmpl);
    assert(td != NULL);

    char stock_d[PATH_MAX], pinned_d[PATH_MAX], slot_a_d[PATH_MAX];
    snprintf(stock_d, sizeof(stock_d), "%s/stock", td);
    snprintf(pinned_d, sizeof(pinned_d), "%s/pinned", td);
    snprintf(slot_a_d, sizeof(slot_a_d), "%s/slot_a", stock_d);
    assert(pabld_mkdir_p(slot_a_d, 0700) == 0);
    assert(pabld_mkdir_p(pinned_d, 0700) == 0);

    /* 1. baseline.meta & pinned.meta round-trip */
    pabld_write_baseline_meta_at(stock_d, 0, "CLEAN", "ota_auto_archive", "test/fp:15");
    char st[32], src[64], fp[128];
    assert(pabld_read_baseline_meta_at(stock_d, 0, st, sizeof(st), src, sizeof(src), fp, sizeof(fp)) == 0);
    assert(strcmp(st, "CLEAN") == 0);
    assert(strcmp(src, "ota_auto_archive") == 0);
    assert(strcmp(fp, "test/fp:15") == 0);
    assert(pabld_read_baseline_meta_at(stock_d, 1, st, sizeof(st), src, sizeof(src), fp, sizeof(fp)) != 0);

    pabld_write_pinned_meta_at(pinned_d, "active_slot_capture", 1);
    char psrc[64], pslot[32];
    assert(pabld_read_pinned_meta_at(pinned_d, psrc, sizeof(psrc), pslot, sizeof(pslot)) == 0);
    assert(strcmp(psrc, "active_slot_capture") == 0);
    assert(strcmp(pslot, "_b") == 0);

    /* 2. Last-error sanitizer */
    char clean[200];
    pabld_sanitize_last_error_msg(NULL, clean, sizeof(clean));
    assert(strcmp(clean, "migration failed") == 0);
    pabld_sanitize_last_error_msg("   \r\n\t  ", clean, sizeof(clean));
    assert(strcmp(clean, "migration failed") == 0);
    pabld_sanitize_last_error_msg("pack failed: OEM AVB pubkey mismatch (got X exp Y)", clean, sizeof(clean));
    assert(strcmp(clean, "boot signature mismatch!") == 0);
    pabld_sanitize_last_error_msg("  line1\r\n\t  line2   \x07ok ", clean, sizeof(clean));
    assert(strcmp(clean, "line1 line2 ok") == 0);

    char long_in[256];
    memset(long_in, 'X', 200);
    long_in[200] = '\0';
    pabld_sanitize_last_error_msg(long_in, clean, sizeof(clean));
    assert(strlen(clean) == 139U && strcmp(clean + 136, "...") == 0);

    /* 3. Baseline cleanliness state machine */
    char reason[128];
    char stock_abl[PATH_MAX], pinned_abl[PATH_MAX], stock_rec[PATH_MAX];
    snprintf(stock_abl, sizeof(stock_abl), "%s/abl.img", slot_a_d);
    snprintf(pinned_abl, sizeof(pinned_abl), "%s/abl.img", pinned_d);
    snprintf(stock_rec, sizeof(stock_rec), "%s/recovery.img", slot_a_d);

    /* Missing stock image */
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "abl", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 0);
    assert(strstr(reason, "missing abl") != NULL);

    uint8_t noavb_bytes[4096], clean_bytes[4096];
    memset(noavb_bytes, 0x11, sizeof(noavb_bytes));
    memset(clean_bytes, 0x22, sizeof(clean_bytes));
    write_blob_with_sidecar(pinned_abl, noavb_bytes, sizeof(noavb_bytes));

    /* Dirty stock abl (matches pinned NO_AVB) */
    write_blob_with_sidecar(stock_abl, noavb_bytes, sizeof(noavb_bytes));
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "abl", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 0);
    assert(strstr(reason, "DIRTY") != NULL);

    /* Same bytes ARE allowed when confirmed native_noavb_confirmed */
    pabld_write_baseline_meta_at(stock_d, 0, "CLEAN", "native_noavb_confirmed", "fp");
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "abl", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 1);
    assert(strstr(reason, "CLEAN (native_noavb_confirmed)") != NULL);

    /* Distinct stock abl without baseline.meta -> UNVERIFIED for core bootchain, CLEAN for recovery */
    char bmeta[PATH_MAX];
    snprintf(bmeta, sizeof(bmeta), "%s/baseline.meta", slot_a_d);
    unlink(bmeta);
    write_blob_with_sidecar(stock_abl, clean_bytes, sizeof(clean_bytes));
    write_blob_with_sidecar(stock_rec, clean_bytes, sizeof(clean_bytes));
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "abl", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 0);
    assert(strstr(reason, "UNVERIFIED") != NULL);
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "recovery", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 1);
    assert(strstr(reason, "CLEAN (stock archived)") != NULL);

    /* Marked DIRTY in baseline.meta */
    pabld_write_baseline_meta_at(stock_d, 0, "DIRTY", "manual", "fp");
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "abl", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 0);
    assert(strstr(reason, "marked DIRTY") != NULL);

    /* Distinct stock abl + CLEAN baseline.meta -> CLEAN */
    pabld_write_baseline_meta_at(stock_d, 0, "CLEAN", "user_clean_import", "fp");
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "abl", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 1);
    assert(strstr(reason, "CLEAN (user_clean_import)") != NULL);

    /* Corrupt sidecar -> corrupt abl */
    char abl_sc[PATH_MAX];
    snprintf(abl_sc, sizeof(abl_sc), "%s.sha256", stock_abl);
    assert(pabld_write_kv_meta(abl_sc, "0000000000000000000000000000000000000000000000000000000000000000\n") == 0);
    assert(pabld_is_single_pinned_stock_clean_at(stock_d, pinned_d, 0, "abl", 0,
                                                 NULL, 0, NULL, 0, reason, sizeof(reason)) == 0);
    assert(strstr(reason, "corrupt abl") != NULL);

    /* 4. Clean stock candidate check */
    char cand_dirty[PATH_MAX], cand_clean[PATH_MAX], err[512];
    snprintf(cand_dirty, sizeof(cand_dirty), "%s/cand_dirty.img", td);
    snprintf(cand_clean, sizeof(cand_clean), "%s/cand_clean.img", td);
    write_blob_with_sidecar(cand_dirty, noavb_bytes, sizeof(noavb_bytes));
    write_blob_with_sidecar(cand_clean, clean_bytes, sizeof(clean_bytes));

    assert(pabld_check_clean_stock_candidate_at(pinned_d, 0, 0, "abl", "/dev/block/sde10",
                                                0, 0, err, sizeof(err)) != 0);
    assert(pabld_check_clean_stock_candidate_at(pinned_d, 0, 0, "abl", cand_dirty,
                                                0, 0, err, sizeof(err)) != 0);
    assert(pabld_check_clean_stock_candidate_at(pinned_d, 0, 0, "abl", cand_dirty,
                                                1, 0, err, sizeof(err)) == 0);
    assert(pabld_check_clean_stock_candidate_at(pinned_d, 0, 0, "abl", cand_clean,
                                                0, 0, err, sizeof(err)) == 0);

    /* 5. module.prop description formatter, VBH badge evaluator & atomic file rewriter */
    char desc[512];
    pabld_format_module_prop_description(0, 1, 1, 1, 1, 0, 1, "boom", NULL, desc, sizeof(desc));
    assert(strstr(desc, "Status: ERROR") != NULL && strstr(desc, "boom") != NULL);
    pabld_format_module_prop_description(0, 0, 1, 1, 1, 0, 0, NULL, NULL, desc, sizeof(desc));
    assert(strstr(desc, "active boot has no PABL-FB trailing boot") != NULL);
    pabld_format_module_prop_description(0, 1, 1, 1, 1, 0, 0, NULL, "_b", desc, sizeof(desc));
    assert(strstr(desc, "VBHash \xE2\x9C\x85, migrated to _b, reboot ready") != NULL);
    pabld_format_module_prop_description(0, 1, 0, 1, 0, 0, 0, NULL, NULL, desc, sizeof(desc));
    assert(strstr(desc, "VBHash \xE2\x9A\xA0\xEF\xB8\x8F, apply full OTA or init-baseline first") != NULL);
    pabld_format_module_prop_description(0, 1, 1, 0, 1, 0, 0, NULL, NULL, desc, sizeof(desc));
    assert(strstr(desc, "VBHash \xE2\x9C\x85, run capture-pinned first") != NULL);
    pabld_format_module_prop_description(0, 1, 1, 1, 1, 0, 0, NULL, NULL, desc, sizeof(desc));
    assert(strstr(desc, "[Status: Baseline \xE2\x9C\x85 | Pinned \xE2\x9C\x85 | VBHash \xE2\x9C\x85]") != NULL);
    pabld_format_module_prop_description(0, 1, 1, 1, 0, 0, 0, NULL, NULL, desc, sizeof(desc));
    assert(strstr(desc, "[Status: Baseline \xE2\x9C\x85 | Pinned \xE2\x9C\x85 | VBHash \xE2\x9A\xA0\xEF\xB8\x8F]") != NULL);
    pabld_format_module_prop_description(0, 1, 1, 1, 1, 1, 0, NULL, NULL, desc, sizeof(desc));
    assert(strstr(desc, "[Status: Baseline \xE2\x9C\x85 | Pinned \xE2\x9C\x85 | VBHash \xE2\x9C\x85 | Available FW \xE2\xAC\x86\xEF\xB8\x8F]") != NULL);
    pabld_format_module_prop_description(0, 1, 1, 1, 1, 1, 0, NULL, "_b", desc, sizeof(desc));
    assert(strstr(desc, "[Status: Baseline \xE2\x9C\x85 | Pinned \xE2\x9C\x85 | VBHash \xE2\x9C\x85 | Available FW \xE2\xAC\x86\xEF\xB8\x8F, migrated to _b, reboot ready]") != NULL);
    pabld_format_module_prop_description(0, 1, 1, 1, 1, 1, 1, "boom", NULL, desc, sizeof(desc));
    assert(strstr(desc, "[Status: ERROR \xE2\x9D\x8C, boom | Available FW \xE2\xAC\x86\xEF\xB8\x8F]") != NULL);

    {
        PABL_NO_AVB_VBH_STORE vst_mock;
        memset(&vst_mock, 0, sizeof(vst_mock));
        vst_mock.Flags = PABL_NO_AVB_STORE_FLAG_SLOT_A | PABL_NO_AVB_STORE_FLAG_SLOT_B;
        vst_mock.Slots[1].Flags = PABL_NO_AVB_VBH_FLAG_VALID | PABL_NO_AVB_VBH_FLAG_CHAIN_OK;
        memset(vst_mock.Slots[1].CmdlineDigest, 0xAB, 32);
        char exp_d[65];
        pabl_sha256_hex(vst_mock.Slots[1].CmdlineDigest, exp_d);
        assert(pabld_eval_vbh_badge_ok(1, NULL, &vst_mock, PABL_NO_AVB_VBH_STATE_VALID, exp_d, "enforcing") == 1);
        assert(pabld_eval_vbh_badge_ok(1, NULL, &vst_mock, PABL_NO_AVB_VBH_STATE_VALID, exp_d, "disabled") == 0);
        assert(pabld_eval_vbh_badge_ok(1, NULL, &vst_mock, PABL_NO_AVB_VBH_STATE_VALID, "0000", "enforcing") == 0);
        vst_mock.Slots[1].Flags |= PABL_NO_AVB_VBH_FLAG_HT_DISABLED;
        assert(pabld_eval_vbh_badge_ok(1, NULL, &vst_mock, PABL_NO_AVB_VBH_STATE_VALID, exp_d, "disabled") == 1);
        vst_mock.Slots[1].Flags &= (uint16_t)~PABL_NO_AVB_VBH_FLAG_CHAIN_OK;
        assert(pabld_eval_vbh_badge_ok(1, NULL, &vst_mock, PABL_NO_AVB_VBH_STATE_VALID, exp_d, "disabled") == 0);
        vst_mock.Slots[0].Flags = PABL_NO_AVB_VBH_FLAG_VALID | PABL_NO_AVB_VBH_FLAG_CHAIN_OK;
        assert(pabld_eval_vbh_badge_ok(1, "_a", &vst_mock, PABL_NO_AVB_VBH_STATE_VALID, "", "") == 1);
        assert(pabld_eval_vbh_badge_ok(1, "_b", &vst_mock, PABL_NO_AVB_VBH_STATE_VALID, "", "") == 0);
    }

    char prop_f[PATH_MAX];
    snprintf(prop_f, sizeof(prop_f), "%s/module.prop", td);
    assert(pabld_write_kv_meta(prop_f, "id=pabl_ota_bridge\nversion=v1.0.0\ndescription=old\narchVer=2\n") == 0);
    assert(pabld_rewrite_module_prop_description_file(prop_f, "NEW_DESC_VALUE") == 0);
    FILE *pfp = fopen(prop_f, "r");
    assert(pfp != NULL);
    char pcontent[1024] = {0};
    assert(fread(pcontent, 1, sizeof(pcontent) - 1, pfp) > 0);
    fclose(pfp);
    assert(strstr(pcontent, "id=pabl_ota_bridge\n") != NULL);
    assert(strstr(pcontent, "description=NEW_DESC_VALUE\n") != NULL);
    assert(strstr(pcontent, "description=old") == NULL);
    assert(strstr(pcontent, "archVer=2\n") != NULL);

    /* 6. Restored image finder & pinned pabl_fb updater */
    char rdir[PATH_MAX], rfound[PATH_MAX];
    snprintf(rdir, sizeof(rdir), "%s/restored", td);
    assert(pabld_mkdir_p(rdir, 0700) == 0);
    char txt_f[PATH_MAX], alt_img[PATH_MAX], pref_img[PATH_MAX];
    snprintf(txt_f, sizeof(txt_f), "%s/notes.txt", rdir);
    snprintf(alt_img, sizeof(alt_img), "%s/kernelsu_restore_1.img", rdir);
    snprintf(pref_img, sizeof(pref_img), "%s/restored_init_boot.img", rdir);
    assert(pabld_write_kv_meta(txt_f, "not an img\n") == 0);
    assert(pabld_find_restored_img_in_dir(rdir, "restored_init_boot.img", rfound, sizeof(rfound)) != 0);
    assert(pabld_write_kv_meta(alt_img, "ANDROID!data") == 0);
    assert(pabld_find_restored_img_in_dir(rdir, NULL, rfound, sizeof(rfound)) == 0);
    assert(strcmp(rfound, alt_img) == 0);
    assert(pabld_write_kv_meta(pref_img, "ANDROID!preferred") == 0);
    assert(pabld_find_restored_img_in_dir(rdir, "restored_init_boot.img", rfound, sizeof(rfound)) == 0);
    assert(strcmp(rfound, pref_img) == 0);

    uint8_t pabl_sha[32], verify_sha[32];
    assert(pabld_update_pinned_pabl_fb(pinned_d, clean_bytes, sizeof(clean_bytes), pabl_sha, err, sizeof(err)) == 0);
    char pabl_fb_path[PATH_MAX];
    snprintf(pabl_fb_path, sizeof(pabl_fb_path), "%s/pabl_fb.img", pinned_d);
    assert(pabld_verify_optional_sha256_sidecar(pabl_fb_path, verify_sha, err, sizeof(err)) == 0);
    assert(memcmp(pabl_sha, verify_sha, 32) == 0);

    rm_rf_simple(td);
    printf("test_pabld_baseline: ALL PASSED\n");
    return 0;
}
