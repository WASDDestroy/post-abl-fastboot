#define _GNU_SOURCE
#include "pabld_daemon.h"
#include "common.h"
#include "event_bus.h"
#include "gpt_migrate.h"
#include "pabld_baseline.h"
#include "pabld_config.h"
#include "pabld_misc_ops.h"
#include "pabld_ota.h"
#include "pabld_util.h"
#include "plugin_mgr.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#ifndef __NR_pidfd_open
#define __NR_pidfd_open 434
#endif

static pthread_mutex_t g_ue_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_ue_cond;
static int g_ue_cond_init = 0;
static pid_t g_hooked_ue_pid = -1;
static uint64_t g_prepare_seq = 0;
static int g_global_ue_mounted = 0;
static int g_ue_hook_active = 0;
#ifdef __ANDROID__
static int g_ue_reinject_req = 0;
static int g_daemon_force_reinject = 0;
static char g_daemon_ue_service_hint[64] = {0};
static char g_ue_service_name[64] = "update_engine";
#endif
static volatile sig_atomic_t g_running = 1;
static volatile int g_listen_fd = -1;
static volatile sig_atomic_t g_boot_completed_fired = 0;

static void ensure_global_ue_unmounted_locked(void)
{
    for (int i = 0; i < 4; i++) {
        if (umount2(PABL_SYS_UE_PATH, MNT_DETACH) != 0) {
            break;
        }
    }
    g_global_ue_mounted = 0;
}

#ifdef __ANDROID__
static int prepare_tmpfs_hook_assets(void)
{
    if (access(PABL_SHIM_PATH, X_OK) != 0) {
        pabld_log_msg("ERROR", "missing executable shim %s: %s", PABL_SHIM_PATH, strerror(errno));
        return -1;
    }
    if (access(PABL_LIB64_HOOK_FILE, R_OK) != 0) {
        pabld_log_msg("ERROR", "missing hook .so %s: %s", PABL_LIB64_HOOK_FILE, strerror(errno));
        return -1;
    }
    (void)chown(PABL_RUN_DIR, 0, 0);
    (void)chmod(PABL_RUN_DIR, 0700);
    (void)chown(PABL_SHIM_PATH, 0, 2000);
    (void)chmod(PABL_SHIM_PATH, 0755);
    (void)lsetxattr(PABL_SHIM_PATH, "security.selinux", SELINUX_CTX_UE_EXEC,
                    strlen(SELINUX_CTX_UE_EXEC) + 1, 0);
    (void)chown(PABL_LIB64_LAYER_DIR, 0, 0);
    (void)chmod(PABL_LIB64_LAYER_DIR, 0755);
    (void)lsetxattr(PABL_LIB64_LAYER_DIR, "security.selinux", SELINUX_CTX_SYS_LIB,
                    strlen(SELINUX_CTX_SYS_LIB) + 1, 0);
    (void)chown(PABL_LIB64_HOOK_FILE, 0, 0);
    (void)chmod(PABL_LIB64_HOOK_FILE, 0644);
    (void)lsetxattr(PABL_LIB64_HOOK_FILE, "security.selinux", SELINUX_CTX_SYS_LIB,
                    strlen(SELINUX_CTX_SYS_LIB) + 1, 0);
    return 0;
}
#endif

static int handle_prepare_ns(pid_t target_pid)
{
    struct stat st_shim;
    int have_shim_stat = (stat(PABL_SHIM_PATH, &st_shim) == 0);

    symlink_ent_t *ents_a = calloc(MAX_SYMLINK_ENTS, sizeof(symlink_ent_t));
    symlink_ent_t *ents_b = calloc(MAX_SYMLINK_ENTS, sizeof(symlink_ent_t));
    if (!ents_a || !ents_b) {
        free(ents_a);
        free(ents_b);
        return -1;
    }

    char plat_byname[PATH_MAX];
    int has_plat_byname = (pabld_resolve_platform_byname_dir(plat_byname, sizeof(plat_byname)) == 0 &&
                           strcmp(plat_byname, PABL_BYNAME_DIR_A) != 0);

    size_t cnt_a = pabld_snapshot_byname_symlinks(PABL_BYNAME_DIR_A, ents_a, MAX_SYMLINK_ENTS);
    size_t cnt_b = has_plat_byname
                       ? pabld_snapshot_byname_symlinks(plat_byname, ents_b, MAX_SYMLINK_ENTS)
                       : 0;

    char ns_path[64];
    snprintf(ns_path, sizeof(ns_path), "/proc/%d/ns/mnt", (int)target_pid);
    int ns_fd = open(ns_path, O_RDONLY | O_CLOEXEC);
    if (ns_fd < 0) {
        pabld_log_msg("ERROR", "open %s failed: %s", ns_path, strerror(errno));
        free(ents_a);
        free(ents_b);
        return -1;
    }

    pid_t child = fork();
    if (child < 0) {
        close(ns_fd);
        free(ents_a);
        free(ents_b);
        return -1;
    }

    if (child == 0) {
        if (setns(ns_fd, CLONE_NEWNS) != 0) {
            _exit(2);
        }
        close(ns_fd);
        if (mount(NULL, "/", NULL, MS_REC | MS_SLAVE, NULL) != 0) {
            _exit(6);
        }
        if (umount2(PABL_SYS_UE_PATH, MNT_DETACH) != 0) {
            int uerr = errno;
            struct stat st_now;
            int already_peeled = (have_shim_stat &&
                                  stat(PABL_SYS_UE_PATH, &st_now) == 0 &&
                                  (st_now.st_dev != st_shim.st_dev ||
                                   st_now.st_ino != st_shim.st_ino));
            if (!already_peeled) {
                pabld_log_kmsg_only("pabld: private umount %s failed: %s\n",
                                    PABL_SYS_UE_PATH, strerror(uerr));
                _exit(5);
            }
        }
        if (mount("overlay", "/system/lib64", "overlay", MS_RDONLY,
                  "lowerdir=" PABL_LIB64_LAYER_DIR ":/system/lib64") != 0) {
            pabld_log_kmsg_only("pabld: private overlay /system/lib64 failed: %s\n",
                                strerror(errno));
            _exit(7);
        }
        if (pabld_inject_ns_mount(PABL_BYNAME_DIR_A, ents_a, cnt_a) != 0) _exit(3);
        if (has_plat_byname && pabld_inject_ns_mount(plat_byname, ents_b, cnt_b) != 0) _exit(4);
        _exit(0);
    }

    close(ns_fd);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    free(ents_a);
    free(ents_b);

    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        pabld_log_msg("ERROR", "PREPARE_NS child failed status=0x%x for pid %d", status, (int)target_pid);
        return -1;
    }

    pthread_mutex_lock(&g_ue_lock);
    ensure_global_ue_unmounted_locked();
    g_hooked_ue_pid = target_pid;
    g_ue_hook_active = 1;
    g_prepare_seq++;
    if (g_ue_cond_init) {
        pthread_cond_broadcast(&g_ue_cond);
    }
    pthread_mutex_unlock(&g_ue_lock);

    size_t loop_cnt = pabld_ota_get_loop_count();
    pabld_log_msg("INFO",
                  "PREPARE_NS succeeded for update_engine pid=%d (global mount detached, private /system/lib64 overlay active, a=%zu b=%zu loops=%zu)",
                  (int)target_pid, cnt_a, cnt_b, loop_cnt);
    {
        int active_slot = pabld_ota_get_active_slot();
        const pabl_plugin_paths_t *pp = pabld_plugin_paths();
        pabl_plugin_exec_ctx_t pctx;
        pabld_build_plugin_exec_ctx(&pctx, PABL_EVT_UE_HOOK_READY, active_slot,
                                    1 - active_slot, 15000);
        (void)pabl_event_dispatch_async(pp, &pctx);
    }
    return 0;
}

int pabld_check_ota_completed_this_boot(const char *boot_id_path, const char *completed_path)
{
    const char *bid_p = (boot_id_path && boot_id_path[0]) ? boot_id_path : PABL_KERNEL_BOOT_ID_PATH;
    const char *cmp_p = (completed_path && completed_path[0]) ? completed_path : PABL_UE_PREF_BOOT_ID_PATH;
    char cur_id[128] = {0};
    char done_id[128] = {0};
    if (pabld_read_trimmed_line_file(bid_p, cur_id, sizeof(cur_id)) != 0) return 0;
    if (pabld_read_trimmed_line_file(cmp_p, done_id, sizeof(done_id)) != 0) return 0;
    return (strcmp(cur_id, done_id) == 0) ? 1 : 0;
}

int pabld_check_proc_ue_busy(const char *proc_root, pid_t ue_pid, char *reason, size_t reason_sz)
{
    if (ue_pid <= 1) return 0;
    const char *proot = (proc_root && proc_root[0]) ? proc_root : "/proc";

    char fd_dir_path[PATH_MAX];
    snprintf(fd_dir_path, sizeof(fd_dir_path), "%s/%d/fd", proot, (int)ue_pid);
    DIR *dfd = opendir(fd_dir_path);
    if (dfd) {
        struct dirent *de;
        while ((de = readdir(dfd)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            char link_p[PATH_MAX];
            int n = snprintf(link_p, sizeof(link_p), "%s/%s", fd_dir_path, de->d_name);
            if (n < 0 || (size_t)n >= sizeof(link_p)) continue;
            char tgt[PATH_MAX];
            ssize_t rn = readlink(link_p, tgt, sizeof(tgt) - 1);
            if (rn > 0) {
                tgt[rn] = '\0';
                if (strncmp(tgt, "/dev/block/", 11) == 0) {
                    if (reason && reason_sz) {
                        snprintf(reason, reason_sz, "ue_open_block_fd:%s", tgt);
                    }
                    closedir(dfd);
                    return 1;
                }
            }
        }
        closedir(dfd);
    }

    char task_dir_path[PATH_MAX];
    snprintf(task_dir_path, sizeof(task_dir_path), "%s/%d/task", proot, (int)ue_pid);
    DIR *tdir = opendir(task_dir_path);
    if (tdir) {
        struct dirent *de;
        while ((de = readdir(tdir)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            char ch_path[PATH_MAX];
            int n = snprintf(ch_path, sizeof(ch_path), "%s/%s/children", task_dir_path, de->d_name);
            if (n < 0 || (size_t)n >= sizeof(ch_path)) continue;
            int cfd = open(ch_path, O_RDONLY | O_CLOEXEC);
            if (cfd < 0) continue;
            char cbuf[256];
            ssize_t rn = read(cfd, cbuf, sizeof(cbuf) - 1);
            close(cfd);
            if (rn > 0) {
                cbuf[rn] = '\0';
                for (ssize_t i = 0; i < rn; i++) {
                    if (!isspace((unsigned char)cbuf[i])) {
                        if (reason && reason_sz) {
                            snprintf(reason, reason_sz, "ue_active_child");
                        }
                        closedir(tdir);
                        return 1;
                    }
                }
            }
        }
        closedir(tdir);
    }

    return 0;
}

#ifdef __ANDROID__
static pid_t find_service_pid(const char *svc_name, const char *comm_fallback, int require_uid0);
#endif

static int evaluate_daemon_ota_busy(char *reason, size_t reason_sz)
{
    if (reason && reason_sz) reason[0] = '\0';

    if (pabld_ota_check_busy(reason, reason_sz)) {
        if (reason && reason_sz && strcmp(reason, "migrate_in_progress") == 0) {
            return 1;
        }
        if (pabld_check_ota_completed_this_boot(NULL, NULL)) {
            if (reason && reason_sz) snprintf(reason, reason_sz, "ota_completed_pending_reboot");
            return 1;
        }
        return 1;
    }

    if (pabld_check_ota_completed_this_boot(NULL, NULL)) {
        if (reason && reason_sz) snprintf(reason, reason_sz, "ota_completed_pending_reboot");
        return 1;
    }

    pthread_mutex_lock(&g_ue_lock);
    pid_t ue_pid = g_hooked_ue_pid;
    pthread_mutex_unlock(&g_ue_lock);

#ifdef __ANDROID__
    if (ue_pid <= 1) {
        static const char *const svcs[] = {
            "update_engine",
            "update_engine_resident",
            "update_engine_lazy",
        };
        for (size_t i = 0; i < sizeof(svcs) / sizeof(svcs[0]); i++) {
            ue_pid = find_service_pid(svcs[i], "update_engine", 1);
            if (ue_pid > 1) break;
        }
    }
#endif

    if (pabld_check_proc_ue_busy("/proc", ue_pid, reason, reason_sz)) {
        return 1;
    }
    return 0;
}

static void *client_thread(void *arg)
{
    int cfd = (int)(intptr_t)arg;
    struct ucred cred;
    socklen_t clen = sizeof(cred);
    if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) != 0 || cred.uid != 0) {
        const char *msg = "ERR unauthorized peer\n";
        (void)write(cfd, msg, strlen(msg));
        close(cfd);
        return NULL;
    }

    char req[1024] = {0};
    ssize_t n = read(cfd, req, sizeof(req) - 1);
    if (n <= 0) {
        close(cfd);
        return NULL;
    }
    req[n] = '\0';
    char *cmd = pabld_trim_ws(req);

    if (strncmp(cmd, "PREPARE_NS ", 11) == 0) {
        pid_t pid = (pid_t)atoi(cmd + 11);
        if (pid <= 1 || handle_prepare_ns(pid) != 0) {
            const char *msg = "ERR prepare_ns failed\n";
            (void)write(cfd, msg, strlen(msg));
        } else {
            const char *msg = "OK\n";
            (void)write(cfd, msg, strlen(msg));
        }
    } else if (strncmp(cmd, "PRE_OTA ", 8) == 0) {
        int slot = atoi(cmd + 8);
        char err[384] = {0};
        if (pabld_handle_pre_ota(slot, err, sizeof(err)) != 0) {
            char resp[448];
            snprintf(resp, sizeof(resp), "ERR %s\n", err[0] ? err : "pre_ota failed");
            (void)write(cfd, resp, strlen(resp));
        } else {
            const char *msg = "OK\n";
            (void)write(cfd, msg, strlen(msg));
        }
    } else if (strncmp(cmd, "MIGRATE ", 8) == 0) {
        int slot = atoi(cmd + 8);
        char err[384] = {0};
        if (pabld_handle_migrate(slot, err, sizeof(err)) != 0) {
            char resp[448];
            snprintf(resp, sizeof(resp), "ERR %s\n", err[0] ? err : "migration failed");
            (void)write(cfd, resp, strlen(resp));
        } else {
            const char *msg = "OK\n";
            (void)write(cfd, msg, strlen(msg));
        }
    } else if (strncmp(cmd, "POST_SWITCH ", 12) == 0) {
        int slot = atoi(cmd + 12);
        const char *msg = "OK\n";
        (void)write(cfd, msg, strlen(msg));
        int active_slot = pabld_ota_get_active_slot();
        if ((slot == 0 || slot == 1) && slot != active_slot) {
            const pabl_plugin_paths_t *pp = pabld_plugin_paths();
            pabl_plugin_exec_ctx_t pctx;
            pabld_build_plugin_exec_ctx(&pctx, PABL_EVT_OTA_SLOT_SWITCHED, active_slot, slot, 15000);
            (void)pabl_event_dispatch_async(pp, &pctx);
        }
    } else if (strcmp(cmd, "BOOT_COMPLETED") == 0) {
        const char *msg = "OK\n";
        (void)write(cfd, msg, strlen(msg));
        if (__atomic_exchange_n(&g_boot_completed_fired, 1, __ATOMIC_ACQ_REL) == 0 && g_running) {
            pabl_gpt_layout_t layout = pabld_detect_runtime_gpt_layout();
            const char *mig_notice = PABL_WORK_DIR "/gpt_migrated.notice";
            if (layout == PABL_GPT_LAYOUT_LEGACY_HOLE) {
                (void)pabl_send_shell_notification_async(
                    "PABL-FB GPT Migration Required",
                    "Legacy hole GPT detected. Run `pabld migrate-gpt --apply` (or `fastboot oem migrate-gpt`) and reboot to switch to renamed partitions (xbmeta_a/qvmfw).",
                    "pabl_gpt_migrate",
                    PABL_NOTIFY_DEFAULT_UID, 0, NULL);
                pabld_log_msg("WARN", "Queued boot notification: legacy hole GPT requires migration & reboot");
            } else if (layout == PABL_GPT_LAYOUT_RENAMED && access(mig_notice, F_OK) == 0) {
                unlink(mig_notice);
                (void)pabl_send_shell_notification_async(
                    "PABL-FB GPT Migrated",
                    "LUN4 GPT migrated to zero-hole renamed layout (xbmeta_a/qvmfw). Legacy backup saved under /data/adb/pabl_ota/backups.",
                    "pabl_gpt_migrate",
                    PABL_NOTIFY_DEFAULT_UID, 0, NULL);
                pabld_log_msg("INFO", "Queued boot notification: LUN4 GPT migration completed");
            }
            int active_slot = pabld_ota_get_active_slot();
            const pabl_plugin_paths_t *pp = pabld_plugin_paths();
            pabl_plugin_exec_ctx_t bctx;
            pabld_build_plugin_exec_ctx(&bctx, PABL_EVT_BOOT_COMPLETED, active_slot,
                                        1 - active_slot, 30000);
            (void)pabl_event_dispatch_async(pp, &bctx);
        }
    } else if (strncmp(cmd, "PLUGIN_REPORT ", 14) == 0) {
        char *p = cmd + 14;
        char tx_id[64] = {0}, pid_str[64] = {0}, ev_str[48] = {0};
        char lvl[16] = {0}, act[16] = {0}, code[48] = {0};
        int consumed = 0;
        if (sscanf(p, "%63s %63s %47s %15s %15s %47s%n",
                   tx_id, pid_str, ev_str, lvl, act, code, &consumed) == 6 &&
            pabl_plugin_id_valid(pid_str)) {
            const char *msg_tail = p + consumed;
            while (*msg_tail == ' ' || *msg_tail == '\t') msg_tail++;
            char clean_msg[256] = {0};
            pabl_plugin_sanitize_line(msg_tail, clean_msg, sizeof(clean_msg));
            const pabl_plugin_paths_t *pp = pabld_plugin_paths();
            (void)pabl_plugin_record_external_report(pp, pid_str, ev_str,
                                                     lvl, code, clean_msg);
            if (strcmp(lvl, "error") == 0) {
                pabld_log_msg("ERROR", "plugin[%s] external report (%s/%s): %s",
                              pid_str, ev_str, code, clean_msg);
                pabld_update_module_prop_description(NULL);
            } else if (strcmp(lvl, "warn") == 0) {
                pabld_log_msg("WARN", "plugin[%s] external report (%s/%s): %s",
                              pid_str, ev_str, code, clean_msg);
            } else {
                pabld_log_msg("INFO", "plugin[%s] external report (%s/%s): %s",
                              pid_str, ev_str, code, clean_msg);
            }
            (void)tx_id;
            (void)act;
            const char *okm = "OK\n";
            (void)write(cfd, okm, strlen(okm));
        } else {
            const char *errm = "ERR invalid PLUGIN_REPORT syntax\n";
            (void)write(cfd, errm, strlen(errm));
        }
    } else if (strcmp(cmd, "UE_STATUS") == 0) {
        pthread_mutex_lock(&g_ue_lock);
        int hooked = g_ue_hook_active;
        pid_t pid = g_hooked_ue_pid;
        int gmnt = g_global_ue_mounted;
        pthread_mutex_unlock(&g_ue_lock);

        int holes_ready = 0;
        size_t loops = 0;
        char lun4[128];
        pabld_ota_get_shadow_status(&holes_ready, &loops, lun4, sizeof(lun4));
        char resp[256];
        snprintf(resp, sizeof(resp),
                 "OK hooked=%d pid=%d global_mount=%d holes_ready=%d loops=%zu lun4=%s\n",
                 hooked, (int)pid, gmnt, holes_ready, loops, lun4);
        (void)write(cfd, resp, strlen(resp));
    } else if (strcmp(cmd, "RELOAD") == 0) {
        char err[256] = {0};
        size_t loops = 0;
        int reinject = 0;
        if (pabld_handle_reload(&loops, &reinject, err, sizeof(err)) != 0) {
            char resp[320];
            snprintf(resp, sizeof(resp), "ERR %s\n", err[0] ? err : "reload failed");
            (void)write(cfd, resp, strlen(resp));
        } else {
#ifdef __ANDROID__
            if (reinject) {
                pthread_mutex_lock(&g_ue_lock);
                g_ue_reinject_req = 1;
                pthread_mutex_unlock(&g_ue_lock);
            }
#else
            (void)reinject;
#endif
            char resp[128];
            snprintf(resp, sizeof(resp), "OK reloaded loops=%zu\n", loops);
            (void)write(cfd, resp, strlen(resp));
        }
    } else if (strcmp(cmd, "OTA_BUSY") == 0) {
        char reason[256] = {0};
        if (evaluate_daemon_ota_busy(reason, sizeof(reason))) {
            char resp[320];
            snprintf(resp, sizeof(resp), "BUSY %s\n", reason[0] ? reason : "busy");
            (void)write(cfd, resp, strlen(resp));
        } else {
            const char *msg = "OK idle\n";
            (void)write(cfd, msg, strlen(msg));
        }
    } else if (strcmp(cmd, "SHUTDOWN") == 0) {
        const char *msg = "OK shutting_down\n";
        (void)write(cfd, msg, strlen(msg));
        g_running = 0;
        pthread_mutex_lock(&g_ue_lock);
        if (g_ue_cond_init) {
            pthread_cond_broadcast(&g_ue_cond);
        }
        pthread_mutex_unlock(&g_ue_lock);
        int lfd = g_listen_fd;
        if (lfd >= 0) shutdown(lfd, SHUT_RDWR);
        kill(getpid(), SIGTERM);
    } else if (strcmp(cmd, "PING") == 0) {
        const char *msg = "OK PONG\n";
        (void)write(cfd, msg, strlen(msg));
    } else {
        const char *msg = "ERR unknown command\n";
        (void)write(cfd, msg, strlen(msg));
    }

    close(cfd);
    return NULL;
}

static void on_sig(int sig)
{
    (void)sig;
    g_running = 0;
}

#ifdef __ANDROID__
static pthread_mutex_t g_shutdown_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_shutdown_triggered = 0;

static void powerctl_read_cb(void *cookie, const char *name, const char *value, uint32_t serial)
{
    (void)name;
    (void)serial;
    char *out = (char *)cookie;
    if (out && value) {
        snprintf(out, PROP_VALUE_MAX, "%s", value);
    }
}

static int check_prop_nonempty(const prop_info **ppi, const char *prop_name,
                               char *out, size_t out_sz)
{
    if (*ppi == NULL) {
        *ppi = __system_property_find(prop_name);
    }
    if (*ppi == NULL) {
        return 0;
    }
    out[0] = '\0';
    __system_property_read_callback(*ppi, powerctl_read_cb, out);
    (void)out_sz;
    return out[0] != '\0';
}

static void maybe_arm_pabl_reboot_for_prop(const char *prop_name, const char *prop_val)
{
    if (!pabl_prop_requests_pabl_reboot(prop_name, prop_val)) {
        return;
    }

    int slot = pabld_ota_get_active_slot();
    int has_pabl = 0;
    if (slot >= 0) {
        has_pabl = pabld_probe_slot_has_pabl(NULL, pabld_slot_suffix(slot), NULL, NULL);
    } else {
        has_pabl = pabld_probe_slot_has_pabl(NULL, "_a", NULL, NULL) ||
                   pabld_probe_slot_has_pabl(NULL, "_b", NULL, NULL);
    }
    if (!has_pabl) {
        pabld_log_kmsg_only("pabld: %s='%s' ignored (active slot %s does not host PABL-FB)\n",
                            prop_name, prop_val, (slot >= 0) ? pabld_slot_suffix(slot) : "unknown");
        return;
    }

    pabl_misc_cfg_t cfg;
    char err[256] = {0};
    if (pabld_arm_misc_oneshot_pabl_path(NULL, &cfg, err, sizeof(err)) != 0) {
        pabld_log_kmsg_only("pabld: %s='%s' failed to arm misc+0x1000: %s\n",
                            prop_name, prop_val, err);
        return;
    }

    pabld_log_kmsg_only("pabld: %s='%s' armed misc+0x1000 one-shot PABL-FB (primary_boot_os=%s)\n",
                        prop_name, prop_val, pabl_primary_boot_name(cfg.primary_boot_esp));
}

static void trigger_daemon_shutdown(const char *trigger_name, const char *val)
{
    pthread_mutex_lock(&g_shutdown_lock);
    if (g_shutdown_triggered) {
        pthread_mutex_unlock(&g_shutdown_lock);
        return;
    }
    g_shutdown_triggered = 1;
    pthread_mutex_unlock(&g_shutdown_lock);

    pabld_log_kmsg_only("pabld: shutdown trigger (%s='%s') detected, detaching loops and exiting\n",
                        trigger_name, val);
    maybe_arm_pabl_reboot_for_prop(trigger_name, val);
    g_running = 0;
    pthread_mutex_lock(&g_ue_lock);
    if (g_ue_cond_init) {
        pthread_cond_broadcast(&g_ue_cond);
    }
    pthread_mutex_unlock(&g_ue_lock);
    int fd = g_listen_fd;
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
    kill(getpid(), SIGTERM);
}

static void *kmsg_powerctl_watch_thread(void *arg)
{
    (void)arg;
    int kfd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (kfd < 0) {
        pabld_log_msg("WARN", "failed to open /dev/kmsg for sys.powerctl watch: %s", strerror(errno));
        return NULL;
    }
    (void)lseek(kfd, 0, SEEK_END);

    while (g_running) {
        struct pollfd pf;
        pf.fd = kfd;
        pf.events = POLLIN;
        pf.revents = 0;
        int pr = poll(&pf, 1, 500);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            continue;
        }
        if (!(pf.revents & POLLIN)) {
            if (pf.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
            continue;
        }

        for (;;) {
            char buf[4096];
            ssize_t n = read(kfd, buf, sizeof(buf) - 1);
            if (n < 0) {
                if (errno == EINTR || errno == EPIPE) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                close(kfd);
                return NULL;
            }
            if (n == 0) {
                break;
            }
            buf[n] = '\0';

            char val[PROP_VALUE_MAX];
            if (pabl_extract_kmsg_powerctl(buf, val, sizeof(val)) &&
                pabl_powerctl_is_shutdown_cmd(val)) {
                close(kfd);
                trigger_daemon_shutdown("sys.powerctl", val);
                return NULL;
            }
        }
    }

    close(kfd);
    return NULL;
}

static void *powerctl_watch_thread(void *arg)
{
    (void)arg;
    const prop_info *pi_powerctl = NULL;
    const prop_info *pi_shutdown = NULL;
    const prop_info *pi_vold = NULL;
    uint32_t area_serial = 0;
    int saw_vold_running = 0;

    while (g_running) {
        char val[PROP_VALUE_MAX] = {0};
        const char *trigger_name = NULL;

        if (check_prop_nonempty(&pi_powerctl, "sys.powerctl", val, sizeof(val)) &&
            pabl_powerctl_is_shutdown_cmd(val)) {
            trigger_name = "sys.powerctl";
        } else if (check_prop_nonempty(&pi_shutdown, "sys.shutdown.requested", val, sizeof(val))) {
            trigger_name = "sys.shutdown.requested";
        } else if (check_prop_nonempty(&pi_vold, "init.svc.vold", val, sizeof(val))) {
            if (strcmp(val, "running") == 0) {
                saw_vold_running = 1;
            } else if (saw_vold_running) {
                trigger_name = "init.svc.vold";
            }
        }

        if (trigger_name != NULL) {
            trigger_daemon_shutdown(trigger_name, val);
            break;
        }

        struct timespec ts = { 0, 200000000 };
        uint32_t next_serial = area_serial;
        if (__system_property_wait(NULL, area_serial, &next_serial, &ts)) {
            area_serial = next_serial;
        }
    }
    return NULL;
}

typedef struct {
    char  *buf;
    size_t sz;
} prop_read_ctx_t;

static void generic_prop_read_cb(void *cookie, const char *name, const char *value, uint32_t serial)
{
    (void)name;
    (void)serial;
    prop_read_ctx_t *ctx = (prop_read_ctx_t *)cookie;
    if (ctx && ctx->buf && ctx->sz > 0) {
        snprintf(ctx->buf, ctx->sz, "%s", value ? value : "");
    }
}

static int read_prop_value(const char *prop_name, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return -1;
    out[0] = '\0';
    const prop_info *pi = __system_property_find(prop_name);
    if (!pi) return -1;
    prop_read_ctx_t ctx = { out, out_sz };
    __system_property_read_callback(pi, generic_prop_read_cb, &ctx);
    return 0;
}

static void get_monotonic_deadline(struct timespec *ts, int timeout_ms)
{
    clock_gettime(CLOCK_MONOTONIC, ts);
    ts->tv_sec += timeout_ms / 1000;
    ts->tv_nsec += (long)(timeout_ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

static void sleep_interruptible_ms(int total_ms)
{
    int rem = total_ms;
    while (g_running && rem > 0) {
        int step = (rem > 50) ? 50 : rem;
        usleep((useconds_t)step * 1000U);
        rem -= step;
    }
}

static int wait_prop_eq(const char *prop_name, const char *expected, int timeout_ms)
{
    int64_t deadline = pabld_monotonic_now_ms() + (int64_t)timeout_ms;
    uint32_t area_serial = 0;

    while (g_running) {
        char val[PROP_VALUE_MAX] = {0};
        if (read_prop_value(prop_name, val, sizeof(val)) == 0 && strcmp(val, expected) == 0) {
            return 0;
        }
        int64_t rem = deadline - pabld_monotonic_now_ms();
        if (rem <= 0) {
            return -1;
        }
        int64_t wait_ms = (rem > 200) ? 200 : rem;
        struct timespec ts;
        ts.tv_sec = (time_t)(wait_ms / 1000);
        ts.tv_nsec = (long)(wait_ms % 1000) * 1000000L;
        uint32_t next_serial = area_serial;
        if (__system_property_wait(NULL, area_serial, &next_serial, &ts)) {
            area_serial = next_serial;
        }
    }
    return -1;
}

static pid_t find_service_pid(const char *svc_name, const char *comm_fallback, int require_uid0)
{
    char prop_key[128];
    char val[PROP_VALUE_MAX] = {0};
    snprintf(prop_key, sizeof(prop_key), "init.svc_debug_pid.%s", svc_name);
    if (read_prop_value(prop_key, val, sizeof(val)) == 0 && val[0] != '\0') {
        long p = strtol(val, NULL, 10);
        if (p > 1 && kill((pid_t)p, 0) == 0) {
            return (pid_t)p;
        }
    }

    if (!comm_fallback) return -1;
    DIR *d = opendir("/proc");
    if (!d) return -1;
    pid_t found = -1;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        char *endp = NULL;
        long p = strtol(de->d_name, &endp, 10);
        if (!endp || *endp != '\0' || p <= 1) continue;

        if (require_uid0) {
            char pdir[64];
            struct stat st;
            snprintf(pdir, sizeof(pdir), "/proc/%ld", p);
            if (stat(pdir, &st) != 0 || st.st_uid != 0) continue;
        }

        char cpath[64];
        snprintf(cpath, sizeof(cpath), "/proc/%ld/comm", p);
        int fd = open(cpath, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        char comm[64] = {0};
        ssize_t n = read(fd, comm, sizeof(comm) - 1);
        close(fd);
        if (n > 0) {
            comm[n] = '\0';
            char *t = pabld_trim_ws(comm);
            if (strcmp(t, comm_fallback) == 0) {
                found = (pid_t)p;
                break;
            }
        }
    }
    closedir(d);
    return found;
}

static int is_pid_mnt_ns_isolated_from_init(pid_t pid)
{
    if (pid <= 1) return 0;
    char ns1[128] = {0};
    char ns2[128] = {0};
    char p2[64];
    snprintf(p2, sizeof(p2), "/proc/%d/ns/mnt", (int)pid);
    ssize_t n1 = readlink("/proc/1/ns/mnt", ns1, sizeof(ns1) - 1);
    ssize_t n2 = readlink(p2, ns2, sizeof(ns2) - 1);
    if (n1 <= 0 || n2 <= 0) return 0;
    ns1[n1] = '\0';
    ns2[n2] = '\0';
    return strcmp(ns1, ns2) != 0;
}

static int is_proc_loaded_hook(pid_t pid)
{
    if (pid <= 1) return 0;
    char mpath[64];
    snprintf(mpath, sizeof(mpath), "/proc/%d/maps", (int)pid);
    FILE *fp = fopen(mpath, "r");
    if (!fp) return 0;
    char line[512];
    int found = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, "libpabl_ue_hook.so") != NULL) {
            found = 1;
            break;
        }
    }
    fclose(fp);
    return found;
}

static int is_shutdown_active(void)
{
    if (!g_running || g_shutdown_triggered) return 1;
    char val[PROP_VALUE_MAX] = {0};
    if (read_prop_value("sys.powerctl", val, sizeof(val)) == 0 && val[0] != '\0') return 1;
    if (read_prop_value("sys.shutdown.requested", val, sizeof(val)) == 0 && val[0] != '\0') return 1;
    return 0;
}

static int detect_ue_service_name(char *out_svc, size_t out_sz,
                                  char *out_state, size_t state_sz)
{
    static const char *const candidates[] = {
        "update_engine",
        "update_engine_resident",
        "update_engine_lazy",
    };
    const size_t n = sizeof(candidates) / sizeof(candidates[0]);

    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && g_daemon_ue_service_hint[0] != '\0') {
            char prop_key[96];
            char val[PROP_VALUE_MAX] = {0};
            snprintf(prop_key, sizeof(prop_key), "init.svc.%s", g_daemon_ue_service_hint);
            if (read_prop_value(prop_key, val, sizeof(val)) == 0 && val[0] != '\0') {
                if (out_svc && out_sz > 0) {
                    snprintf(out_svc, out_sz, "%s", g_daemon_ue_service_hint);
                }
                if (out_state && state_sz > 0) {
                    snprintf(out_state, state_sz, "%s", val);
                }
                return 1;
            }
        }
        for (size_t i = 0; i < n; i++) {
            char prop_key[96];
            char val[PROP_VALUE_MAX] = {0};
            snprintf(prop_key, sizeof(prop_key), "init.svc.%s", candidates[i]);
            if (read_prop_value(prop_key, val, sizeof(val)) == 0 && val[0] != '\0') {
                if ((pass == 0 && strcmp(val, "running") == 0) || pass == 1) {
                    if (out_svc && out_sz > 0) {
                        snprintf(out_svc, out_sz, "%s", candidates[i]);
                    }
                    if (out_state && state_sz > 0) {
                        snprintf(out_state, state_sz, "%s", val);
                    }
                    return 1;
                }
            }
        }
    }
    if (out_svc && out_sz > 0) out_svc[0] = '\0';
    if (out_state && state_sz > 0) out_state[0] = '\0';
    return 0;
}

static int wait_for_zygote_and_ue_ready(void)
{
    char svc_name[64] = {0};
    char svc_state[PROP_VALUE_MAX] = {0};

    while (g_running) {
        if (detect_ue_service_name(svc_name, sizeof(svc_name),
                                   svc_state, sizeof(svc_state))) {
            if (strcmp(svc_state, "running") == 0) {
                break;
            }
            char bc[PROP_VALUE_MAX] = {0};
            if (read_prop_value("sys.boot_completed", bc, sizeof(bc)) == 0 &&
                strcmp(bc, "1") == 0) {
                break;
            }
        }
        sleep_interruptible_ms(200);
    }
    if (!g_running) return -1;

    pthread_mutex_lock(&g_ue_lock);
    snprintf(g_ue_service_name, sizeof(g_ue_service_name), "%s", svc_name);
    pthread_mutex_unlock(&g_ue_lock);
    pabld_log_msg("INFO", "Detected update_engine service '%s' (state=%s)", svc_name, svc_state);

    int confirmed = 0;
    pid_t last_zpid = -1;
    for (int i = 0; i < 100 && g_running; i++) {
        pid_t zpid = find_service_pid("zygote", "zygote64", 1);
        if (zpid <= 1) {
            zpid = find_service_pid("zygote", "zygote", 1);
        }
        last_zpid = zpid;
        int z_ok = (zpid > 1 && is_pid_mnt_ns_isolated_from_init(zpid));

        int z2_ok = 1;
        char z2_svc[PROP_VALUE_MAX] = {0};
        if (read_prop_value("init.svc.zygote_secondary", z2_svc, sizeof(z2_svc)) == 0 &&
            strcmp(z2_svc, "running") == 0) {
            pid_t z2pid = find_service_pid("zygote_secondary", "zygote", 1);
            z2_ok = (z2pid > 1 && is_pid_mnt_ns_isolated_from_init(z2pid));
        }

        if (z_ok && z2_ok) {
            confirmed = 1;
            break;
        }
        sleep_interruptible_ms(100);
    }

    if (!g_running) return -1;
    if (confirmed) {
        pabld_log_msg("INFO", "Confirmed zygote mount namespace isolation (zygote=%d), safe for transient hook",
                      (int)last_zpid);
    } else {
        pabld_log_msg("WARN", "zygote mount namespace isolation check timed out (zygote=%d); proceeding with transient hook",
                      (int)last_zpid);
    }
    return 0;
}

static int perform_transient_ue_hook(int force_reinject)
{
    if (!g_running) return -1;
    if (prepare_tmpfs_hook_assets() != 0) return -1;

    char svc_name[64] = {0};
    char svc_state[PROP_VALUE_MAX] = {0};
    if (!detect_ue_service_name(svc_name, sizeof(svc_name),
                                svc_state, sizeof(svc_state))) {
        pthread_mutex_lock(&g_ue_lock);
        snprintf(svc_name, sizeof(svc_name), "%s",
                 g_ue_service_name[0] ? g_ue_service_name : "update_engine");
        pthread_mutex_unlock(&g_ue_lock);
    } else {
        pthread_mutex_lock(&g_ue_lock);
        snprintf(g_ue_service_name, sizeof(g_ue_service_name), "%s", svc_name);
        pthread_mutex_unlock(&g_ue_lock);
    }

    char svc_prop[96];
    snprintf(svc_prop, sizeof(svc_prop), "init.svc.%s", svc_name);

    pid_t cur_pid = find_service_pid(svc_name, "update_engine", 1);
    if (!force_reinject && cur_pid > 1 && is_proc_loaded_hook(cur_pid)) {
        pthread_mutex_lock(&g_ue_lock);
        ensure_global_ue_unmounted_locked();
        g_hooked_ue_pid = cur_pid;
        g_ue_hook_active = 1;
        pthread_mutex_unlock(&g_ue_lock);
        pabld_log_msg("INFO", "update_engine (svc=%s, pid=%d) already carries libpabl_ue_hook.so",
                      svc_name, (int)cur_pid);
        return 0;
    }

    int64_t t_start = pabld_monotonic_now_ms();
    svc_state[0] = '\0';
    if (read_prop_value(svc_prop, svc_state, sizeof(svc_state)) != 0 ||
        strcmp(svc_state, "stopped") != 0) {
        if (__system_property_set("ctl.stop", svc_name) != 0) {
            pabld_log_msg("ERROR", "__system_property_set(ctl.stop, %s) failed", svc_name);
            return -1;
        }
        if (wait_prop_eq(svc_prop, "stopped", 5000) != 0) {
            if (!g_running) return -1;
            svc_state[0] = '\0';
            (void)read_prop_value(svc_prop, svc_state, sizeof(svc_state));
            pabld_log_msg("WARN", "ctl.stop %s timed out (state=%s)", svc_name,
                          svc_state[0] ? svc_state : "unknown");
            return -1;
        }
    }

    if (!g_running) return -1;

    pthread_mutex_lock(&g_ue_lock);
    uint64_t seq_before = g_prepare_seq;
    g_ue_hook_active = 0;
    ensure_global_ue_unmounted_locked();
    if (mount(PABL_SHIM_PATH, PABL_SYS_UE_PATH, NULL, MS_BIND, NULL) != 0) {
        int merr = errno;
        pthread_mutex_unlock(&g_ue_lock);
        pabld_log_msg("ERROR", "transient bind-mount %s -> %s failed (svc=%s): %s",
                      PABL_SHIM_PATH, PABL_SYS_UE_PATH, svc_name, strerror(merr));
        (void)__system_property_set("ctl.start", svc_name);
        return -1;
    }
    (void)mount(NULL, PABL_SYS_UE_PATH, NULL, MS_BIND | MS_REMOUNT | MS_RDONLY, NULL);
    g_global_ue_mounted = 1;
    pthread_mutex_unlock(&g_ue_lock);

    if (__system_property_set("ctl.start", svc_name) != 0) {
        pthread_mutex_lock(&g_ue_lock);
        ensure_global_ue_unmounted_locked();
        pthread_mutex_unlock(&g_ue_lock);
        pabld_log_msg("ERROR", "__system_property_set(ctl.start, %s) failed", svc_name);
        return -1;
    }

    struct timespec dl;
    get_monotonic_deadline(&dl, 5000);
    pthread_mutex_lock(&g_ue_lock);
    while (g_running && g_prepare_seq == seq_before) {
        int rc = pthread_cond_timedwait(&g_ue_cond, &g_ue_lock, &dl);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
    ensure_global_ue_unmounted_locked();
    int ok = (g_prepare_seq > seq_before);
    pid_t hooked_pid = g_hooked_ue_pid;
    pthread_mutex_unlock(&g_ue_lock);

    int64_t elapsed = pabld_monotonic_now_ms() - t_start;
    if (ok) {
        pabld_log_msg("INFO", "Transient update_engine hook succeeded in %lld ms (svc=%s, pid=%d, global mount detached)",
                      (long long)elapsed, svc_name, (int)hooked_pid);
        return 0;
    }
    pabld_log_msg("ERROR", "Transient update_engine hook failed/timed out after %lld ms (svc=%s)",
                  (long long)elapsed, svc_name);
    return -1;
}

static void *ue_hook_manager_thread(void *arg)
{
    (void)arg;
    if (wait_for_zygote_and_ue_ready() != 0) {
        return NULL;
    }

    int force_reinject = g_daemon_force_reinject;
    while (g_running) {
        int hooked = 0;
        for (int attempt = 1; attempt <= 5 && g_running; attempt++) {
            if (perform_transient_ue_hook(force_reinject) == 0) {
                hooked = 1;
                force_reinject = 0;
                break;
            }
            if (attempt < 5 && g_running) {
                sleep_interruptible_ms(2000);
            }
        }

        if (!g_running) break;
        if (!hooked) {
            pabld_record_last_error("update_engine transient hook failed");
            pabld_update_module_prop_description(NULL);
            pabld_log_msg("ERROR", "Exhausted transient update_engine hook attempts");
            break;
        }

        pthread_mutex_lock(&g_ue_lock);
        pid_t pid = g_hooked_ue_pid;
        pthread_mutex_unlock(&g_ue_lock);

        int reload_requested = 0;
        int pfd = (pid > 1) ? (int)syscall(__NR_pidfd_open, pid, 0) : -1;
        if (pfd >= 0) {
            while (g_running) {
                pthread_mutex_lock(&g_ue_lock);
                if (g_ue_reinject_req) {
                    g_ue_reinject_req = 0;
                    reload_requested = 1;
                }
                pthread_mutex_unlock(&g_ue_lock);
                if (reload_requested) break;

                struct pollfd pf;
                pf.fd = pfd;
                pf.events = POLLIN;
                pf.revents = 0;
                int pr = poll(&pf, 1, 250);
                if (pr > 0 && (pf.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
                    break;
                }
                if (pr < 0 && errno != EINTR) {
                    break;
                }
            }
            close(pfd);
        } else {
            while (g_running && pid > 1 && kill(pid, 0) == 0) {
                pthread_mutex_lock(&g_ue_lock);
                if (g_ue_reinject_req) {
                    g_ue_reinject_req = 0;
                    reload_requested = 1;
                }
                pthread_mutex_unlock(&g_ue_lock);
                if (reload_requested) break;
                sleep_interruptible_ms(250);
            }
        }

        if (is_shutdown_active()) {
            break;
        }

        if (reload_requested) {
            force_reinject = 1;
            pabld_log_msg("INFO", "Reload requested: re-injecting update_engine private mount namespace");
            continue;
        }

        char svc_name[64];
        pthread_mutex_lock(&g_ue_lock);
        g_ue_hook_active = 0;
        snprintf(svc_name, sizeof(svc_name), "%s",
                 g_ue_service_name[0] ? g_ue_service_name : "update_engine");
        pthread_mutex_unlock(&g_ue_lock);

        pabld_log_msg("WARN", "update_engine (svc=%s, pid=%d) exited unexpectedly; re-injecting hook",
                      svc_name, (int)pid);
        sleep_interruptible_ms(300);
        if (strcmp(svc_name, "update_engine_lazy") != 0) {
            char svc_prop[96];
            snprintf(svc_prop, sizeof(svc_prop), "init.svc.%s", svc_name);
            (void)wait_prop_eq(svc_prop, "running", 5000);
        }
    }
    return NULL;
}
#endif

int pabld_is_valid_ue_service_name(const char *s)
{
    if (!s || !s[0]) return 0;
    return (strcmp(s, "update_engine") == 0 ||
            strcmp(s, "update_engine_resident") == 0 ||
            strcmp(s, "update_engine_lazy") == 0);
}

int pabld_run_daemon(int argc, char **argv)
{
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--force-reinject") == 0) {
#ifdef __ANDROID__
            g_daemon_force_reinject = 1;
#endif
        } else if (strcmp(argv[i], "--ue-service") == 0 && i + 1 < argc) {
            const char *svc = argv[++i];
            if (!pabld_is_valid_ue_service_name(svc)) {
                fprintf(stderr, "daemon: invalid --ue-service '%s'\n", svc);
                return 1;
            }
#ifdef __ANDROID__
            snprintf(g_daemon_ue_service_hint, sizeof(g_daemon_ue_service_hint), "%s", svc);
#endif
        } else {
            fprintf(stderr, "daemon: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    (void)chdir("/");
    pabld_ensure_dirs();
    (void)pabld_cleanup_preinit_fstab_mounts();
    pabld_load_config();
    int active_slot = pabld_detect_active_slot();
    if (active_slot < 0) {
        pabld_log_msg("ERROR", "cannot detect active boot slot");
        return 1;
    }
    pabld_log_msg("INFO", "pabld starting (active_slot=%s, pinned=%zu)",
                  pabld_slot_suffix(active_slot), pabld_cfg()->pinned_count);

    (void)pabld_capture_pinned_from_active(0, 1);
    (void)pabld_ota_init_on_daemon_start(active_slot);

    {
        pthread_condattr_t cattr;
        pthread_condattr_init(&cattr);
        pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
        if (pthread_cond_init(&g_ue_cond, &cattr) == 0) {
            g_ue_cond_init = 1;
        }
        pthread_condattr_destroy(&cattr);
    }

    unlink(PABL_SOCK_PATH);
    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) {
        pabld_log_msg("ERROR", "socket failed: %s", strerror(errno));
        return 1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", PABL_SOCK_PATH);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(sfd, 16) != 0) {
        pabld_log_msg("ERROR", "bind/listen %s failed: %s", PABL_SOCK_PATH, strerror(errno));
        close(sfd);
        return 1;
    }
    chmod(PABL_SOCK_PATH, 0600);
    (void)lsetxattr(PABL_SOCK_PATH, "security.selinux",
                    "u:object_r:device:s0", sizeof("u:object_r:device:s0"), 0);
    {
        int pfd = open(PABL_PID_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (pfd >= 0) {
            dprintf(pfd, "%d\n", (int)getpid());
            close(pfd);
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_sig;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* no SA_RESTART so SIGTERM interrupts accept4() immediately */
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    g_listen_fd = sfd;
#ifdef __ANDROID__
    {
        pthread_t pth;
        pthread_attr_t pattr;
        pthread_attr_init(&pattr);
        pthread_attr_setdetachstate(&pattr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&pth, &pattr, powerctl_watch_thread, NULL) != 0) {
            pabld_log_msg("WARN", "failed to start sys.powerctl watcher thread");
        }
        pthread_attr_destroy(&pattr);
    }
    {
        pthread_t kth;
        pthread_attr_t kattr;
        pthread_attr_init(&kattr);
        pthread_attr_setdetachstate(&kattr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&kth, &kattr, kmsg_powerctl_watch_thread, NULL) != 0) {
            pabld_log_msg("WARN", "failed to start /dev/kmsg sys.powerctl watcher thread");
        }
        pthread_attr_destroy(&kattr);
    }
    {
        pthread_t uth;
        pthread_attr_t uattr;
        pthread_attr_init(&uattr);
        pthread_attr_setdetachstate(&uattr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&uth, &uattr, ue_hook_manager_thread, NULL) != 0) {
            pabld_log_msg("WARN", "failed to start update_engine transient hook thread");
        }
        pthread_attr_destroy(&uattr);
    }
#endif

    pabld_log_msg("INFO", "listening on %s", PABL_SOCK_PATH);

    while (g_running) {
        int cfd = accept4(sfd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR) {
                if (!g_running) break;
                continue;
            }
            break;
        }
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&th, &attr, client_thread, (void *)(intptr_t)cfd) != 0) {
            close(cfd);
        }
        pthread_attr_destroy(&attr);
    }

    g_listen_fd = -1;
    close(sfd);
    unlink(PABL_SOCK_PATH);
    unlink(PABL_PID_PATH);
    pthread_mutex_lock(&g_ue_lock);
    ensure_global_ue_unmounted_locked();
    if (g_ue_cond_init) {
        pthread_cond_destroy(&g_ue_cond);
        g_ue_cond_init = 0;
    }
    pthread_mutex_unlock(&g_ue_lock);
    pabld_ota_shutdown_cleanup();
    {
        int slot_now = pabld_ota_get_active_slot();
        const pabl_plugin_paths_t *pp = pabld_plugin_paths();
        pabl_plugin_exec_ctx_t sctx;
        pabld_build_plugin_exec_ctx(&sctx, PABL_EVT_SHUTDOWN, slot_now, 1 - slot_now,
                                    PABL_SHUTDOWN_BUDGET_MS);
        (void)pabl_event_dispatch_sync(pp, &sctx, NULL, NULL);
    }
    (void)pabld_sync_misc_rtc_anchor(NULL, 0, 1);
    pabld_log_kmsg_only("pabld: clean shutdown complete\n");
    return 0;
}

int pabld_cmd_reload(void)
{
    char reply[256] = {0};
    int rc = pabld_send_daemon_reload(reply, sizeof(reply));
    if (rc == 0) {
        printf("%s\n", reply[0] ? reply : "OK reloaded");
        return 0;
    }
    if (rc == 1) {
        fprintf(stderr, "reload: daemon offline (%s)\n", PABL_SOCK_PATH);
        return 1;
    }
    fprintf(stderr, "reload failed: %s\n", reply[0] ? reply : "socket error");
    return 1;
}

int pabld_verify_pid_is_pabld(pid_t pid, const char *proc_root)
{
    if (pid <= 1) return 0;
    const char *proot = (proc_root && proc_root[0]) ? proc_root : "/proc";
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%d/comm", proot, (int)pid);
    FILE *fp = fopen(path, "r");
    if (fp) {
        char buf[128] = {0};
        if (fgets(buf, sizeof(buf), fp)) {
            fclose(fp);
            if (strstr(buf, "pabld") != NULL) return 1;
        } else {
            fclose(fp);
        }
    }
    snprintf(path, sizeof(path), "%s/%d/cmdline", proot, (int)pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        char buf[512];
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                if (buf[i] == '\0') buf[i] = ' ';
            }
            buf[n] = '\0';
            if (strstr(buf, "pabld") != NULL) return 1;
        }
    }
    return 0;
}

int pabld_cmd_ota_check(int argc, char **argv)
{
    const char *sock_path = PABL_SOCK_PATH;
    const char *proc_root = "/proc";
    const char *boot_id_file = PABL_KERNEL_BOOT_ID_PATH;
    const char *completed_file = PABL_UE_PREF_BOOT_ID_PATH;
    pid_t ue_pid = -1;
    int no_daemon = 0;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc) {
            sock_path = argv[++i];
        } else if (strcmp(argv[i], "--ue-pid") == 0 && i + 1 < argc) {
            char *endp = NULL;
            errno = 0;
            long v = strtol(argv[++i], &endp, 10);
            if (errno != 0 || !endp || *endp != '\0' || v <= 0) {
                fprintf(stderr, "ota-check: invalid --ue-pid\n");
                return 1;
            }
            ue_pid = (pid_t)v;
        } else if (strcmp(argv[i], "--proc-root") == 0 && i + 1 < argc) {
            proc_root = argv[++i];
        } else if (strcmp(argv[i], "--boot-id-file") == 0 && i + 1 < argc) {
            boot_id_file = argv[++i];
        } else if (strcmp(argv[i], "--completed-boot-id-file") == 0 && i + 1 < argc) {
            completed_file = argv[++i];
        } else if (strcmp(argv[i], "--no-daemon") == 0) {
            no_daemon = 1;
        } else {
            fprintf(stderr, "ota-check: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    if (pabld_check_ota_completed_this_boot(boot_id_file, completed_file)) {
        printf("BUSY ota_completed_pending_reboot\n");
        return 2;
    }

    if (!no_daemon) {
        int fd = pabld_connect_unix_sock_with_timeout(sock_path, 5);
        if (fd >= 0) {
            if (write(fd, "OTA_BUSY\n", 9) == 9) {
                char resp[384] = {0};
                ssize_t n = read(fd, resp, sizeof(resp) - 1);
                if (n > 0) {
                    resp[n] = '\0';
                    char *t = pabld_trim_ws(resp);
                    if (strncmp(t, "BUSY ", 5) == 0) {
                        close(fd);
                        printf("%s\n", t);
                        return 2;
                    }
                }
            }
            close(fd);
        }
    }

#ifdef __ANDROID__
    if (ue_pid <= 1) {
        static const char *const svcs[] = {
            "update_engine",
            "update_engine_resident",
            "update_engine_lazy",
        };
        for (size_t i = 0; i < sizeof(svcs) / sizeof(svcs[0]); i++) {
            ue_pid = find_service_pid(svcs[i], "update_engine", 1);
            if (ue_pid > 1) break;
        }
    }
#endif

    char reason[256] = {0};
    if (pabld_check_proc_ue_busy(proc_root, ue_pid, reason, sizeof(reason))) {
        printf("BUSY %s\n", reason);
        return 2;
    }

    printf("OK idle\n");
    return 0;
}

int pabld_is_pid_exited(pid_t pid)
{
    if (pid <= 1) return 1;
    if (kill(pid, 0) != 0 && errno == ESRCH) {
        return 1;
    }
    char stat_path[64];
    snprintf(stat_path, sizeof(stat_path), "/proc/%d/stat", (int)pid);
    FILE *fp = fopen(stat_path, "r");
    if (!fp) {
        return (kill(pid, 0) != 0 && errno == ESRCH) ? 1 : 0;
    }
    char buf[512];
    if (fgets(buf, sizeof(buf), fp)) {
        fclose(fp);
        char *rp = strrchr(buf, ')');
        if (rp && rp[1] == ' ') {
            char st = rp[2];
            if (st == 'Z' || st == 'X' || st == 'x') {
                return 1;
            }
        }
        return 0;
    }
    fclose(fp);
    return 0;
}

int pabld_cmd_stop_daemon(int argc, char **argv)
{
    const char *sock_path = PABL_SOCK_PATH;
    const char *pid_file = PABL_PID_PATH;
    int timeout_ms = 5000;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc) {
            sock_path = argv[++i];
        } else if (strcmp(argv[i], "--pid-file") == 0 && i + 1 < argc) {
            pid_file = argv[++i];
        } else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            char *endp = NULL;
            errno = 0;
            long v = strtol(argv[++i], &endp, 10);
            if (errno != 0 || !endp || *endp != '\0' || v < 100 || v > 30000) {
                fprintf(stderr, "stop-daemon: invalid --timeout-ms (expected 100..30000)\n");
                return 1;
            }
            timeout_ms = (int)v;
        } else {
            fprintf(stderr, "stop-daemon: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    pid_t pid = -1;
    int peer_verified = 0;
    {
        char pbuf[64] = {0};
        if (pabld_read_trimmed_line_file(pid_file, pbuf, sizeof(pbuf)) == 0) {
            long v = strtol(pbuf, NULL, 10);
            if (v > 1) pid = (pid_t)v;
        }
    }

    int sock_sent = 0;
    int sock_err = ENOENT;
    int fd = pabld_connect_unix_sock_with_timeout(sock_path, 2);
    if (fd >= 0) {
        struct ucred cred;
        socklen_t clen = sizeof(cred);
        if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) == 0 && cred.pid > 1) {
            pid = cred.pid;
            peer_verified = 1;
        }
        if (write(fd, "SHUTDOWN\n", 9) == 9) {
            char resp[256] = {0};
            ssize_t n = read(fd, resp, sizeof(resp) - 1);
            if (n > 0) {
                resp[n] = '\0';
                char *t = pabld_trim_ws(resp);
                if (strncmp(t, "OK", 2) == 0) {
                    sock_sent = 1;
                }
            }
        }
        close(fd);
    } else {
        sock_err = errno;
    }

    if (!sock_sent && pid > 1 && kill(pid, 0) == 0) {
        if (peer_verified || pabld_verify_pid_is_pabld(pid, "/proc")) {
            (void)kill(pid, SIGTERM);
        } else {
            fprintf(stderr, "stop-daemon: pid %d is not verified as pabld; refusing signal\n", (int)pid);
            return 1;
        }
    }

    if (pid <= 1) {
        if (access(sock_path, F_OK) != 0 || sock_err == ENOENT || sock_err == ECONNREFUSED) {
            unlink(pid_file);
            unlink(sock_path);
            printf("OK already_stopped\n");
            return 0;
        }
        fprintf(stderr, "stop-daemon: daemon socket active but pid unknown\n");
        return 1;
    }

    int dead = 0;
    int64_t deadline = pabld_monotonic_now_ms() + timeout_ms;
    while (pabld_monotonic_now_ms() < deadline) {
        if (pabld_is_pid_exited(pid)) {
            dead = 1;
            break;
        }
        usleep(50000);
    }

    if (!dead && !pabld_is_pid_exited(pid)) {
        if (peer_verified || pabld_verify_pid_is_pabld(pid, "/proc")) {
            (void)kill(pid, SIGKILL);
        }
        int64_t kill_deadline = pabld_monotonic_now_ms() + 1000;
        while (pabld_monotonic_now_ms() < kill_deadline) {
            if (pabld_is_pid_exited(pid)) {
                dead = 1;
                break;
            }
            usleep(50000);
        }
    }

    if (dead || pabld_is_pid_exited(pid)) {
        unlink(sock_path);
        unlink(pid_file);
        printf("OK stopped pid=%d\n", (int)pid);
        return 0;
    }

    fprintf(stderr, "stop-daemon: timed out waiting for pid %d to exit\n", (int)pid);
    return 1;
}

int pabld_cmd_wait_ready(int argc, char **argv)
{
    const char *sock_path = PABL_SOCK_PATH;
    int timeout_ms = 10000;
    int require_hook = 0;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc) {
            sock_path = argv[++i];
        } else if (strcmp(argv[i], "--timeout-ms") == 0 && i + 1 < argc) {
            char *endp = NULL;
            errno = 0;
            long v = strtol(argv[++i], &endp, 10);
            if (errno != 0 || !endp || *endp != '\0' || v < 100 || v > 30000) {
                fprintf(stderr, "wait-ready: invalid --timeout-ms (expected 100..30000)\n");
                return 1;
            }
            timeout_ms = (int)v;
        } else if (strcmp(argv[i], "--require-hook") == 0) {
            require_hook = 1;
        } else {
            fprintf(stderr, "wait-ready: unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    char last[256] = "offline";
    int64_t deadline = pabld_monotonic_now_ms() + timeout_ms;
    for (;;) {
        int fd = pabld_connect_unix_sock_with_timeout(sock_path, 1);
        if (fd >= 0) {
            if (write(fd, "UE_STATUS\n", 10) == 10) {
                char resp[256] = {0};
                ssize_t n = read(fd, resp, sizeof(resp) - 1);
                if (n > 0) {
                    resp[n] = '\0';
                    char *t = pabld_trim_ws(resp);
                    snprintf(last, sizeof(last), "%s", t);
                    int hooked = 0, pid = -1, gmnt = 0, holes_ready = -1;
                    int parsed = sscanf(
                        t,
                        "OK hooked=%d pid=%d global_mount=%d holes_ready=%d",
                        &hooked, &pid, &gmnt, &holes_ready);
                    if (parsed >= 4 && holes_ready == 1 &&
                        (!require_hook || (hooked == 1 && pid > 1))) {
                        close(fd);
                        printf("%s\n", t);
                        return 0;
                    }
                }
            }
            close(fd);
        } else {
            snprintf(last, sizeof(last), "offline");
        }

        if (pabld_monotonic_now_ms() >= deadline) {
            break;
        }
        usleep(100000);
    }

    fprintf(stderr, "wait-ready: timed out after %d ms (last=%s)\n", timeout_ms, last);
    return 1;
}

int pabld_cmd_notify_boot_completed(int argc, char **argv)
{
    const char *sock_path = PABL_SOCK_PATH;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc) {
            sock_path = argv[++i];
        } else {
            fprintf(stderr, "Usage: %s notify-boot-completed [--sock <path>]\n", argv[0]);
            return 1;
        }
    }
    int fd = pabld_connect_unix_sock_with_timeout(sock_path, 3);
    if (fd < 0) {
        return 1;
    }
    const char *req = "BOOT_COMPLETED\n";
    (void)write(fd, req, strlen(req));
    char resp[128] = {0};
    ssize_t n = read(fd, resp, sizeof(resp) - 1);
    close(fd);
    return (n > 0 && strncmp(resp, "OK", 2) == 0) ? 0 : 1;
}
