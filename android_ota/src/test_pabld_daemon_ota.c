#define _GNU_SOURCE
#include "pabld_daemon.h"
#include "pabld_ota.h"
#include "pabld_plugin_cli.h"
#include "pabld_util.h"

#include <assert.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void rm_rf_simple(const char *dir)
{
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf \"%s\"", dir);
    assert(system(cmd) == 0);
}

static void read_pipe_line(int rfd, char *out, size_t out_sz)
{
    ssize_t n = read(rfd, out, out_sz - 1);
    assert(n > 0);
    out[n] = '\0';
}

int main(void)
{
    char td_tmpl[] = "/tmp/pabl_test_dmn_XXXXXX";
    char *td = mkdtemp(td_tmpl);
    assert(td != NULL);

    /* 1. update_engine service name whitelist */
    assert(pabld_is_valid_ue_service_name("update_engine") == 1);
    assert(pabld_is_valid_ue_service_name("update_engine_resident") == 1);
    assert(pabld_is_valid_ue_service_name("update_engine_lazy") == 1);
    assert(pabld_is_valid_ue_service_name("zygote") == 0);
    assert(pabld_is_valid_ue_service_name("") == 0);
    assert(pabld_is_valid_ue_service_name(NULL) == 0);

    /* 2. boot_id OTA completion detector */
    char bid[PATH_MAX], cmp[PATH_MAX];
    snprintf(bid, sizeof(bid), "%s/boot_id", td);
    snprintf(cmp, sizeof(cmp), "%s/completed_id", td);
    assert(pabld_write_kv_meta(bid, "1234-5678\n") == 0);
    assert(pabld_check_ota_completed_this_boot(bid, cmp) == 0); /* missing completed */
    assert(pabld_write_kv_meta(cmp, "9999-0000\n") == 0);
    assert(pabld_check_ota_completed_this_boot(bid, cmp) == 0);
    assert(pabld_write_kv_meta(cmp, "  1234-5678 \r\n") == 0);
    assert(pabld_check_ota_completed_this_boot(bid, cmp) == 1);

    /* 3. Synthetic /proc/<pid> inspection: UE busy & PID identity verification */
    char proot[PATH_MAX], fd_dir[PATH_MAX], task_dir[PATH_MAX];
    snprintf(proot, sizeof(proot), "%s/proc", td);
    snprintf(fd_dir, sizeof(fd_dir), "%s/2026/fd", proot);
    snprintf(task_dir, sizeof(task_dir), "%s/2026/task/2026", proot);
    assert(pabld_mkdir_p(fd_dir, 0700) == 0);
    assert(pabld_mkdir_p(task_dir, 0700) == 0);

    char reason[256] = {0};
    assert(pabld_check_proc_ue_busy(proot, 1, reason, sizeof(reason)) == 0);
    assert(pabld_check_proc_ue_busy(proot, 2026, reason, sizeof(reason)) == 0);

    char fd0[PATH_MAX], fd7[PATH_MAX], ch_file[PATH_MAX];
    snprintf(fd0, sizeof(fd0), "%s/0", fd_dir);
    snprintf(fd7, sizeof(fd7), "%s/7", fd_dir);
    snprintf(ch_file, sizeof(ch_file), "%s/children", task_dir);
    assert(symlink("/dev/null", fd0) == 0);
    assert(pabld_write_kv_meta(ch_file, "   \n") == 0);
    assert(pabld_check_proc_ue_busy(proot, 2026, reason, sizeof(reason)) == 0);

    assert(symlink("/dev/block/loop4", fd7) == 0);
    assert(pabld_check_proc_ue_busy(proot, 2026, reason, sizeof(reason)) == 1);
    assert(strcmp(reason, "ue_open_block_fd:/dev/block/loop4") == 0);
    unlink(fd7);

    assert(pabld_write_kv_meta(ch_file, "3001 \n") == 0);
    assert(pabld_check_proc_ue_busy(proot, 2026, reason, sizeof(reason)) == 1);
    assert(strcmp(reason, "ue_active_child") == 0);

    /* verify_pid_is_pabld via comm and NUL-delimited cmdline */
    char p3000[PATH_MAX], comm_f[PATH_MAX], cmd_f[PATH_MAX];
    snprintf(p3000, sizeof(p3000), "%s/3000", proot);
    snprintf(comm_f, sizeof(comm_f), "%s/comm", p3000);
    snprintf(cmd_f, sizeof(cmd_f), "%s/cmdline", p3000);
    assert(pabld_mkdir_p(p3000, 0700) == 0);
    assert(pabld_write_kv_meta(comm_f, "init\n") == 0);
    assert(pabld_verify_pid_is_pabld(3000, proot) == 0);
    assert(pabld_verify_pid_is_pabld(1, proot) == 0);

    int cfd = open(cmd_f, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    assert(cfd >= 0);
    const char raw_cmd[] = "/data/adb/modules/pabl_ota_bridge/bin/pabld\0daemon\0";
    assert(write(cfd, raw_cmd, sizeof(raw_cmd) - 1) == (ssize_t)(sizeof(raw_cmd) - 1));
    close(cfd);
    assert(pabld_verify_pid_is_pabld(3000, proot) == 1);
    unlink(cmd_f);
    assert(pabld_write_kv_meta(comm_f, "pabld\n") == 0);
    assert(pabld_verify_pid_is_pabld(3000, proot) == 1);

    /* 4. src_boot.meta parser & byname symlink snapshot */
    char smeta[PATH_MAX];
    snprintf(smeta, sizeof(smeta), "%s/src_boot.meta", td);
    assert(pabld_write_kv_meta(smeta,
                               "slot=_a\nphys_fp=deadbeef\norig_partition_size=67108864\n"
                               "payload_crc32=0x1234abcd\ncache_size=67108864\ncache_ino=42\n"
                               "cache_mtime_sec=1700000001\ncache_mtime_nsec=999\nstock_sha256=cafebabe\n") == 0);
    char m_slot[16], m_fp[65], m_sha[65];
    uint64_t m_orig = 0, m_csz = 0, m_ino = 0;
    uint32_t m_crc = 0;
    long long m_sec = 0, m_nsec = 0;
    assert(pabld_read_src_boot_meta_at(smeta, m_slot, sizeof(m_slot), m_fp, sizeof(m_fp),
                                       &m_orig, &m_crc, &m_csz, &m_ino,
                                       &m_sec, &m_nsec, m_sha, sizeof(m_sha)) == 0);
    assert(strcmp(m_slot, "_a") == 0 && strcmp(m_fp, "deadbeef") == 0);
    assert(m_orig == 67108864ULL && m_crc == 0x1234abcdU && m_ino == 42ULL);
    assert(m_sec == 1700000001LL && m_nsec == 999LL && strcmp(m_sha, "cafebabe") == 0);

    assert(pabld_write_kv_meta(smeta, "slot=_a\n") == 0); /* missing phys_fp */
    assert(pabld_read_src_boot_meta_at(smeta, m_slot, sizeof(m_slot), m_fp, sizeof(m_fp),
                                       NULL, NULL, NULL, NULL, NULL, NULL, NULL, 0) != 0);

    char byname_d[PATH_MAX], l1[PATH_MAX], l2[PATH_MAX], reg_f[PATH_MAX];
    snprintf(byname_d, sizeof(byname_d), "%s/by-name", td);
    assert(pabld_mkdir_p(byname_d, 0700) == 0);
    snprintf(l1, sizeof(l1), "%s/boot_a", byname_d);
    snprintf(l2, sizeof(l2), "%s/abl_a", byname_d);
    snprintf(reg_f, sizeof(reg_f), "%s/not_a_link", byname_d);
    assert(symlink("/dev/block/sde12", l1) == 0);
    assert(symlink("/dev/block/sde8", l2) == 0);
    assert(pabld_write_kv_meta(reg_f, "regular\n") == 0);
    symlink_ent_t sents[8];
    size_t scnt = pabld_snapshot_byname_symlinks(byname_d, sents, 8);
    assert(scnt == 2);
    assert(pabld_snapshot_byname_symlinks(byname_d, sents, 1) == 1);

    /* 5. Slot resolution & active-slot block write guard */
    setenv("PABL_ACTIVE_SLOT", "a", 1);
    unsetenv("PABL_TARGET_SLOT");
    int slot = -1, act = -1;
    assert(pabld_resolve_slot_arg_ex("active", &slot, &act) == 0 && slot == 0 && act == 0);
    assert(pabld_resolve_slot_arg_ex("target", &slot, &act) == 0 && slot == 1 && act == 0);
    assert(pabld_resolve_slot_arg_ex("_b", &slot, &act) == 0 && slot == 1);
    assert(pabld_resolve_slot_arg_ex("0", &slot, &act) == 0 && slot == 0);
    assert(pabld_resolve_slot_arg_ex("bogus", &slot, &act) != 0);

    char out_dev[PATH_MAX], err[256];
    /* Active slot write blocked without allow_active_write */
    assert(pabld_resolve_block_target("dtbo", "a", "/tmp/fake_dtbo_a", 0, 1,
                                      out_dev, sizeof(out_dev), err, sizeof(err)) != 0);
    assert(strstr(err, "allow-active-slot") != NULL);
    /* Active slot read/backup allowed */
    assert(pabld_resolve_block_target("dtbo", "a", "/tmp/fake_dtbo_a", 0, 0,
                                      out_dev, sizeof(out_dev), err, sizeof(err)) == 0);
    /* Active slot write allowed with allow_active_write=1 */
    assert(pabld_resolve_block_target("dtbo", "a", "/tmp/fake_dtbo_a", 1, 1,
                                      out_dev, sizeof(out_dev), err, sizeof(err)) == 0);
    /* Inactive target slot write allowed by default */
    assert(pabld_resolve_block_target("dtbo", "target", "/tmp/fake_dtbo_b", 0, 1,
                                      out_dev, sizeof(out_dev), err, sizeof(err)) == 0);
    assert(strcmp(out_dev, "/tmp/fake_dtbo_b") == 0);
    unsetenv("PABL_ACTIVE_SLOT");

    /* 6. Control-FD hook commands over in-process pipe */
    int pfd[2];
    assert(pipe2(pfd, O_CLOEXEC) == 0);
    char fd_str[16];
    snprintf(fd_str, sizeof(fd_str), "%d", pfd[1]);
    setenv("PABL_CTL_FD", fd_str, 1);

    char wire[1024];
    char *rep_argv[] = { "pabld", "report", "--level", "warn", "--code", "TEST_WARN", "hello", "world", NULL };
    assert(pabld_cmd_report(8, rep_argv) == 0);
    read_pipe_line(pfd[0], wire, sizeof(wire));
    assert(strcmp(wire, "REPORT level=warn action=continue code=TEST_WARN msg=hello world\n") == 0);

    char *hb_argv[] = { "pabld", "heartbeat", "patching", "dtbo", NULL };
    assert(pabld_cmd_heartbeat(4, hb_argv) == 0);
    read_pipe_line(pfd[0], wire, sizeof(wire));
    assert(strcmp(wire, "HEARTBEAT stage=patching dtbo\n") == 0);

    char *sh_argv[] = { "pabld", "shadow-add", "--part", "dtbo", "--file", "/data/adb/pabl_ota/dtbo.img", NULL };
    assert(pabld_cmd_shadow_add(6, sh_argv) == 0);
    read_pipe_line(pfd[0], wire, sizeof(wire));
    assert(strcmp(wire, "SHADOW_ADD part=dtbo ctx=auto path=/data/adb/pabl_ota/dtbo.img\n") == 0);

    char *meta_argv[] = { "pabld", "plugin-meta", "--key", "mode", "--val", "shadow", NULL };
    assert(pabld_cmd_plugin_meta(6, meta_argv) == 0);
    read_pipe_line(pfd[0], wire, sizeof(wire));
    assert(strcmp(wire, "META key=mode val=shadow\n") == 0);

    char *ntf_argv[] = { "pabld", "notify", "--title", "Hi", "--tag", "my_tag", "Done!", NULL };
    assert(pabld_cmd_notify(7, ntf_argv) == 0);
    read_pipe_line(pfd[0], wire, sizeof(wire));
    assert(strcmp(wire, "NOTIFY tag=my_tag title_b64=SGk= msg=Done!\n") == 0);

    unsetenv("PABL_CTL_FD");
    close(pfd[0]);
    close(pfd[1]);

    rm_rf_simple(td);
    printf("test_pabld_daemon_ota: ALL PASSED\n");
    return 0;
}
