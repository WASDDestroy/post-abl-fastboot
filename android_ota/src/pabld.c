#define _GNU_SOURCE
#include "common.h"
#include "event_bus.h"
#include "gpt_migrate.h"
#include "pabld_baseline.h"
#include "pabld_config.h"
#include "pabld_daemon.h"
#include "pabld_misc_ops.h"
#include "pabld_ota.h"
#include "pabld_plugin_cli.h"
#include "pabld_status_cli.h"
#include "pabld_util.h"

#include <stdio.h>
#include <string.h>

static void print_usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s <daemon [--force-reinject] [--ue-service <svc>]|status|reload|"
            "cleanup-preinit-mounts|notify-boot-completed|migrate-gpt [--dry-run|--apply] ...|ota-check ...|stop-daemon ...|wait-ready ...|"
            "capture-pinned [--force]|capture-vbh --slot active|a|b --vbmeta <img> --boot <img> [--recovery <img>] [--vbmeta-system <img>]|"
            "compute-vbh [--slot active|a|b|ab] [--json]|sync-vbh [--slot active|a|b|ab] [--force] [--json]|"
            "update-prop|clear-error|verify-boot <path>|"
            "init-baseline ...|restore-init-boot [--force] [--no-reload]|"
            "config-get [--json]|config-set ...|config-set-url <url>|webui-init [--json]|"
            "update-hint-get|update-hint-set|update-hint-dismiss|update-hint-clear|"
            "sync-rtc-anchor [--force]|reboot-pabl [--no-reboot] [--force]|"
            "list-dir [--json] [--all] [path]|stage-b64 ...|flash-pabl <img_path>|"
            "fetch-url <url> ...|plugins ...|report ...|heartbeat ...|shadow-add ...|"
            "plugin-meta ...|block-backup ...|block-write ...|block-exec-rw ...>\n",
            prog);
}

int main(int argc, char **argv)
{
    pabl_event_bus_set_logger(pabld_log_msg);
    pabld_ensure_plugin_paths_init((argc > 0) ? argv[0] : NULL);

    if (argc < 2) {
        print_usage((argc > 0) ? argv[0] : "pabld");
        return 1;
    }

    const char *sub = argv[1];
    if (strcmp(sub, "daemon") == 0) return pabld_run_daemon(argc, argv);
    if (strcmp(sub, "status") == 0) return pabld_cmd_status();
    if (strcmp(sub, "reload") == 0) return pabld_cmd_reload();
    if (strcmp(sub, "cleanup-preinit-mounts") == 0) return pabld_cleanup_preinit_fstab_mounts();
    if (strcmp(sub, "notify-boot-completed") == 0) return pabld_cmd_notify_boot_completed(argc, argv);
    if (strcmp(sub, "migrate-gpt") == 0) return pabld_cmd_migrate_gpt(argc, argv);
    if (strcmp(sub, "ota-check") == 0) return pabld_cmd_ota_check(argc, argv);
    if (strcmp(sub, "stop-daemon") == 0) return pabld_cmd_stop_daemon(argc, argv);
    if (strcmp(sub, "wait-ready") == 0) return pabld_cmd_wait_ready(argc, argv);
    if (strcmp(sub, "capture-pinned") == 0) {
        int force = (argc >= 3 && strcmp(argv[2], "--force") == 0);
        return pabld_capture_pinned_from_active(force, 0);
    }
    if (strcmp(sub, "capture-vbh") == 0) return pabld_cmd_capture_vbh(argc, argv);
    if (strcmp(sub, "compute-vbh") == 0) return pabld_cmd_compute_vbh(argc, argv);
    if (strcmp(sub, "sync-vbh") == 0) return pabld_cmd_sync_vbh(argc, argv);
    if (strcmp(sub, "update-prop") == 0) {
        pabld_ensure_dirs();
        pabld_update_module_prop_description(NULL);
        return 0;
    }
    if (strcmp(sub, "clear-error") == 0) {
        pabld_ensure_dirs();
        pabld_clear_last_error();
        pabld_update_module_prop_description(NULL);
        return 0;
    }
    if (strcmp(sub, "verify-boot") == 0 && argc >= 3) return pabld_cmd_verify_boot(argv[2]);
    if (strcmp(sub, "init-baseline") == 0) {
        int rc = pabld_cmd_init_baseline(argc, argv);
        if (rc == 0) {
            int custom = 0;
            for (int i = 2; i < argc; i++) {
                if (strcmp(argv[i], "--stock-dir") == 0 ||
                    strcmp(argv[i], "--pinned-dir") == 0 ||
                    strcmp(argv[i], "--no-reload") == 0) {
                    custom = 1;
                    break;
                }
            }
            if (!custom) {
                char verr[128] = {0};
                (void)pabld_sync_noavb_vbh(NULL, NULL, NULL, 2, 0, verr, sizeof(verr));
                pabld_update_module_prop_description(NULL);
            }
        }
        return rc;
    }
    if (strcmp(sub, "restore-init-boot") == 0) return pabld_cmd_restore_init_boot(argc, argv);
    if (strcmp(sub, "config-get") == 0) return pabld_cmd_config_get(argc, argv);
    if (strcmp(sub, "config-set") == 0) return pabld_cmd_config_set(argc, argv);
    if (strcmp(sub, "webui-init") == 0) return pabld_cmd_webui_init(argc, argv);
    if (strcmp(sub, "list-dir") == 0) return pabld_cmd_list_dir(argc, argv);
    if (strcmp(sub, "update-hint-get") == 0) return pabld_cmd_update_hint_get(argc, argv);
    if (strcmp(sub, "update-hint-set") == 0) return pabld_cmd_update_hint_set(argc, argv);
    if (strcmp(sub, "update-hint-dismiss") == 0) return pabld_cmd_update_hint_dismiss(argc, argv);
    if (strcmp(sub, "update-hint-clear") == 0) return pabld_cmd_update_hint_clear(argc, argv);
    if (strcmp(sub, "sync-rtc-anchor") == 0) return pabld_cmd_sync_rtc_anchor(argc, argv);
    if (strcmp(sub, "reboot-pabl") == 0) return pabld_cmd_reboot_pabl(argc, argv);
    if (strcmp(sub, "config-set-url") == 0 && argc >= 3) return pabld_cmd_config_set_url(argv[2]);
    if (strcmp(sub, "stage-b64") == 0) return pabld_cmd_stage_b64(argc, argv);
    if (strcmp(sub, "flash-pabl") == 0) return pabld_cmd_flash_pabl(argc, argv);
    if (strcmp(sub, "fetch-url") == 0) return pabld_cmd_fetch_url(argc, argv);
    if (strcmp(sub, "plugins") == 0) return pabld_cmd_plugins(argc, argv);
    if (strcmp(sub, "notify") == 0) return pabld_cmd_notify(argc, argv);
    if (strcmp(sub, "report") == 0) return pabld_cmd_report(argc, argv);
    if (strcmp(sub, "heartbeat") == 0) return pabld_cmd_heartbeat(argc, argv);
    if (strcmp(sub, "shadow-add") == 0) return pabld_cmd_shadow_add(argc, argv);
    if (strcmp(sub, "plugin-meta") == 0) return pabld_cmd_plugin_meta(argc, argv);
    if (strcmp(sub, "block-backup") == 0) return pabld_cmd_block_backup(argc, argv);
    if (strcmp(sub, "block-write") == 0) return pabld_cmd_block_write(argc, argv);
    if (strcmp(sub, "block-exec-rw") == 0) return pabld_cmd_block_exec_rw(argc, argv);

    fprintf(stderr, "Unknown subcommand: %s\n", sub);
    return 1;
}
