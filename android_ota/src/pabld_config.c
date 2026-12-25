#define _GNU_SOURCE
#include "pabld_config.h"
#include "pabld_util.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

static pabld_config_t g_cfg;
static pabl_plugin_paths_t g_plugin_paths;
static int g_plugin_paths_ready = 0;

pabld_config_t *pabld_cfg(void)
{
    return &g_cfg;
}

const pabl_plugin_paths_t *pabld_plugin_paths(void)
{
    pabld_ensure_plugin_paths_init(NULL);
    return &g_plugin_paths;
}

void pabld_ensure_plugin_paths_init(const char *argv0_opt)
{
    if (!g_plugin_paths_ready) {
        pabl_plugin_paths_init(&g_plugin_paths, argv0_opt);
        g_plugin_paths_ready = 1;
    }
}

void pabld_reset_plugin_paths_for_test(void)
{
    memset(&g_plugin_paths, 0, sizeof(g_plugin_paths));
    g_plugin_paths_ready = 0;
}

void pabld_build_plugin_exec_ctx(pabl_plugin_exec_ctx_t *ctx,
                                 pabl_event_id_t ev,
                                 int active_slot,
                                 int target_slot,
                                 int budget_ms)
{
    memset(ctx, 0, sizeof(*ctx));
    ctx->event = ev;
    pabl_event_make_tx_id(ctx->tx_id, sizeof(ctx->tx_id));
    ctx->active_slot = (active_slot == 0 || active_slot == 1) ? active_slot : 0;
    ctx->target_slot = (target_slot == 0 || target_slot == 1) ? target_slot : (1 - ctx->active_slot);
    if (pabld_resolve_platform_byname_dir(ctx->byname_dir, sizeof(ctx->byname_dir)) != 0) {
        snprintf(ctx->byname_dir, sizeof(ctx->byname_dir), "%s", PABL_BYNAME_DIR_A);
    }
    snprintf(ctx->device_key, sizeof(ctx->device_key), "%s",
             g_cfg.effective_device_key[0] ? g_cfg.effective_device_key : "unknown");
    ctx->ksud_restore_init_boot = g_cfg.ksud_restore_init_boot;
    ctx->ksud_patch_ota = g_cfg.ksud_patch_ota;
    snprintf(ctx->ksud_kmi, sizeof(ctx->ksud_kmi), "%s",
             g_cfg.ksud_kmi[0] ? g_cfg.ksud_kmi : "auto");
    ctx->budget_ms = budget_ms;
}

void pabld_resolve_device_and_holes_profile(void)
{
    char prop_dev[64] = {0};
    pabld_read_android_prop_or_fallback("ro.product.device", prop_dev, sizeof(prop_dev));
    if (!prop_dev[0]) {
        pabld_read_android_prop_or_fallback("ro.product.vendor.device", prop_dev, sizeof(prop_dev));
    }
    if (!prop_dev[0]) {
        pabld_read_android_prop_or_fallback("ro.build.product", prop_dev, sizeof(prop_dev));
    }
    snprintf(g_cfg.detected_device, sizeof(g_cfg.detected_device), "%s",
             prop_dev[0] ? prop_dev : "unknown");

    char prop_model[64] = {0};
    pabld_read_android_prop_or_fallback("ro.product.model", prop_model, sizeof(prop_model));
    if (!prop_model[0]) {
        pabld_read_android_prop_or_fallback("ro.product.vendor.model", prop_model, sizeof(prop_model));
    }
    snprintf(g_cfg.device_model, sizeof(g_cfg.device_model), "%s",
             prop_model[0] ? prop_model : "unknown");

    if (g_cfg.device_id[0] && strcasecmp(g_cfg.device_id, "auto") != 0) {
        snprintf(g_cfg.effective_device_key, sizeof(g_cfg.effective_device_key), "%s",
                 g_cfg.device_id);
    } else if (strcmp(g_cfg.detected_device, "unknown") != 0) {
        snprintf(g_cfg.effective_device_key, sizeof(g_cfg.effective_device_key), "%s",
                 g_cfg.detected_device);
    } else {
        snprintf(g_cfg.effective_device_key, sizeof(g_cfg.effective_device_key), "%s",
                 g_cfg.device_model);
    }

    g_cfg.gpt_hole_count = 0;
    g_cfg.gpt_holes_config_error = 0;
    g_cfg.gpt_holes_config_err[0] = '\0';

    if (!g_cfg.gpt_holes_spec[0] || strcasecmp(g_cfg.gpt_holes_spec, "auto") == 0) {
        size_t n = pabl_builtin_gpt_holes_for_device(g_cfg.effective_device_key,
                                                     g_cfg.gpt_holes, PABL_MAX_GPT_HOLES);
        if (n == 0 && strcmp(g_cfg.device_model, "unknown") != 0) {
            n = pabl_builtin_gpt_holes_for_device(g_cfg.device_model,
                                                  g_cfg.gpt_holes, PABL_MAX_GPT_HOLES);
        }
        g_cfg.gpt_hole_count = n;
    } else {
        if (pabl_parse_gpt_holes_spec(g_cfg.gpt_holes_spec,
                                      g_cfg.gpt_holes, PABL_MAX_GPT_HOLES,
                                      &g_cfg.gpt_hole_count,
                                      g_cfg.gpt_holes_config_err,
                                      sizeof(g_cfg.gpt_holes_config_err)) != 0) {
            g_cfg.gpt_holes_config_error = 1;
            g_cfg.gpt_hole_count = 0;
        }
    }
}

int pabld_is_valid_pinned_part_name(const char *name, char *err, size_t err_sz)
{
    if (!name || !name[0]) {
        if (err && err_sz) snprintf(err, err_sz, "empty partition name");
        return 0;
    }
    size_t len = strlen(name);
    if (len >= 32U) {
        if (err && err_sz) snprintf(err, err_sz, "partition name '%s' too long (max 31)", name);
        return 0;
    }
    if (name[0] == '-' || name[0] == '.') {
        if (err && err_sz) snprintf(err, err_sz, "invalid partition name '%s'", name);
        return 0;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (!isalnum(c) && c != '_' && c != '-') {
            if (err && err_sz) snprintf(err, err_sz, "invalid character in partition name '%s'", name);
            return 0;
        }
    }
    if (len >= 2U && (strcmp(name + len - 2U, "_a") == 0 || strcmp(name + len - 2U, "_b") == 0)) {
        if (err && err_sz) {
            snprintf(err, err_sz, "partition '%s' must be a base name without _a/_b slot suffix", name);
        }
        return 0;
    }
    if (strcmp(name, "boot") == 0) {
        if (err && err_sz) snprintf(err, err_sz, "'boot' is managed by PABL-FB TrailingBoot and cannot be pinned");
        return 0;
    }
    if (strcmp(name, "init_boot") == 0) {
        if (err && err_sz) snprintf(err, err_sz, "'init_boot' is managed by ksud shadow/patch and cannot be pinned");
        return 0;
    }
    pabld_ensure_plugin_paths_init(NULL);
    {
        pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
        size_t pcnt = pabl_plugin_discover(&g_plugin_paths, plugins, PABL_MAX_PLUGINS);
        char owner[64] = {0};
        if (pabl_plugin_is_part_managed(plugins, pcnt, name, owner, sizeof(owner))) {
            if (err && err_sz) {
                snprintf(err, err_sz, "'%s' is managed by plugin '%s' and cannot be pinned",
                         name, owner);
            }
            return 0;
        }
    }
    return 1;
}

int pabld_parse_pinned_partitions_csv(const char *spec, char out_names[MAX_PINNED_PARTS][32],
                                      size_t *out_count, char *err, size_t err_sz)
{
    if (!out_count) return -1;
    *out_count = 0;
    if (!spec) return 0;

    char copy[1024];
    snprintf(copy, sizeof(copy), "%s", spec);
    char *trimmed = pabld_trim_ws(copy);
    if (*trimmed == '\0' || strcasecmp(trimmed, "none") == 0) {
        return 0;
    }

    char *p = trimmed;
    size_t cnt = 0;
    for (;;) {
        char *comma = strchr(p, ',');
        if (comma) *comma = '\0';
        char *tok = pabld_trim_ws(p);
        if (*tok == '\0') {
            if (err && err_sz) snprintf(err, err_sz, "empty entry in pinned_partitions list");
            return -1;
        }
        if (!pabld_is_valid_pinned_part_name(tok, err, err_sz)) {
            return -1;
        }
        for (size_t i = 0; i < cnt; i++) {
            if (strcmp(out_names[i], tok) == 0) {
                if (err && err_sz) snprintf(err, err_sz, "duplicate partition '%s' in pinned_partitions", tok);
                return -1;
            }
        }
        if (cnt >= MAX_PINNED_PARTS) {
            if (err && err_sz) snprintf(err, err_sz, "too many pinned partitions (max %d)", MAX_PINNED_PARTS);
            return -1;
        }
        snprintf(out_names[cnt], 32, "%s", tok);
        cnt++;
        if (!comma) break;
        p = comma + 1;
    }
    *out_count = cnt;
    return 0;
}

int pabld_validate_manifest_url(const char *url, char *err, size_t err_sz)
{
    if (!url || (strncmp(url, "https://", 8) != 0 && strncmp(url, "http://", 7) != 0)) {
        if (err && err_sz) snprintf(err, err_sz, "URL must start with https:// or http://");
        return -1;
    }
    size_t len = strlen(url);
    if (len >= 500U) {
        if (err && err_sz) snprintf(err, err_sz, "URL too long");
        return -1;
    }
    for (size_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)url[i];
        if (c <= 0x20U || c > 0x7EU || c == '"' || c == '\'' || c == '\\') {
            if (err && err_sz) snprintf(err, err_sz, "URL contains invalid character");
            return -1;
        }
    }
    return 0;
}

void pabld_set_default_config_values(void)
{
    memset(&g_cfg, 0, sizeof(g_cfg));
    snprintf(g_cfg.pinned[0].part_base, sizeof(g_cfg.pinned[0].part_base), "abl");
    snprintf(g_cfg.pinned[0].selinux_ctx, sizeof(g_cfg.pinned[0].selinux_ctx), "%s", SELINUX_CTX_VENDOR_AB_BLK);
    snprintf(g_cfg.pinned[1].part_base, sizeof(g_cfg.pinned[1].part_base), "xbl");
    snprintf(g_cfg.pinned[1].selinux_ctx, sizeof(g_cfg.pinned[1].selinux_ctx), "%s", SELINUX_CTX_XBL_BLK);
    g_cfg.pinned_count = 2;
    g_cfg.check_oem_pubkey = 1;
    g_cfg.use_pinned_pabl_fb = 0;
    g_cfg.ksud_patch_ota = 1;
    g_cfg.ksud_restore_init_boot = 1;
    snprintf(g_cfg.ksud_kmi, sizeof(g_cfg.ksud_kmi), "auto");
    snprintf(g_cfg.update_manifest_url, sizeof(g_cfg.update_manifest_url),
             "%s", PABL_DEFAULT_UPDATE_JSON_URL);
    snprintf(g_cfg.device_id, sizeof(g_cfg.device_id), "auto");
    snprintf(g_cfg.gpt_holes_spec, sizeof(g_cfg.gpt_holes_spec), "auto");
}

void pabld_load_config_from_path(const char *cfg_path)
{
    pabld_set_default_config_values();

    FILE *fp = cfg_path ? fopen(cfg_path, "r") : NULL;
    if (!fp) {
        pabld_resolve_device_and_holes_profile();
        return;
    }

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char *s = pabld_trim_ws(line);
        if (*s == '\0' || *s == '#') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = pabld_trim_ws(s);
        char *v = pabld_trim_ws(eq + 1);

        if (strcmp(k, "pinned_partitions") == 0) {
            char names[MAX_PINNED_PARTS][32];
            size_t cnt = 0;
            char perr[160] = {0};
            if (pabld_parse_pinned_partitions_csv(v, names, &cnt, perr, sizeof(perr)) == 0) {
                g_cfg.pinned_count = cnt;
                for (size_t i = 0; i < cnt; i++) {
                    snprintf(g_cfg.pinned[i].part_base,
                             sizeof(g_cfg.pinned[0].part_base), "%s", names[i]);
                    snprintf(g_cfg.pinned[i].selinux_ctx,
                             sizeof(g_cfg.pinned[0].selinux_ctx), "%s",
                             pabld_default_ctx_for_part(names[i]));
                }
            } else {
                g_cfg.pinned_count = 0;
            }
        } else if (strcmp(k, "check_oem_pubkey") == 0) {
            g_cfg.check_oem_pubkey = (atoi(v) != 0);
        } else if (strcmp(k, "use_pinned_pabl_fb") == 0) {
            g_cfg.use_pinned_pabl_fb = (atoi(v) != 0);
        } else if (strcmp(k, "ksud_patch_ota") == 0) {
            g_cfg.ksud_patch_ota = (atoi(v) != 0);
        } else if (strcmp(k, "ksud_restore_init_boot") == 0) {
            g_cfg.ksud_restore_init_boot = (atoi(v) != 0);
        } else if (strcmp(k, "ksud_kmi") == 0) {
            if (*v) {
                snprintf(g_cfg.ksud_kmi, sizeof(g_cfg.ksud_kmi), "%s", v);
            }
        } else if (strcmp(k, "update_manifest_url") == 0) {
            if (*v) {
                snprintf(g_cfg.update_manifest_url, sizeof(g_cfg.update_manifest_url), "%s", v);
            }
        } else if (strcmp(k, "device_id") == 0) {
            if (*v) {
                snprintf(g_cfg.device_id, sizeof(g_cfg.device_id), "%s", v);
            }
        } else if (strcmp(k, "gpt_holes") == 0) {
            snprintf(g_cfg.gpt_holes_spec, sizeof(g_cfg.gpt_holes_spec), "%s",
                     *v ? v : "none");
        }
    }
    fclose(fp);
    pabld_resolve_device_and_holes_profile();
}

void pabld_load_config(void)
{
    pabld_load_config_from_path(PABL_CONFIG_PATH);
}

void pabld_reload_policy_fields_from_config_path(const char *cfg_path)
{
    FILE *fp = cfg_path ? fopen(cfg_path, "r") : NULL;
    if (!fp) return;
    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char *s = pabld_trim_ws(line);
        if (*s == '\0' || *s == '#') continue;
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = pabld_trim_ws(s);
        char *v = pabld_trim_ws(eq + 1);
        if (strcmp(k, "check_oem_pubkey") == 0) {
            g_cfg.check_oem_pubkey = (atoi(v) != 0);
        } else if (strcmp(k, "use_pinned_pabl_fb") == 0) {
            g_cfg.use_pinned_pabl_fb = (atoi(v) != 0);
        } else if (strcmp(k, "ksud_patch_ota") == 0) {
            g_cfg.ksud_patch_ota = (atoi(v) != 0);
        } else if (strcmp(k, "ksud_restore_init_boot") == 0) {
            g_cfg.ksud_restore_init_boot = (atoi(v) != 0);
        } else if (strcmp(k, "ksud_kmi") == 0 && *v) {
            snprintf(g_cfg.ksud_kmi, sizeof(g_cfg.ksud_kmi), "%s", v);
        }
    }
    fclose(fp);
}

void pabld_reload_policy_fields_from_config(void)
{
    pabld_reload_policy_fields_from_config_path(PABL_CONFIG_PATH);
}

int pabld_update_config_kv_batch(const char *cfg_path, const char **keys, const char **vals,
                                 size_t count, char *err, size_t err_sz)
{
    if (!cfg_path || !cfg_path[0]) {
        if (err && err_sz) snprintf(err, err_sz, "empty config path");
        return -1;
    }
    char parent[PATH_MAX];
    snprintf(parent, sizeof(parent), "%s", cfg_path);
    char *slash = strrchr(parent, '/');
    if (slash && slash != parent) {
        *slash = '\0';
        (void)pabld_mkdir_p(parent, 0700);
    }

    char tmp[PATH_MAX];
    int tn = snprintf(tmp, sizeof(tmp), "%s.tmp", cfg_path);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) {
        if (err && err_sz) snprintf(err, err_sz, "config path too long");
        return -1;
    }
    int out_fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out_fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "open %s failed: %s", tmp, strerror(errno));
        return -1;
    }

    int written_flags[32] = {0};
    if (count > 32U) {
        close(out_fd);
        unlink(tmp);
        if (err && err_sz) snprintf(err, err_sz, "too many config keys in batch");
        return -1;
    }

    FILE *in = fopen(cfg_path, "r");
    if (in) {
        char line[1024];
        while (fgets(line, sizeof(line), in)) {
            char copy[1024];
            snprintf(copy, sizeof(copy), "%s", line);
            char *s = pabld_trim_ws(copy);
            int matched = -1;
            if (*s != '\0' && *s != '#') {
                char *eq = strchr(s, '=');
                if (eq) {
                    *eq = '\0';
                    char *k = pabld_trim_ws(s);
                    for (size_t i = 0; i < count; i++) {
                        if (strcmp(k, keys[i]) == 0) {
                            matched = (int)i;
                            break;
                        }
                    }
                }
            }
            if (matched >= 0) {
                if (!written_flags[matched]) {
                    dprintf(out_fd, "%s=%s\n", keys[matched], vals[matched]);
                    written_flags[matched] = 1;
                }
            } else {
                size_t llen = strlen(line);
                if (llen > 0) {
                    (void)write(out_fd, line, llen);
                    if (line[llen - 1] != '\n') {
                        (void)write(out_fd, "\n", 1);
                    }
                }
            }
        }
        fclose(in);
    }

    for (size_t i = 0; i < count; i++) {
        if (!written_flags[i]) {
            dprintf(out_fd, "%s=%s\n", keys[i], vals[i]);
        }
    }
    if (fsync(out_fd) != 0) {
        int ferr = errno;
        close(out_fd);
        unlink(tmp);
        if (err && err_sz) snprintf(err, err_sz, "fsync %s failed: %s", tmp, strerror(ferr));
        return -1;
    }
    close(out_fd);
    if (rename(tmp, cfg_path) != 0) {
        int rerr = errno;
        unlink(tmp);
        if (err && err_sz) snprintf(err, err_sz, "rename %s -> %s failed: %s", tmp, cfg_path, strerror(rerr));
        return -1;
    }
    return 0;
}

int pabld_resolve_ksud_path(char *out, size_t out_sz)
{
    static const char *const cands[] = { "/data/adb/ksud", "/data/adb/ksu/bin/ksud" };
    for (size_t i = 0; i < sizeof(cands) / sizeof(cands[0]); i++) {
        if (access(cands[i], X_OK) == 0) {
            snprintf(out, out_sz, "%s", cands[i]);
            return 0;
        }
    }
    return -1;
}

int pabld_is_valid_kmi_str(const char *s)
{
    if (!s || strncmp(s, "android", 7) != 0) return 0;
    int has_dash = 0, has_dot = 0;
    size_t len = strlen(s);
    if (len < 10 || len >= 64) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '-') has_dash = 1;
        else if (c == '.') has_dot = 1;
        else if (!isalnum(c) && c != '_') return 0;
    }
    return (has_dash && has_dot);
}

int pabld_parse_kmi_from_uname_release(const char *release, char *out_kmi, size_t out_sz)
{
    if (!release || !out_kmi || out_sz == 0) return -1;
    unsigned int maj = 0, min = 0;
    const char *andr = strstr(release, "-android");
    if (sscanf(release, "%u.%u", &maj, &min) == 2 && andr != NULL) {
        const char *gp = andr + 8;
        unsigned int gen = 0;
        if (isdigit((unsigned char)*gp)) {
            while (isdigit((unsigned char)*gp)) {
                gen = gen * 10U + (unsigned int)(*gp - '0');
                gp++;
            }
            char cand[64];
            snprintf(cand, sizeof(cand), "android%u-%u.%u", gen, maj, min);
            if (pabld_is_valid_kmi_str(cand)) {
                snprintf(out_kmi, out_sz, "%s", cand);
                return 0;
            }
        }
    }
    return -1;
}

int pabld_detect_ksud_kmi(const char *ksud_path, char *out_kmi, size_t out_sz,
                          char *err, size_t err_sz)
{
    if (g_cfg.ksud_kmi[0] != '\0' && strcmp(g_cfg.ksud_kmi, "auto") != 0) {
        if (!pabld_is_valid_kmi_str(g_cfg.ksud_kmi)) {
            snprintf(err, err_sz, "invalid ksud_kmi '%s' in config.conf", g_cfg.ksud_kmi);
            return -1;
        }
        snprintf(out_kmi, out_sz, "%s", g_cfg.ksud_kmi);
        return 0;
    }

    struct utsname uts;
    if (uname(&uts) == 0 && pabld_parse_kmi_from_uname_release(uts.release, out_kmi, out_sz) == 0) {
        return 0;
    }

    int pfd[2];
    if (ksud_path && ksud_path[0] && pipe2(pfd, O_CLOEXEC) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]);
            dup2(pfd[1], STDOUT_FILENO);
            close(pfd[1]);
            int dn = open("/dev/null", O_RDWR);
            if (dn >= 0) {
                dup2(dn, STDIN_FILENO);
                dup2(dn, STDERR_FILENO);
                close(dn);
            }
            char *argv[] = { (char *)ksud_path, (char *)"boot-info", (char *)"current-kmi", NULL };
            execv(ksud_path, argv);
            _exit(127);
        }
        close(pfd[1]);
        char buf[128] = {0};
        size_t total = 0;
        while (total + 1 < sizeof(buf)) {
            ssize_t n = read(pfd[0], buf + total, sizeof(buf) - 1 - total);
            if (n < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (n == 0) break;
            total += (size_t)n;
        }
        close(pfd[0]);
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
        if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
            char *t = pabld_trim_ws(buf);
            if (pabld_is_valid_kmi_str(t)) {
                snprintf(out_kmi, out_sz, "%s", t);
                return 0;
            }
        }
    }

    snprintf(err, err_sz, "cannot detect KMI for ksud boot-patch (set ksud_kmi in config.conf)");
    return -1;
}

int pabld_cmp_list_dir_ent(const void *pa, const void *pb)
{
    const pabld_list_dir_ent_t *a = (const pabld_list_dir_ent_t *)pa;
    const pabld_list_dir_ent_t *b = (const pabld_list_dir_ent_t *)pb;
    if (a->is_dir != b->is_dir) {
        return b->is_dir - a->is_dir; /* dirs first */
    }
    if (a->is_dir) {
        return strcasecmp(a->name, b->name);
    }
    if (a->mtime != b->mtime) {
        return (a->mtime > b->mtime) ? -1 : 1; /* newest first */
    }
    return strcasecmp(a->name, b->name);
}
