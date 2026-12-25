#define _GNU_SOURCE
#include "pabld_config.h"
#include "pabld_util.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void rm_rf_simple(const char *dir)
{
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\"", dir);
    assert(system(cmd) == 0);
}

int main(void)
{
    char td_tmpl[] = "/tmp/pabl_test_cfg_XXXXXX";
    char *td = mkdtemp(td_tmpl);
    assert(td != NULL);

    char mod_d[PATH_MAX], data_d[PATH_MAX], run_d[PATH_MAX];
    snprintf(mod_d, sizeof(mod_d), "%s/mod", td);
    snprintf(data_d, sizeof(data_d), "%s/data", td);
    snprintf(run_d, sizeof(run_d), "%s/run", td);
    assert(pabld_mkdir_p(mod_d, 0755) == 0);
    assert(pabld_mkdir_p(data_d, 0700) == 0);
    assert(pabld_mkdir_p(run_d, 0700) == 0);
    setenv("PABL_MOD_DIR", mod_d, 1);
    setenv("PABL_DATA_DIR", data_d, 1);
    setenv("PABL_RUN_DIR", run_d, 1);
    setenv("PABL_HOST_TEST", "1", 1);
    pabld_reset_plugin_paths_for_test();

    /* 1. Pinned partition name & CSV validation */
    char err[256] = {0};
    assert(pabld_is_valid_pinned_part_name("abl", err, sizeof(err)) == 1);
    assert(pabld_is_valid_pinned_part_name("xbl_config", err, sizeof(err)) == 1);
    assert(pabld_is_valid_pinned_part_name("recovery", err, sizeof(err)) == 1);
    assert(pabld_is_valid_pinned_part_name("", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name("boot", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name("init_boot", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name("abl_a", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name("xbl_b", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name("-bad", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name(".bad", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name("a/b", err, sizeof(err)) == 0);
    assert(pabld_is_valid_pinned_part_name("abcdefghijklmnopqrstuvwxyz012345", err, sizeof(err)) == 0);

    char names[MAX_PINNED_PARTS][32];
    size_t cnt = 99;
    assert(pabld_parse_pinned_partitions_csv(" none ", names, &cnt, err, sizeof(err)) == 0 && cnt == 0);
    assert(pabld_parse_pinned_partitions_csv("   ", names, &cnt, err, sizeof(err)) == 0 && cnt == 0);
    assert(pabld_parse_pinned_partitions_csv(" abl , xbl , recovery ", names, &cnt, err, sizeof(err)) == 0);
    assert(cnt == 3 && strcmp(names[0], "abl") == 0 && strcmp(names[1], "xbl") == 0 &&
           strcmp(names[2], "recovery") == 0);
    assert(pabld_parse_pinned_partitions_csv("abl,abl", names, &cnt, err, sizeof(err)) != 0);
    assert(pabld_parse_pinned_partitions_csv("abl,,xbl", names, &cnt, err, sizeof(err)) != 0);

    /* Plugin-managed partition conflict rejection */
    char pdir[PATH_MAX], pconf[PATH_MAX], phook[PATH_MAX];
    snprintf(pdir, sizeof(pdir), "%s/plugins/dtbo_mgr", data_d);
    snprintf(pconf, sizeof(pconf), "%s/plugin.conf", pdir);
    snprintf(phook, sizeof(phook), "%s/hook.sh", pdir);
    assert(pabld_mkdir_p(pdir, 0755) == 0);
    assert(chmod(pdir, 0755) == 0);
    assert(pabld_write_kv_meta(pconf, "api_version=1\nevents=ota_post_migrate\nmanaged_partitions=dtbo\n") == 0);
    assert(pabld_write_kv_meta(phook, "#!/bin/sh\nexit 0\n") == 0);
    assert(chmod(phook, 0755) == 0);
    assert(pabld_is_valid_pinned_part_name("dtbo", err, sizeof(err)) == 0);
    assert(strstr(err, "dtbo_mgr") != NULL);

    /* 2. Manifest URL validation */
    assert(pabld_validate_manifest_url("https://example.com/update.json", err, sizeof(err)) == 0);
    assert(pabld_validate_manifest_url("http://127.0.0.1:8080/update.json", err, sizeof(err)) == 0);
    assert(pabld_validate_manifest_url("ftp://example.com/u.json", err, sizeof(err)) != 0);
    assert(pabld_validate_manifest_url("file:///etc/passwd", err, sizeof(err)) != 0);
    assert(pabld_validate_manifest_url("https://example.com/bad space", err, sizeof(err)) != 0);
    assert(pabld_validate_manifest_url("https://example.com/bad\"quote", err, sizeof(err)) != 0);

    /* 3. KMI string validator, uname parser & mock ksud fallback */
    assert(pabld_is_valid_kmi_str("android15-6.6") == 1);
    assert(pabld_is_valid_kmi_str("android14-6.1") == 1);
    assert(pabld_is_valid_kmi_str("auto") == 0);
    assert(pabld_is_valid_kmi_str("6.6-android15") == 0);
    assert(pabld_is_valid_kmi_str("android15-6") == 0);

    char kmi[64];
    assert(pabld_parse_kmi_from_uname_release("6.6.30-android15-8-g0123456789ab", kmi, sizeof(kmi)) == 0);
    assert(strcmp(kmi, "android15-6.6") == 0);
    assert(pabld_parse_kmi_from_uname_release("6.1.75-android14-11-gdeadbeef", kmi, sizeof(kmi)) == 0);
    assert(strcmp(kmi, "android14-6.1") == 0);
    assert(pabld_parse_kmi_from_uname_release("5.15.167.4-microsoft-standard-WSL2", kmi, sizeof(kmi)) != 0);

    pabld_set_default_config_values();
    snprintf(pabld_cfg()->ksud_kmi, sizeof(pabld_cfg()->ksud_kmi), "android15-6.6");
    assert(pabld_detect_ksud_kmi(NULL, kmi, sizeof(kmi), err, sizeof(err)) == 0);
    assert(strcmp(kmi, "android15-6.6") == 0);

    snprintf(pabld_cfg()->ksud_kmi, sizeof(pabld_cfg()->ksud_kmi), "bad_kmi");
    assert(pabld_detect_ksud_kmi(NULL, kmi, sizeof(kmi), err, sizeof(err)) != 0);

    /* Mock ksud fallback when ksud_kmi=auto on non-GKI host kernel */
    char mock_ksud[PATH_MAX];
    snprintf(mock_ksud, sizeof(mock_ksud), "%s/mock_ksud.sh", td);
    assert(pabld_write_kv_meta(mock_ksud,
                               "#!/bin/sh\nif [ \"$1\" = \"boot-info\" ] && [ \"$2\" = \"current-kmi\" ]; then echo android16-6.12; exit 0; fi\nexit 1\n") == 0);
    assert(chmod(mock_ksud, 0755) == 0);
    snprintf(pabld_cfg()->ksud_kmi, sizeof(pabld_cfg()->ksud_kmi), "auto");
    assert(pabld_detect_ksud_kmi(mock_ksud, kmi, sizeof(kmi), err, sizeof(err)) == 0);
    assert(strncmp(kmi, "android", 7) == 0);

    /* 4. Config loading, batch KV update, policy reload & GPT holes profile resolution */
    char cfg_file[PATH_MAX];
    snprintf(cfg_file, sizeof(cfg_file), "%s/config.conf", td);
    pabld_load_config_from_path(cfg_file); /* missing -> defaults */
    assert(pabld_cfg()->pinned_count == 2);
    assert(strcmp(pabld_cfg()->pinned[0].part_base, "abl") == 0);
    assert(strcmp(pabld_cfg()->pinned[1].part_base, "xbl") == 0);
    assert(pabld_cfg()->check_oem_pubkey == 1);
    assert(pabld_cfg()->ksud_patch_ota == 1);

    assert(pabld_write_kv_meta(cfg_file,
                               "# keep comment\ncustom_key=keep_me\ndevice_id=tb522\npinned_partitions=abl\npinned_partitions=dup_old\n") == 0);
    const char *ukeys[] = { "pinned_partitions", "ksud_patch_ota", "use_pinned_pabl_fb" };
    const char *uvals[] = { "abl,xbl,recovery", "0", "1" };
    assert(pabld_update_config_kv_batch(cfg_file, ukeys, uvals, 3, err, sizeof(err)) == 0);

    pabld_load_config_from_path(cfg_file);
    assert(pabld_cfg()->pinned_count == 3);
    assert(strcmp(pabld_cfg()->pinned[2].part_base, "recovery") == 0);
    assert(strcmp(pabld_cfg()->pinned[2].selinux_ctx, SELINUX_CTX_RECOVERY_BLK) == 0);
    assert(pabld_cfg()->ksud_patch_ota == 0);
    assert(pabld_cfg()->use_pinned_pabl_fb == 1);
    assert(pabld_cfg()->gpt_holes_config_error == 0);
    assert(pabld_cfg()->gpt_hole_count > 0); /* tb522 built-in GPT holes resolved! */

    /* Policy-only reload updates policy booleans/kmi without clobbering runtime pinned_count */
    const char *pkeys[] = { "pinned_partitions", "ksud_patch_ota", "ksud_kmi" };
    const char *pvals[] = { "none", "1", "android15-6.6" };
    assert(pabld_update_config_kv_batch(cfg_file, pkeys, pvals, 3, err, sizeof(err)) == 0);
    pabld_reload_policy_fields_from_config_path(cfg_file);
    assert(pabld_cfg()->pinned_count == 3); /* unchanged by policy-only reload */
    assert(pabld_cfg()->ksud_patch_ota == 1);
    assert(strcmp(pabld_cfg()->ksud_kmi, "android15-6.6") == 0);

    /* Invalid gpt_holes spec sets gpt_holes_config_error */
    const char *bkeys[] = { "gpt_holes" };
    const char *bvals[] = { "not_a_valid_hole_spec:xyz" };
    assert(pabld_update_config_kv_batch(cfg_file, bkeys, bvals, 1, err, sizeof(err)) == 0);
    pabld_load_config_from_path(cfg_file);
    assert(pabld_cfg()->gpt_holes_config_error == 1);
    assert(pabld_cfg()->gpt_hole_count == 0);

    /* 5. Directory entry comparator */
    pabld_list_dir_ent_t ents[4] = {
        { .name = "old.img", .is_dir = 0, .size = 10, .mtime = 100 },
        { .name = "zeta_dir", .is_dir = 1, .size = 0, .mtime = 50 },
        { .name = "new.img", .is_dir = 0, .size = 20, .mtime = 200 },
        { .name = "Alpha_dir", .is_dir = 1, .size = 0, .mtime = 10 },
    };
    qsort(ents, 4, sizeof(ents[0]), pabld_cmp_list_dir_ent);
    assert(strcmp(ents[0].name, "Alpha_dir") == 0);
    assert(strcmp(ents[1].name, "zeta_dir") == 0);
    assert(strcmp(ents[2].name, "new.img") == 0);
    assert(strcmp(ents[3].name, "old.img") == 0);

    rm_rf_simple(td);
    printf("test_pabld_config: ALL PASSED\n");
    return 0;
}
