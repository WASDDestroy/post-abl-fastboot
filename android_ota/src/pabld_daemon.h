#ifndef PABL_PABLD_DAEMON_H
#define PABL_PABLD_DAEMON_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Process & OTA busy helpers (exposed for direct unit testing) */
int pabld_is_valid_ue_service_name(const char *s);
int pabld_check_ota_completed_this_boot(const char *boot_id_path, const char *completed_path);
int pabld_check_proc_ue_busy(const char *proc_root, pid_t ue_pid, char *reason, size_t reason_sz);
int pabld_verify_pid_is_pabld(pid_t pid, const char *proc_root);
int pabld_is_pid_exited(pid_t pid);

/* Main daemon & daemon control CLI subcommands */
int pabld_run_daemon(int argc, char **argv);
int pabld_cmd_reload(void);
int pabld_cmd_ota_check(int argc, char **argv);
int pabld_cmd_stop_daemon(int argc, char **argv);
int pabld_cmd_wait_ready(int argc, char **argv);
int pabld_cmd_notify_boot_completed(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* PABL_PABLD_DAEMON_H */
