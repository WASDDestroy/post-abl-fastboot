#define _GNU_SOURCE
#include "pabld_plugin_cli.h"
#include "common.h"
#include "event_bus.h"
#include "pabld_config.h"
#include "pabld_util.h"
#include "plugin_mgr.h"
#include "plugin_zip.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

void pabld_emit_plugins_json_array(void)
{
    const pabl_plugin_paths_t *pp = pabld_plugin_paths();
    pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
    size_t pcnt = pabl_plugin_discover(pp, plugins, PABL_MAX_PLUGINS);

    printf("[");
    for (size_t i = 0; i < pcnt; i++) {
        const pabl_plugin_desc_t *p = &plugins[i];
        pabl_plugin_state_snap_t snap;
        memset(&snap, 0, sizeof(snap));
        if (!p->valid) {
            snprintf(snap.status, sizeof(snap.status), "INVALID");
            snprintf(snap.code, sizeof(snap.code), "INVALID_PLUGIN");
            snprintf(snap.message, sizeof(snap.message), "%s", p->invalid_reason);
        } else if (pabl_plugin_read_state(pp, p->id, &snap) != 0) {
            snprintf(snap.status, sizeof(snap.status), "IDLE");
        }

        if (i > 0) putchar(',');
        printf("{");
        printf("\"id\":"); pabld_print_json_escaped(p->id); printf(",");
        printf("\"name\":"); pabld_print_json_escaped(p->name); printf(",");
        printf("\"version\":"); pabld_print_json_escaped(p->version); printf(",");
        printf("\"description\":"); pabld_print_json_escaped(p->description); printf(",");
        printf("\"source\":"); pabld_print_json_escaped(pabl_plugin_source_name(p->source)); printf(",");
        printf("\"enabled\":%s,", p->enabled ? "true" : "false");
        printf("\"has_override\":%s,", p->has_override ? "true" : "false");
        printf("\"priority\":%d,", p->priority);
        printf("\"timeout_sec\":%d,", p->timeout_sec);
        printf("\"valid\":%s,", p->valid ? "true" : "false");
        printf("\"invalid_reason\":"); pabld_print_json_escaped(p->invalid_reason); printf(",");
        printf("\"failure_policy\":"); pabld_print_json_escaped(pabl_failure_policy_name(p->failure_policy)); printf(",");
        printf("\"allow_degrade\":%s,", p->allow_degrade ? "true" : "false");
        printf("\"has_schema\":%s,", p->has_schema ? "true" : "false");
        printf("\"has_web_ui\":%s,", p->has_web_ui ? "true" : "false");
        printf("\"events\":[");
        int ev_first = 1;
        for (int e = 0; e < PABL_EVT_COUNT; e++) {
            if (p->event_mask & PABL_EVT_BIT(e)) {
                if (!ev_first) putchar(',');
                pabld_print_json_escaped(pabl_event_name((pabl_event_id_t)e));
                ev_first = 0;
            }
        }
        printf("],");
        printf("\"managed_partitions\":[");
        for (size_t m = 0; m < p->managed_part_count; m++) {
            if (m > 0) putchar(',');
            pabld_print_json_escaped(p->managed_parts[m]);
        }
        printf("],");
        printf("\"state\":{");
        printf("\"status\":"); pabld_print_json_escaped(snap.status); printf(",");
        printf("\"last_event\":"); pabld_print_json_escaped(snap.last_event); printf(",");
        printf("\"code\":"); pabld_print_json_escaped(snap.code); printf(",");
        printf("\"message\":"); pabld_print_json_escaped(snap.message); printf(",");
        printf("\"updated_at\":%lld,", (long long)snap.updated_at);
        printf("\"meta\":{");
        for (size_t k = 0; k < snap.meta_count; k++) {
            if (k > 0) putchar(',');
            pabld_print_json_escaped(snap.metas[k].key);
            putchar(':');
            pabld_print_json_escaped(snap.metas[k].val);
        }
        printf("}}}");
    }
    printf("]");
}

static int parse_ctl_fd_from_env(void)
{
    const char *s = getenv("PABL_CTL_FD");
    if (!s || !s[0]) return -1;
    char *end = NULL;
    long fd = strtol(s, &end, 10);
    if (!end || *end != '\0' || fd < 3 || fd > 1024) return -1;
    if (fcntl((int)fd, F_GETFD) < 0) return -1;
    return (int)fd;
}

static int write_ctl_line(int fd, const char *line)
{
    size_t len = strlen(line);
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, line + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        off += (size_t)n;
    }
    return 0;
}

int pabld_cmd_report(int argc, char **argv)
{
    const char *level = "info";
    const char *action = NULL;
    const char *code = "PLUGIN_MSG";
    const char *plugin_id = getenv("PABL_PLUGIN_ID");
    const char *event_name = getenv("PABL_EVENT");
    const char *tx_id = getenv("PABL_TX_ID");
    const char *sock_path = PABL_SOCK_PATH;
    char msg[512] = {0};

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--level") == 0 && i + 1 < argc) {
            level = argv[++i];
        } else if (strcmp(argv[i], "--action") == 0 && i + 1 < argc) {
            action = argv[++i];
        } else if (strcmp(argv[i], "--code") == 0 && i + 1 < argc) {
            code = argv[++i];
        } else if (strcmp(argv[i], "--plugin") == 0 && i + 1 < argc) {
            plugin_id = argv[++i];
        } else if (strcmp(argv[i], "--event") == 0 && i + 1 < argc) {
            event_name = argv[++i];
        } else if (strcmp(argv[i], "--sock") == 0 && i + 1 < argc) {
            sock_path = argv[++i];
        } else if (argv[i][0] == '-' && argv[i][1] == '-') {
            fprintf(stderr, "report: unknown option '%s'\n", argv[i]);
            return 1;
        } else {
            if (msg[0]) {
                size_t cur = strlen(msg);
                if (cur + 1 < sizeof(msg)) {
                    msg[cur] = ' ';
                    msg[cur + 1] = '\0';
                }
            }
            size_t cur = strlen(msg);
            snprintf(msg + cur, sizeof(msg) - cur, "%s", argv[i]);
        }
    }

    if (strcmp(level, "info") != 0 && strcmp(level, "warn") != 0 &&
        strcmp(level, "error") != 0 && strcmp(level, "clear") != 0) {
        fprintf(stderr, "report: invalid --level '%s'\n", level);
        return 1;
    }
    if (!action) {
        action = (strcmp(level, "error") == 0) ? "abort" : "continue";
    }
    if (strcmp(action, "continue") != 0 && strcmp(action, "abort") != 0) {
        fprintf(stderr, "report: invalid --action '%s'\n", action);
        return 1;
    }
    if (!pabl_plugin_code_valid(code)) {
        fprintf(stderr, "report: invalid --code '%s'\n", code);
        return 1;
    }

    char clean_msg[256] = {0};
    pabl_plugin_sanitize_line(msg, clean_msg, sizeof(clean_msg));

    int ctl_fd = parse_ctl_fd_from_env();
    if (ctl_fd >= 0) {
        char line[PABL_PLUGIN_CTL_MAX_LINE];
        snprintf(line, sizeof(line), "REPORT level=%s action=%s code=%s msg=%s\n",
                 level, action, code, clean_msg);
        if (write_ctl_line(ctl_fd, line) != 0) {
            fprintf(stderr, "report: write PABL_CTL_FD failed: %s\n", strerror(errno));
            return 1;
        }
        return 0;
    }

    if (!plugin_id || !pabl_plugin_id_valid(plugin_id)) {
        fprintf(stderr, "report: missing --plugin (or PABL_PLUGIN_ID) outside hook context\n");
        return 1;
    }
    int fd = pabld_connect_unix_sock_with_timeout(sock_path, 5);
    if (fd < 0) {
        fprintf(stderr, "report: cannot connect %s: %s\n", sock_path, strerror(errno));
        return 1;
    }
    char req[768];
    snprintf(req, sizeof(req), "PLUGIN_REPORT %s %s %s %s %s %s %s\n",
             (tx_id && tx_id[0]) ? tx_id : "external",
             plugin_id,
             (event_name && event_name[0]) ? event_name : "external",
             level, action, code, clean_msg);
    (void)write(fd, req, strlen(req));
    char resp[128] = {0};
    ssize_t n = read(fd, resp, sizeof(resp) - 1);
    close(fd);
    if (n > 0 && strncmp(resp, "OK", 2) == 0) {
        return 0;
    }
    fprintf(stderr, "report: daemon rejected report (%s)\n", resp[0] ? resp : "no reply");
    return 1;
}

int pabld_cmd_heartbeat(int argc, char **argv)
{
    char stage[128] = {0};
    for (int i = 2; i < argc; i++) {
        if (stage[0]) {
            size_t cur = strlen(stage);
            if (cur + 1 < sizeof(stage)) {
                stage[cur] = ' ';
                stage[cur + 1] = '\0';
            }
        }
        size_t cur = strlen(stage);
        snprintf(stage + cur, sizeof(stage) - cur, "%s", argv[i]);
    }
    int ctl_fd = parse_ctl_fd_from_env();
    if (ctl_fd < 0) return 0;
    char clean[128] = {0};
    pabl_plugin_sanitize_line(stage, clean, sizeof(clean));
    char line[256];
    snprintf(line, sizeof(line), "HEARTBEAT stage=%s\n", clean);
    return (write_ctl_line(ctl_fd, line) == 0) ? 0 : 1;
}

int pabld_cmd_shadow_add(int argc, char **argv)
{
    const char *part = NULL;
    const char *file = NULL;
    const char *ctx = "auto";
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--part") == 0 && i + 1 < argc) {
            part = argv[++i];
        } else if (strcmp(argv[i], "--file") == 0 && i + 1 < argc) {
            file = argv[++i];
        } else if (strcmp(argv[i], "--ctx") == 0 && i + 1 < argc) {
            ctx = argv[++i];
        } else {
            fprintf(stderr, "Usage: %s shadow-add --part <base> --file <path> [--ctx <selinux_ctx>]\n",
                    argv[0]);
            return 1;
        }
    }
    if (!part || !file || !pabl_plugin_part_name_valid(part)) {
        fprintf(stderr, "shadow-add: valid --part and --file are required\n");
        return 1;
    }
    int ctl_fd = parse_ctl_fd_from_env();
    if (ctl_fd < 0) {
        fprintf(stderr, "shadow-add: must be called inside a shadow_prepare hook (PABL_CTL_FD missing)\n");
        return 1;
    }
    char clean_path[PATH_MAX];
    char clean_ctx[96];
    pabl_plugin_sanitize_line(file, clean_path, sizeof(clean_path));
    pabl_plugin_sanitize_line(ctx, clean_ctx, sizeof(clean_ctx));
    char line[PABL_PLUGIN_CTL_MAX_LINE];
    snprintf(line, sizeof(line), "SHADOW_ADD part=%s ctx=%s path=%s\n",
             part, clean_ctx[0] ? clean_ctx : "auto", clean_path);
    return (write_ctl_line(ctl_fd, line) == 0) ? 0 : 1;
}

int pabld_cmd_plugin_meta(int argc, char **argv)
{
    const char *key = NULL;
    const char *val = "";
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--key") == 0 && i + 1 < argc) {
            key = argv[++i];
        } else if (strcmp(argv[i], "--val") == 0 && i + 1 < argc) {
            val = argv[++i];
        } else {
            fprintf(stderr, "Usage: %s plugin-meta --key <k> --val <v>\n", argv[0]);
            return 1;
        }
    }
    if (!key || !key[0]) {
        fprintf(stderr, "plugin-meta: --key is required\n");
        return 1;
    }
    int ctl_fd = parse_ctl_fd_from_env();
    if (ctl_fd < 0) return 0;
    char kclean[48], vclean[192];
    pabl_plugin_sanitize_line(key, kclean, sizeof(kclean));
    pabl_plugin_sanitize_line(val, vclean, sizeof(vclean));
    char line[320];
    snprintf(line, sizeof(line), "META key=%s val=%s\n", kclean, vclean);
    return (write_ctl_line(ctl_fd, line) == 0) ? 0 : 1;
}

int pabld_resolve_slot_arg_ex(const char *spec, int *out_slot, int *out_active_slot)
{
    int active = -1;
    const char *env_act = getenv("PABL_ACTIVE_SLOT");
    if (env_act && strcmp(env_act, "a") == 0) active = 0;
    else if (env_act && strcmp(env_act, "b") == 0) active = 1;
    else active = pabld_detect_active_slot();

    if (out_active_slot) *out_active_slot = active;
    if (!spec || !spec[0]) return -1;

    if (strcmp(spec, "a") == 0 || strcmp(spec, "_a") == 0 || strcmp(spec, "0") == 0) {
        if (out_slot) *out_slot = 0;
        return 0;
    }
    if (strcmp(spec, "b") == 0 || strcmp(spec, "_b") == 0 || strcmp(spec, "1") == 0) {
        if (out_slot) *out_slot = 1;
        return 0;
    }
    if (strcmp(spec, "active") == 0) {
        if (active != 0 && active != 1) return -1;
        if (out_slot) *out_slot = active;
        return 0;
    }
    if (strcmp(spec, "target") == 0) {
        const char *env_tgt = getenv("PABL_TARGET_SLOT");
        if (env_tgt && strcmp(env_tgt, "a") == 0) {
            if (out_slot) *out_slot = 0;
            return 0;
        }
        if (env_tgt && strcmp(env_tgt, "b") == 0) {
            if (out_slot) *out_slot = 1;
            return 0;
        }
        if (active != 0 && active != 1) return -1;
        if (out_slot) *out_slot = 1 - active;
        return 0;
    }
    return -1;
}

int pabld_resolve_block_target(const char *part,
                               const char *slot_spec,
                               const char *dev_override,
                               int allow_active_write,
                               int is_write,
                               char *out_dev,
                               size_t out_sz,
                               char *err,
                               size_t err_sz)
{
    int slot = -1;
    int active = -1;
    if (pabld_resolve_slot_arg_ex(slot_spec, &slot, &active) != 0) {
        snprintf(err, err_sz, "invalid or unresolvable slot '%s'", slot_spec ? slot_spec : "");
        return -1;
    }
    if (is_write && active >= 0 && slot == active && !allow_active_write) {
        snprintf(err, err_sz, "refusing to modify active slot %s without --allow-active-slot",
                 pabld_slot_suffix(slot));
        return -1;
    }
    if (dev_override && dev_override[0]) {
        snprintf(out_dev, out_sz, "%s", dev_override);
        return 0;
    }
    if (!part || !pabl_plugin_part_name_valid(part)) {
        snprintf(err, err_sz, "invalid partition base name '%s'", part ? part : "");
        return -1;
    }
    char part_slot[64];
    snprintf(part_slot, sizeof(part_slot), "%s%s", part, pabld_slot_suffix(slot));
    if (pabld_resolve_real_part_dev(part_slot, out_dev, out_sz) != 0) {
        snprintf(err, err_sz, "cannot resolve partition '%s'", part_slot);
        return -1;
    }
    return 0;
}

int pabld_cmd_block_backup(int argc, char **argv)
{
    const char *part = NULL;
    const char *slot_spec = NULL;
    const char *out_path = NULL;
    const char *dev_override = NULL;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--part") == 0 && i + 1 < argc) part = argv[++i];
        else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) slot_spec = argv[++i];
        else if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
        else if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) dev_override = argv[++i];
        else {
            fprintf(stderr, "Usage: %s block-backup --part <base> --slot <a|b|active|target> --out <path> [--dev <path>]\n",
                    argv[0]);
            return 1;
        }
    }
    if (!slot_spec || !out_path || (!part && !dev_override)) {
        fprintf(stderr, "block-backup: --part, --slot and --out are required\n");
        return 1;
    }
    char dev[PATH_MAX], err[256] = {0};
    if (pabld_resolve_block_target(part, slot_spec, dev_override, 1, 0,
                                   dev, sizeof(dev), err, sizeof(err)) != 0) {
        fprintf(stderr, "block-backup: %s\n", err);
        return 1;
    }
    if (pabld_atomic_backup_partition(dev, out_path, err, sizeof(err)) != 0) {
        fprintf(stderr, "block-backup: %s\n", err);
        return 1;
    }
    printf("OK: backed up %s -> %s\n", dev, out_path);
    return 0;
}

int pabld_cmd_block_write(int argc, char **argv)
{
    const char *part = NULL;
    const char *slot_spec = NULL;
    const char *in_path = NULL;
    const char *sha_hex = NULL;
    const char *dev_override = NULL;
    int allow_active = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--part") == 0 && i + 1 < argc) part = argv[++i];
        else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) slot_spec = argv[++i];
        else if (strcmp(argv[i], "--in") == 0 && i + 1 < argc) in_path = argv[++i];
        else if (strcmp(argv[i], "--sha256") == 0 && i + 1 < argc) sha_hex = argv[++i];
        else if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) dev_override = argv[++i];
        else if (strcmp(argv[i], "--allow-active-slot") == 0) allow_active = 1;
        else if (strcmp(argv[i], "--pad-zero") == 0) { /* write_file_to_block_verified always pads */ }
        else {
            fprintf(stderr, "Usage: %s block-write --part <base> --slot <a|b|active|target> --in <path> [--sha256 <64hex>] [--pad-zero] [--allow-active-slot] [--dev <path>]\n",
                    argv[0]);
            return 1;
        }
    }
    if (!slot_spec || !in_path || (!part && !dev_override)) {
        fprintf(stderr, "block-write: --part, --slot and --in are required\n");
        return 1;
    }
    char dev[PATH_MAX], err[256] = {0};
    if (pabld_resolve_block_target(part, slot_spec, dev_override, allow_active, 1,
                                   dev, sizeof(dev), err, sizeof(err)) != 0) {
        fprintf(stderr, "block-write: %s\n", err);
        return 1;
    }
    uint8_t src_sha[32];
    if (pabld_hash_path_sha256(in_path, src_sha, err, sizeof(err)) != 0) {
        fprintf(stderr, "block-write: %s\n", err);
        return 1;
    }
    if (sha_hex && sha_hex[0]) {
        uint8_t exp_sha[32];
        if (pabld_parse_hex_sha256(sha_hex, exp_sha) != 0) {
            fprintf(stderr, "block-write: invalid --sha256 hex\n");
            return 1;
        }
        if (memcmp(src_sha, exp_sha, 32) != 0) {
            fprintf(stderr, "block-write: input sha256 does not match --sha256\n");
            return 1;
        }
    }
    if (pabld_write_file_to_block_verified(in_path, dev, src_sha, err, sizeof(err)) != 0) {
        fprintf(stderr, "block-write: %s\n", err);
        return 1;
    }
    char hex[65];
    pabl_sha256_hex(src_sha, hex);
    printf("OK: wrote & verified %s -> %s (sha256=%s)\n", in_path, dev, hex);
    return 0;
}

int pabld_cmd_block_exec_rw(int argc, char **argv)
{
    const char *part = NULL;
    const char *slot_spec = NULL;
    const char *dev_override = NULL;
    int allow_active = 0;
    int cmd_idx = -1;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--") == 0) {
            cmd_idx = i + 1;
            break;
        } else if (strcmp(argv[i], "--part") == 0 && i + 1 < argc) part = argv[++i];
        else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) slot_spec = argv[++i];
        else if (strcmp(argv[i], "--dev") == 0 && i + 1 < argc) dev_override = argv[++i];
        else if (strcmp(argv[i], "--allow-active-slot") == 0) allow_active = 1;
        else {
            fprintf(stderr, "Usage: %s block-exec-rw --part <base> --slot <a|b|active|target> [--allow-active-slot] [--dev <path>] -- <cmd> [args...]\n",
                    argv[0]);
            return 1;
        }
    }
    if (!slot_spec || cmd_idx < 0 || cmd_idx >= argc || (!part && !dev_override)) {
        fprintf(stderr, "block-exec-rw: --part, --slot and '-- <cmd>' are required\n");
        return 1;
    }
    char dev[PATH_MAX], err[256] = {0};
    if (pabld_resolve_block_target(part, slot_spec, dev_override, allow_active, 1,
                                   dev, sizeof(dev), err, sizeof(err)) != 0) {
        fprintf(stderr, "block-exec-rw: %s\n", err);
        return 1;
    }

    int had_fro = 0, old_fro = 0, old_blkro = 0;
    pabld_prepare_block_rw(dev, &had_fro, &old_fro, &old_blkro);

    pid_t pid = fork();
    if (pid < 0) {
        int e = errno;
        pabld_restore_block_ro(dev, had_fro, old_fro, old_blkro);
        fprintf(stderr, "block-exec-rw: fork failed: %s\n", strerror(e));
        return 1;
    }
    if (pid == 0) {
        execvp(argv[cmd_idx], &argv[cmd_idx]);
        fprintf(stderr, "block-exec-rw: exec %s failed: %s\n", argv[cmd_idx], strerror(errno));
        _exit(127);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    pabld_restore_block_ro(dev, had_fro, old_fro, old_blkro);

    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

int pabld_cmd_plugins(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr,
                "Usage: %s plugins <list [--json] | enable <id> [--no-reload] | "
                "disable <id> [--no-reload] | trigger <event> [--plugin <id>] [--slot <a|b>] [--target-slot <a|b>]>\n",
                argv[0]);
        return 1;
    }

    pabld_ensure_plugin_paths_init(argv[0]);
    const pabl_plugin_paths_t *pp = pabld_plugin_paths();

    if (strcmp(argv[2], "list") == 0) {
        int json_out = 0;
        for (int i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) json_out = 1;
            else {
                fprintf(stderr, "Usage: %s plugins list [--json]\n", argv[0]);
                return 1;
            }
        }
        if (json_out) {
            pabld_emit_plugins_json_array();
            putchar('\n');
            return 0;
        }
        pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
        size_t pcnt = pabl_plugin_discover(pp, plugins, PABL_MAX_PLUGINS);
        printf("Discovered %zu plugin(s):\n", pcnt);
        for (size_t i = 0; i < pcnt; i++) {
            const pabl_plugin_desc_t *p = &plugins[i];
            pabl_plugin_state_snap_t snap;
            memset(&snap, 0, sizeof(snap));
            if (!p->valid) {
                snprintf(snap.status, sizeof(snap.status), "INVALID");
                snprintf(snap.message, sizeof(snap.message), "%s", p->invalid_reason);
            } else if (pabl_plugin_read_state(pp, p->id, &snap) != 0) {
                snprintf(snap.status, sizeof(snap.status), "IDLE");
            }
            printf("  - %-20s enabled=%d source=%-13s prio=%-3d policy=%-11s state=%s%s%s\n",
                   p->id, p->enabled, pabl_plugin_source_name(p->source), p->priority,
                   pabl_failure_policy_name(p->failure_policy), snap.status,
                   snap.message[0] ? " (" : "", snap.message[0] ? snap.message : "");
            if (snap.message[0]) printf(")");
            printf("\n");
        }
        return 0;
    }

    if (strcmp(argv[2], "enable") == 0 || strcmp(argv[2], "disable") == 0) {
        int enable = (strcmp(argv[2], "enable") == 0);
        if (argc < 4) {
            fprintf(stderr, "Usage: %s plugins %s <id> [--no-reload]\n", argv[0], argv[2]);
            return 1;
        }
        const char *pid = argv[3];
        int no_reload = 0;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--no-reload") == 0) no_reload = 1;
            else {
                fprintf(stderr, "Usage: %s plugins %s <id> [--no-reload]\n", argv[0], argv[2]);
                return 1;
            }
        }
        pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
        size_t pcnt = pabl_plugin_discover(pp, plugins, PABL_MAX_PLUGINS);
        int found = 0;
        for (size_t i = 0; i < pcnt; i++) {
            if (strcmp(plugins[i].id, pid) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "plugins %s: plugin '%s' not found\n", argv[2], pid);
            return 1;
        }
        char err[256] = {0};
        if (pabl_plugin_set_override_enabled(pp, pid, enable, err, sizeof(err)) != 0) {
            fprintf(stderr, "plugins %s: %s\n", argv[2], err);
            return 1;
        }
        if (!no_reload) {
            char reply[256] = {0};
            if (pabld_send_daemon_reload(reply, sizeof(reply)) == 0) {
                printf("OK: plugin '%s' %s (%s)\n", pid, enable ? "enabled" : "disabled", reply);
                return 0;
            }
        }
        printf("OK: plugin '%s' %s\n", pid, enable ? "enabled" : "disabled");
        return 0;
    }

    if (strcmp(argv[2], "trigger") == 0) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s plugins trigger <event> [--plugin <id>] [--slot <a|b>] [--target-slot <a|b>]\n",
                    argv[0]);
            return 1;
        }
        pabl_event_id_t ev;
        if (pabl_event_from_name(argv[3], &ev) != 0) {
            fprintf(stderr, "plugins trigger: unknown event '%s'\n", argv[3]);
            return 1;
        }
        const char *only_plugin = NULL;
        int slot = pabld_detect_active_slot();
        if (slot < 0) slot = 0;
        int target_slot = 1 - slot;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--plugin") == 0 && i + 1 < argc) only_plugin = argv[++i];
            else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
                if (pabld_resolve_slot_arg_ex(argv[++i], &slot, NULL) != 0) {
                    fprintf(stderr, "plugins trigger: invalid --slot\n");
                    return 1;
                }
                target_slot = 1 - slot;
            } else if (strcmp(argv[i], "--target-slot") == 0 && i + 1 < argc) {
                if (pabld_resolve_slot_arg_ex(argv[++i], &target_slot, NULL) != 0) {
                    fprintf(stderr, "plugins trigger: invalid --target-slot\n");
                    return 1;
                }
            } else {
                fprintf(stderr, "plugins trigger: unknown arg '%s'\n", argv[i]);
                return 1;
            }
        }
        pabld_load_config();
        pabl_plugin_exec_ctx_t ctx;
        pabld_build_plugin_exec_ctx(&ctx, ev, slot, target_slot, PABL_MIGRATE_PLUGIN_BUDGET_MS);
        pabl_event_result_t res;
        int rc = pabl_event_dispatch_sync(pp, &ctx, only_plugin, &res);
        printf("event=%s ran=%d ok=%d warn=%d aborted=%d shadows=%zu",
               pabl_event_name(ev), res.ran_count, res.ok_count, res.warn_count,
               res.aborted, res.shadow_count);
        if (res.fail_plugin[0]) {
            printf(" fail_plugin=%s fail_code=%s fail_msg=%s",
                   res.fail_plugin, res.fail_code, res.fail_msg);
        }
        printf("\n");
        for (size_t s = 0; s < res.shadow_count; s++) {
            printf("  shadow: plugin=%s part=%s path=%s ctx=%s\n",
                   res.shadows[s].plugin_id, res.shadows[s].part_base,
                   res.shadows[s].backing_path,
                   res.shadows[s].selinux_ctx[0] ? res.shadows[s].selinux_ctx : "auto");
        }
        return (rc == 0 && !res.aborted) ? 0 : 1;
    }

    if (strcmp(argv[2], "config-get") == 0) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s plugins config-get <id> [--json]\n", argv[0]);
            return 1;
        }
        const char *pid = argv[3];
        int json_out = 0;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--json") == 0) json_out = 1;
            else {
                fprintf(stderr, "Usage: %s plugins config-get <id> [--json]\n", argv[0]);
                return 1;
            }
        }
        pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
        size_t pcnt = pabl_plugin_discover(pp, plugins, PABL_MAX_PLUGINS);
        const pabl_plugin_desc_t *found = NULL;
        for (size_t i = 0; i < pcnt; i++) {
            if (strcmp(plugins[i].id, pid) == 0) {
                found = &plugins[i];
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "plugins config-get: plugin '%s' not found\n", pid);
            return 1;
        }

        pabl_plugin_setting_kv_t kvs[PABL_PLUGIN_MAX_SETTINGS];
        size_t kv_cnt = 0;
        (void)pabl_plugin_read_settings(pp, pid, kvs, PABL_PLUGIN_MAX_SETTINGS, &kv_cnt);

        if (!json_out) {
            for (size_t i = 0; i < kv_cnt; i++) {
                printf("%s=%s\n", kvs[i].key, kvs[i].val);
            }
            return 0;
        }

        char *schema_buf = NULL;
        size_t schema_len = 0;
        char serr[128] = {0};
        int has_schema = (pabl_plugin_read_asset(found, "settings.schema.json",
                                                 PABL_PLUGIN_SCHEMA_MAX_BYTES,
                                                 &schema_buf, &schema_len,
                                                 serr, sizeof(serr)) == 0);
        printf("{");
        printf("\"plugin_id\":"); pabld_print_json_escaped(found->id); printf(",");
        printf("\"name\":"); pabld_print_json_escaped(found->name); printf(",");
        printf("\"has_schema\":%s,", has_schema ? "true" : "false");
        printf("\"has_web_ui\":%s,", found->has_web_ui ? "true" : "false");
        printf("\"schema_b64\":");
        if (has_schema && schema_buf) {
            char *b64 = pabl_b64_encode_alloc((const uint8_t *)schema_buf, schema_len);
            pabld_print_json_escaped(b64 ? b64 : "");
            free(b64);
        } else {
            printf("null");
        }
        free(schema_buf);
        printf(",\"values\":{");
        for (size_t i = 0; i < kv_cnt; i++) {
            if (i > 0) putchar(',');
            pabld_print_json_escaped(kvs[i].key);
            putchar(':');
            pabld_print_json_escaped(kvs[i].val);
        }
        printf("}}\n");
        return 0;
    }

    if (strcmp(argv[2], "config-set") == 0) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s plugins config-set <id> [--set KEY=VAL]... [--unset KEY]... [--no-reload]\n",
                    argv[0]);
            return 1;
        }
        const char *pid = argv[3];
        const char *set_keys[PABL_PLUGIN_MAX_SETTINGS];
        const char *set_vals[PABL_PLUGIN_MAX_SETTINGS];
        const char *unset_keys[PABL_PLUGIN_MAX_SETTINGS];
        char *owned_bufs[PABL_PLUGIN_MAX_SETTINGS];
        size_t set_cnt = 0, unset_cnt = 0, owned_cnt = 0;
        int no_reload = 0;

        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--set") == 0 && i + 1 < argc) {
                if (set_cnt >= PABL_PLUGIN_MAX_SETTINGS) {
                    fprintf(stderr, "plugins config-set: too many --set options\n");
                    for (size_t o = 0; o < owned_cnt; o++) free(owned_bufs[o]);
                    return 1;
                }
                char *dup = strdup(argv[++i]);
                char *eq = dup ? strchr(dup, '=') : NULL;
                if (!dup || !eq) {
                    free(dup);
                    fprintf(stderr, "plugins config-set: --set expects KEY=VAL\n");
                    for (size_t o = 0; o < owned_cnt; o++) free(owned_bufs[o]);
                    return 1;
                }
                *eq = '\0';
                owned_bufs[owned_cnt++] = dup;
                set_keys[set_cnt] = dup;
                set_vals[set_cnt] = eq + 1;
                set_cnt++;
            } else if (strcmp(argv[i], "--unset") == 0 && i + 1 < argc) {
                if (unset_cnt >= PABL_PLUGIN_MAX_SETTINGS) {
                    fprintf(stderr, "plugins config-set: too many --unset options\n");
                    for (size_t o = 0; o < owned_cnt; o++) free(owned_bufs[o]);
                    return 1;
                }
                unset_keys[unset_cnt++] = argv[++i];
            } else if (strcmp(argv[i], "--no-reload") == 0) {
                no_reload = 1;
            } else {
                fprintf(stderr, "plugins config-set: unknown option '%s'\n", argv[i]);
                for (size_t o = 0; o < owned_cnt; o++) free(owned_bufs[o]);
                return 1;
            }
        }

        pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
        size_t pcnt = pabl_plugin_discover(pp, plugins, PABL_MAX_PLUGINS);
        int found = 0;
        for (size_t i = 0; i < pcnt; i++) {
            if (strcmp(plugins[i].id, pid) == 0) {
                found = 1;
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "plugins config-set: plugin '%s' not found\n", pid);
            for (size_t o = 0; o < owned_cnt; o++) free(owned_bufs[o]);
            return 1;
        }

        char err[256] = {0};
        int wrc = pabl_plugin_write_settings(pp, pid, set_keys, set_vals, set_cnt,
                                             unset_keys, unset_cnt, err, sizeof(err));
        for (size_t o = 0; o < owned_cnt; o++) free(owned_bufs[o]);
        if (wrc != 0) {
            fprintf(stderr, "plugins config-set: %s\n", err);
            return 1;
        }
        if (!no_reload) {
            char reply[256] = {0};
            if (pabld_send_daemon_reload(reply, sizeof(reply)) == 0) {
                printf("OK: saved settings for '%s' (%s)\n", pid, reply);
                return 0;
            }
        }
        printf("OK: saved settings for '%s'\n", pid);
        return 0;
    }

    if (strcmp(argv[2], "web-read") == 0) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s plugins web-read <id> [--raw]\n", argv[0]);
            return 1;
        }
        const char *pid = argv[3];
        int raw_out = 0;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--raw") == 0) raw_out = 1;
            else {
                fprintf(stderr, "Usage: %s plugins web-read <id> [--raw]\n", argv[0]);
                return 1;
            }
        }
        pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
        size_t pcnt = pabl_plugin_discover(pp, plugins, PABL_MAX_PLUGINS);
        const pabl_plugin_desc_t *found = NULL;
        for (size_t i = 0; i < pcnt; i++) {
            if (strcmp(plugins[i].id, pid) == 0) {
                found = &plugins[i];
                break;
            }
        }
        if (!found) {
            fprintf(stderr, "plugins web-read: plugin '%s' not found\n", pid);
            return 1;
        }
        char *html_buf = NULL;
        size_t html_len = 0;
        char werr[160] = {0};
        if (pabl_plugin_read_asset(found, "web/index.html", PABL_PLUGIN_WEBUI_MAX_BYTES,
                                   &html_buf, &html_len, werr, sizeof(werr)) != 0) {
            fprintf(stderr, "plugins web-read: %s\n", werr);
            return 1;
        }
        if (raw_out) {
            (void)fwrite(html_buf, 1, html_len, stdout);
        } else {
            char *b64 = pabl_b64_encode_alloc((const uint8_t *)html_buf, html_len);
            if (!b64) {
                free(html_buf);
                fprintf(stderr, "plugins web-read: out of memory\n");
                return 1;
            }
            printf("%s\n", b64);
            free(b64);
        }
        free(html_buf);
        return 0;
    }

    if (strcmp(argv[2], "install") == 0) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s plugins install <zip_path> [--no-reload]\n", argv[0]);
            return 1;
        }
        const char *zip_path = argv[3];
        int no_reload = 0;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--no-reload") == 0) no_reload = 1;
            else {
                fprintf(stderr, "Usage: %s plugins install <zip_path> [--no-reload]\n", argv[0]);
                return 1;
            }
        }
        setvbuf(stdout, NULL, _IOLBF, 0);
        setvbuf(stderr, NULL, _IOLBF, 0);
        pabld_load_config();
        int slot = pabld_detect_active_slot();
        if (slot < 0) slot = 0;
        char byname_dir[PATH_MAX];
        if (pabld_resolve_platform_byname_dir(byname_dir, sizeof(byname_dir)) != 0) {
            snprintf(byname_dir, sizeof(byname_dir), "%s", PABL_BYNAME_DIR_A);
        }
        pabl_plugin_install_result_t ires;
        char err[384] = {0};
        if (pabl_plugin_install_zip(pp, zip_path, slot, byname_dir,
                                    pabld_cfg()->effective_device_key, &ires, err, sizeof(err)) != 0) {
            fprintf(stderr, "plugins install: %s\n", err[0] ? err : "failed");
            return 1;
        }
        if (!no_reload) {
            printf("- Reloading plugin registry...\n");
            fflush(stdout);
            char reply[256] = {0};
            if (pabld_send_daemon_reload(reply, sizeof(reply)) == 0) {
                printf("OK: installed plugin '%s' (%s, %d files%s) (%s)\n",
                       ires.plugin_id, ires.version, ires.files_extracted,
                       ires.had_customize ? ", customize.sh ok" : "", reply);
                fflush(stdout);
                return 0;
            }
        }
        printf("OK: installed plugin '%s' (%s, %d files%s)\n",
               ires.plugin_id, ires.version, ires.files_extracted,
               ires.had_customize ? ", customize.sh ok" : "");
        fflush(stdout);
        return 0;
    }

    if (strcmp(argv[2], "remove") == 0) {
        if (argc < 4) {
            fprintf(stderr, "Usage: %s plugins remove <id> [--purge-data] [--no-reload]\n", argv[0]);
            return 1;
        }
        const char *pid = argv[3];
        int purge_data = 0;
        int no_reload = 0;
        for (int i = 4; i < argc; i++) {
            if (strcmp(argv[i], "--purge-data") == 0) purge_data = 1;
            else if (strcmp(argv[i], "--no-reload") == 0) no_reload = 1;
            else {
                fprintf(stderr, "Usage: %s plugins remove <id> [--purge-data] [--no-reload]\n", argv[0]);
                return 1;
            }
        }
        char err[256] = {0};
        if (pabl_plugin_remove_user(pp, pid, purge_data, err, sizeof(err)) != 0) {
            fprintf(stderr, "plugins remove: %s\n", err);
            return 1;
        }
        if (!no_reload) {
            char reply[256] = {0};
            if (pabld_send_daemon_reload(reply, sizeof(reply)) == 0) {
                printf("OK: removed user plugin '%s' (%s)\n", pid, reply);
                return 0;
            }
        }
        printf("OK: removed user plugin '%s'\n", pid);
        return 0;
    }

    fprintf(stderr, "plugins: unknown action '%s'\n", argv[2]);
    return 1;
}

int pabld_cmd_notify(int argc, char **argv)
{
    const char *title = "PABL-FB OTA Bridge";
    const char *tag = NULL;
    const char *cmd_bin = NULL;
    uint32_t uid = PABL_NOTIFY_DEFAULT_UID;
    int force = 0;
    int force_sync = 0;
    char body[512] = {0};

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
            title = argv[++i];
        } else if (strcmp(argv[i], "--tag") == 0 && i + 1 < argc) {
            tag = argv[++i];
        } else if (strcmp(argv[i], "--uid") == 0 && i + 1 < argc) {
            long u = strtol(argv[++i], NULL, 10);
            if (u < 0 || u > 65535) {
                fprintf(stderr, "notify: invalid --uid\n");
                return 1;
            }
            uid = (uint32_t)u;
        } else if (strcmp(argv[i], "--cmd") == 0 && i + 1 < argc) {
            cmd_bin = argv[++i];
        } else if (strcmp(argv[i], "--force") == 0) {
            force = 1;
        } else if (strcmp(argv[i], "--sync") == 0) {
            force_sync = 1;
        } else if (argv[i][0] == '-' && argv[i][1] == '-') {
            fprintf(stderr, "notify: unknown option '%s'\n", argv[i]);
            return 1;
        } else {
            if (body[0]) {
                size_t cur = strlen(body);
                if (cur + 1 < sizeof(body)) {
                    body[cur] = ' ';
                    body[cur + 1] = '\0';
                }
            }
            size_t cur = strlen(body);
            snprintf(body + cur, sizeof(body) - cur, "%s", argv[i]);
        }
    }

    if (!body[0]) {
        fprintf(stderr,
                "Usage: %s notify [--title <title>] [--tag <tag>] [--uid <2000>] [--force] [--sync] [--cmd <path>] <message...>\n",
                argv[0]);
        return 1;
    }

    int ctl_fd = parse_ctl_fd_from_env();
    if (ctl_fd >= 0 && !force_sync && !cmd_bin && uid == PABL_NOTIFY_DEFAULT_UID) {
        char clean_title[97], clean_body[361];
        pabl_plugin_sanitize_line(title, clean_title, sizeof(clean_title));
        pabl_plugin_sanitize_line(body, clean_body, sizeof(clean_body));
        char *tb64 = pabl_b64_encode_alloc((const uint8_t *)clean_title, strlen(clean_title));
        if (!tb64) return 1;
        char line[PABL_PLUGIN_CTL_MAX_LINE];
        if (tag && tag[0]) {
            snprintf(line, sizeof(line), "NOTIFY tag=%s title_b64=%s msg=%s\n",
                     tag, tb64, clean_body);
        } else {
            snprintf(line, sizeof(line), "NOTIFY title_b64=%s msg=%s\n", tb64, clean_body);
        }
        free(tb64);
        return (write_ctl_line(ctl_fd, line) == 0) ? 0 : 1;
    }

    char err[256] = {0};
    if (pabl_send_shell_notification(title, body, tag, uid, force, cmd_bin, err, sizeof(err)) != 0) {
        fprintf(stderr, "notify: %s\n", err[0] ? err : "failed");
        return 1;
    }
    return 0;
}
