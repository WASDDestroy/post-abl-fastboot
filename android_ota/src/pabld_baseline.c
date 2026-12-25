#define _GNU_SOURCE
#include "pabld_baseline.h"
#include "pabld_config.h"
#include "pabld_misc_ops.h"
#include "pabld_util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void pabld_write_baseline_meta_at(const char *stock_dir, int slot,
                                  const char *state, const char *source, const char *fp)
{
    const char *root = (stock_dir && stock_dir[0]) ? stock_dir : PABL_STOCK_DIR;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s/baseline.meta", root, pabld_slot_name(slot));
    (void)pabld_write_kv_meta(path, "state=%s\nsource=%s\nfingerprint=%s\ntime=%lld\n",
                              state ? state : "DIRTY",
                              source ? source : "unknown",
                              (fp && fp[0]) ? fp : "unknown",
                              (long long)time(NULL));
}

void pabld_write_baseline_meta(int slot, const char *state, const char *source, const char *fp)
{
    pabld_write_baseline_meta_at(PABL_STOCK_DIR, slot, state, source, fp);
}

int pabld_read_baseline_meta_at(const char *stock_dir, int slot,
                                char *out_state, size_t s_sz,
                                char *out_src, size_t src_sz,
                                char *out_fp, size_t fp_sz)
{
    if (out_state && s_sz) out_state[0] = '\0';
    if (out_src && src_sz) out_src[0] = '\0';
    if (out_fp && fp_sz) out_fp[0] = '\0';

    const char *root = (stock_dir && stock_dir[0]) ? stock_dir : PABL_STOCK_DIR;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/%s/baseline.meta", root, pabld_slot_name(slot));
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;

    char line[384];
    while (fgets(line, sizeof(line), fp)) {
        char *s = pabld_trim_ws(line);
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = pabld_trim_ws(s);
        char *v = pabld_trim_ws(eq + 1);
        if (strcmp(k, "state") == 0 && out_state) snprintf(out_state, s_sz, "%s", v);
        else if (strcmp(k, "source") == 0 && out_src) snprintf(out_src, src_sz, "%s", v);
        else if (strcmp(k, "fingerprint") == 0 && out_fp) snprintf(out_fp, fp_sz, "%s", v);
    }
    fclose(fp);
    return 0;
}

int pabld_read_baseline_meta(int slot,
                             char *out_state, size_t s_sz,
                             char *out_src, size_t src_sz,
                             char *out_fp, size_t fp_sz)
{
    return pabld_read_baseline_meta_at(PABL_STOCK_DIR, slot,
                                       out_state, s_sz, out_src, src_sz, out_fp, fp_sz);
}

void pabld_write_pinned_meta_at(const char *pinned_dir, const char *source, int captured_slot)
{
    const char *root = (pinned_dir && pinned_dir[0]) ? pinned_dir : PABL_PINNED_DIR;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/pinned.meta", root);
    (void)pabld_write_kv_meta(path, "source=%s\ncaptured_slot=%s\ntime=%lld\n",
                              source ? source : "unknown",
                              (captured_slot >= 0) ? pabld_slot_suffix(captured_slot) : "manual",
                              (long long)time(NULL));
}

void pabld_write_pinned_meta(const char *source, int captured_slot)
{
    pabld_write_pinned_meta_at(PABL_PINNED_DIR, source, captured_slot);
}

int pabld_read_pinned_meta_at(const char *pinned_dir,
                              char *out_src, size_t src_sz,
                              char *out_slot, size_t slot_sz)
{
    if (out_src && src_sz) snprintf(out_src, src_sz, "unknown");
    if (out_slot && slot_sz) snprintf(out_slot, slot_sz, "unknown");
    const char *root = (pinned_dir && pinned_dir[0]) ? pinned_dir : PABL_PINNED_DIR;
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s/pinned.meta", root);
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *s = pabld_trim_ws(line);
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = pabld_trim_ws(s);
        char *v = pabld_trim_ws(eq + 1);
        if (strcmp(k, "source") == 0 && out_src) snprintf(out_src, src_sz, "%s", v);
        else if (strcmp(k, "captured_slot") == 0 && out_slot) snprintf(out_slot, slot_sz, "%s", v);
    }
    fclose(fp);
    return 0;
}

int pabld_read_pinned_meta(char *out_src, size_t src_sz, char *out_slot, size_t slot_sz)
{
    return pabld_read_pinned_meta_at(PABL_PINNED_DIR, out_src, src_sz, out_slot, slot_sz);
}

void pabld_sanitize_last_error_msg(const char *err_msg, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    char clean[160];
    if (!err_msg || !err_msg[0]) {
        snprintf(clean, sizeof(clean), "migration failed");
    } else if (strstr(err_msg, "OEM AVB pubkey mismatch") != NULL) {
        snprintf(clean, sizeof(clean), "boot signature mismatch!");
    } else {
        size_t j = 0;
        for (size_t i = 0; err_msg[i] && j + 1 < sizeof(clean); i++) {
            unsigned char c = (unsigned char)err_msg[i];
            if (c == '\r' || c == '\n' || c == '\t') c = ' ';
            if (c == ' ' && (j == 0 || clean[j - 1] == ' ')) continue;
            if (c >= 0x20 && c < 0x7F) {
                clean[j++] = (char)c;
            }
        }
        while (j > 0 && clean[j - 1] == ' ') {
            j--;
        }
        clean[j] = '\0';
        if (j == 0) {
            snprintf(clean, sizeof(clean), "migration failed");
        } else if (j >= 140) {
            memcpy(clean + 136, "...", 4);
        }
    }
    snprintf(out, out_sz, "%s", clean);
}

void pabld_clear_last_error(void)
{
    unlink(PABL_LAST_ERR_FILE);
}

void pabld_record_last_error(const char *err_msg)
{
    char clean[160];
    pabld_sanitize_last_error_msg(err_msg, clean, sizeof(clean));
    (void)pabld_write_kv_meta(PABL_LAST_ERR_FILE, "%s\n", clean);
}

int pabld_read_last_error(char *out, size_t out_sz)
{
    return pabld_read_trimmed_line_file(PABL_LAST_ERR_FILE, out, out_sz);
}

int pabld_is_single_pinned_stock_clean_at(const char *stock_dir, const char *pinned_dir,
                                          int slot, const char *part_base,
                                          int fast_sidecar,
                                          const uint8_t *opt_stock_sha, int has_stock_sha,
                                          const uint8_t *opt_pinned_sha, int has_pinned_sha,
                                          char *reason_buf, size_t reason_sz)
{
    if (reason_buf && reason_sz) reason_buf[0] = '\0';
    if (!part_base || !part_base[0]) {
        if (reason_buf && reason_sz) snprintf(reason_buf, reason_sz, "invalid partition");
        return 0;
    }

    const char *sroot = (stock_dir && stock_dir[0]) ? stock_dir : PABL_STOCK_DIR;
    const char *proot = (pinned_dir && pinned_dir[0]) ? pinned_dir : PABL_PINNED_DIR;

    char state[32] = {0}, src[64] = {0}, fp[256] = {0};
    int has_meta = (pabld_read_baseline_meta_at(sroot, slot, state, sizeof(state),
                                                src, sizeof(src), fp, sizeof(fp)) == 0);
    if (has_meta && strcmp(state, "CLEAN") != 0) {
        if (reason_buf && reason_sz) {
            snprintf(reason_buf, reason_sz, "marked %s", state[0] ? state : "DIRTY");
        }
        return 0;
    }

    char stock_path[PATH_MAX];
    snprintf(stock_path, sizeof(stock_path), "%s/%s/%s.img",
             sroot, pabld_slot_name(slot), part_base);
    if (access(stock_path, R_OK) != 0) {
        if (reason_buf && reason_sz) snprintf(reason_buf, reason_sz, "missing %s", part_base);
        return 0;
    }

    uint8_t s_sha[32];
    char err[128];
    if (has_stock_sha && opt_stock_sha) {
        memcpy(s_sha, opt_stock_sha, 32);
    } else if ((fast_sidecar
                    ? pabld_read_cached_sha256_fast(stock_path, s_sha, err, sizeof(err))
                    : pabld_verify_optional_sha256_sidecar(stock_path, s_sha, err, sizeof(err))) != 0) {
        if (reason_buf && reason_sz) snprintf(reason_buf, reason_sz, "corrupt %s", part_base);
        return 0;
    }

    int core_bootchain = pabld_is_abl_or_xbl_part(part_base);
    if (core_bootchain && (!has_meta || strcmp(src, "native_noavb_confirmed") != 0)) {
        char pinned_path[PATH_MAX];
        snprintf(pinned_path, sizeof(pinned_path), "%s/%s.img", proot, part_base);
        uint8_t p_sha[32];
        int p_ready = 0;
        if (has_pinned_sha && opt_pinned_sha) {
            memcpy(p_sha, opt_pinned_sha, 32);
            p_ready = 1;
        } else if (access(pinned_path, R_OK) == 0) {
            char perr[128] = {0};
            if ((fast_sidecar
                     ? pabld_read_cached_sha256_fast(pinned_path, p_sha, perr, sizeof(perr))
                     : pabld_hash_path_sha256(pinned_path, p_sha, NULL, 0)) == 0) {
                p_ready = 1;
            }
        }
        if (p_ready && memcmp(s_sha, p_sha, 32) == 0) {
            if (reason_buf && reason_sz) {
                snprintf(reason_buf, reason_sz, "DIRTY (%s matches pinned NO_AVB)", part_base);
            }
            return 0;
        }
    }

    if (core_bootchain && !has_meta) {
        if (reason_buf && reason_sz) {
            snprintf(reason_buf, reason_sz, "UNVERIFIED (missing baseline.meta)");
        }
        return 0;
    }

    if (reason_buf && reason_sz) {
        snprintf(reason_buf, reason_sz, "CLEAN (%s)",
                 (has_meta && src[0]) ? src : "stock archived");
    }
    return 1;
}

int pabld_is_single_pinned_stock_clean_ex(int slot, const char *part_base,
                                          int fast_sidecar,
                                          const uint8_t *opt_stock_sha, int has_stock_sha,
                                          const uint8_t *opt_pinned_sha, int has_pinned_sha,
                                          char *reason_buf, size_t reason_sz)
{
    return pabld_is_single_pinned_stock_clean_at(PABL_STOCK_DIR, PABL_PINNED_DIR,
                                                 slot, part_base, fast_sidecar,
                                                 opt_stock_sha, has_stock_sha,
                                                 opt_pinned_sha, has_pinned_sha,
                                                 reason_buf, reason_sz);
}

int pabld_is_single_pinned_stock_clean(int slot, const char *part_base,
                                       char *reason_buf, size_t reason_sz)
{
    return pabld_is_single_pinned_stock_clean_ex(slot, part_base, 0,
                                                 NULL, 0, NULL, 0,
                                                 reason_buf, reason_sz);
}

int pabld_is_stock_baseline_clean(int slot, char *reason_buf, size_t reason_sz)
{
    const pabld_config_t *cfg = pabld_cfg();
    if (cfg->pinned_count == 0) {
        char state[32] = {0}, src[64] = {0}, fp[256] = {0};
        int has_meta = (pabld_read_baseline_meta(slot, state, sizeof(state),
                                                 src, sizeof(src), fp, sizeof(fp)) == 0);
        if (has_meta && strcmp(state, "CLEAN") != 0) {
            snprintf(reason_buf, reason_sz, "marked %s", state[0] ? state : "DIRTY");
            return 0;
        }
        snprintf(reason_buf, reason_sz, "CLEAN (no pinned partitions)");
        return 1;
    }

    char last_clean[128] = "CLEAN (verified)";
    for (size_t i = 0; i < cfg->pinned_count; i++) {
        char part_reason[128] = {0};
        if (!pabld_is_single_pinned_stock_clean(slot, cfg->pinned[i].part_base,
                                                part_reason, sizeof(part_reason))) {
            snprintf(reason_buf, reason_sz, "%s", part_reason);
            return 0;
        }
        snprintf(last_clean, sizeof(last_clean), "%s", part_reason);
    }
    snprintf(reason_buf, reason_sz, "%s", last_clean);
    return 1;
}

int pabld_check_all_pinned_ready(void)
{
    const pabld_config_t *cfg = pabld_cfg();
    for (size_t i = 0; i < cfg->pinned_count; i++) {
        char ppath[PATH_MAX];
        snprintf(ppath, sizeof(ppath), "%s/%s.img", PABL_PINNED_DIR, cfg->pinned[i].part_base);
        uint8_t sha[32];
        char err[128];
        if (access(ppath, R_OK) != 0 ||
            pabld_verify_optional_sha256_sidecar(ppath, sha, err, sizeof(err)) != 0) {
            return 0;
        }
    }
    return 1;
}

void pabld_inspect_active_boot_state(int slot, int *out_has_pabl, int *out_boot_ok,
                                     const char **out_desc)
{
    int has_pabl = 0;
    int boot_ok = 0;
    const char *desc = "UNKNOWN";
    if (slot >= 0) {
        char bname[32], bdev[PATH_MAX];
        snprintf(bname, sizeof(bname), "boot%s", pabld_slot_suffix(slot));
        if (pabld_resolve_real_part_dev(bname, bdev, sizeof(bdev)) == 0) {
            int bfd = open(bdev, O_RDONLY | O_CLOEXEC);
            if (bfd >= 0) {
                pabl_trailing_boot_meta_t meta;
                char berr[128];
                if (pabl_inspect_phys_boot_fd(bfd, &meta, NULL, NULL, NULL, berr, sizeof(berr)) == 0) {
                    has_pabl = 1;
                    if (meta.flags & PABL_TB_FLAG_LOSSLESS_AVB) {
                        boot_ok = 1;
                        desc = "LOSSLESS_V2 (self-reconstructs)";
                    } else {
                        char fb[PATH_MAX];
                        snprintf(fb, sizeof(fb), "%s/%s/boot.img",
                                 PABL_STOCK_DIR, pabld_slot_name(slot));
                        if (access(fb, R_OK) == 0) {
                            boot_ok = 1;
                            desc = "LEGACY_V1 (using stock/boot.img fallback)";
                        } else {
                            desc = "LEGACY_V1 (reflash PABL-FB+kernel_boot OR supply --stock-boot)";
                        }
                    }
                } else {
                    desc = "NO PABL-FB TRAILING BOOT";
                }
                close(bfd);
            }
        }
    }
    if (out_has_pabl) *out_has_pabl = has_pabl;
    if (out_boot_ok) *out_boot_ok = boot_ok;
    if (out_desc) *out_desc = desc;
}

int pabld_eval_vbh_badge_ok(int active_slot, const char *migrated_slot_opt,
                            const void *vbh_store_opt, int store_state,
                            const char *live_digest, const char *live_verity)
{
    if (!vbh_store_opt || store_state != PABL_NO_AVB_VBH_STATE_VALID) {
        return 0;
    }
    const PABL_NO_AVB_VBH_STORE *store = (const PABL_NO_AVB_VBH_STORE *)vbh_store_opt;

    if (migrated_slot_opt && migrated_slot_opt[0]) {
        int target_slot = -1;
        if (strcasecmp(migrated_slot_opt, "_a") == 0 || strcasecmp(migrated_slot_opt, "a") == 0) {
            target_slot = 0;
        } else if (strcasecmp(migrated_slot_opt, "_b") == 0 || strcasecmp(migrated_slot_opt, "b") == 0) {
            target_slot = 1;
        }
        if (target_slot < 0) return 0;
        uint16_t pres = (target_slot == 0) ? PABL_NO_AVB_STORE_FLAG_SLOT_A : PABL_NO_AVB_STORE_FLAG_SLOT_B;
        const PABL_NO_AVB_VBH_SLOT_RECORD *trec = &store->Slots[target_slot];
        return ((store->Flags & pres) != 0U &&
                (trec->Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U &&
                (trec->Flags & PABL_NO_AVB_VBH_FLAG_CHAIN_OK) != 0U) ? 1 : 0;
    }

    if (active_slot != 0 && active_slot != 1) {
        return 0;
    }
    uint16_t pres = (active_slot == 0) ? PABL_NO_AVB_STORE_FLAG_SLOT_A : PABL_NO_AVB_STORE_FLAG_SLOT_B;
    const PABL_NO_AVB_VBH_SLOT_RECORD *rec = &store->Slots[active_slot];
    if ((store->Flags & pres) == 0U ||
        (rec->Flags & PABL_NO_AVB_VBH_FLAG_VALID) == 0U ||
        (rec->Flags & PABL_NO_AVB_VBH_FLAG_CHAIN_OK) == 0U) {
        return 0;
    }

    if ((rec->Flags & PABL_NO_AVB_VBH_FLAG_VER_DISABLED) != 0U) {
        return 1;
    }

    char exp_hex[129];
    if ((rec->Flags & PABL_NO_AVB_VBH_FLAG_SHA512) != 0U) {
        pabl_sha512_hex(rec->CmdlineDigest, exp_hex);
    } else {
        pabl_sha256_hex(rec->CmdlineDigest, exp_hex);
    }
    if (!live_digest || !live_digest[0] || strcasecmp(live_digest, exp_hex) != 0) {
        return 0;
    }

    const char *exp_verity = ((rec->Flags & PABL_NO_AVB_VBH_FLAG_HT_DISABLED) != 0U)
                                 ? "disabled"
                                 : "enforcing";
    if (!live_verity || !live_verity[0] || strcasecmp(live_verity, exp_verity) != 0) {
        return 0;
    }
    return 1;
}

void pabld_format_module_prop_description(int slot, int has_pabl, int baseline_ok, int pinned_ok,
                                          int vbh_ok, int fw_update_avail,
                                          int has_err, const char *err_txt,
                                          const char *migrated_slot_opt,
                                          char *out_desc, size_t out_sz)
{
    if (!out_desc || out_sz == 0) return;
    const char *prefix = "Allows incremental/full OTA when NO_AVB PABL-FB is present. ";
    const char *ok_emo = "\xE2\x9C\x85";
    const char *no_emo = "\xE2\x9D\x8C";
    const char *warn_emo = "\xE2\x9A\xA0\xEF\xB8\x8F";
    const char *up_emo = "\xE2\xAC\x86\xEF\xB8\x8F";
    const char *vbh_emo = vbh_ok ? ok_emo : warn_emo;
    char fw_seg[32];
    if (fw_update_avail) {
        snprintf(fw_seg, sizeof(fw_seg), " | Available FW %s", up_emo);
    } else {
        fw_seg[0] = '\0';
    }

    if (has_err) {
        snprintf(out_desc, out_sz, "%s[Status: ERROR %s, %s%s]",
                 prefix, no_emo, (err_txt && err_txt[0]) ? err_txt : "unknown", fw_seg);
    } else if (slot >= 0 && !has_pabl) {
        snprintf(out_desc, out_sz, "%s[Status: ERROR %s, active boot has no PABL-FB trailing boot%s]",
                 prefix, no_emo, fw_seg);
    } else if (migrated_slot_opt && migrated_slot_opt[0]) {
        snprintf(out_desc, out_sz, "%s[Status: Baseline %s | Pinned %s | VBHash %s%s, migrated to %s, reboot ready]",
                 prefix, ok_emo, ok_emo, vbh_emo, fw_seg, migrated_slot_opt);
    } else if (baseline_ok && pinned_ok) {
        snprintf(out_desc, out_sz, "%s[Status: Baseline %s | Pinned %s | VBHash %s%s]",
                 prefix, ok_emo, ok_emo, vbh_emo, fw_seg);
    } else if (!baseline_ok && pinned_ok) {
        snprintf(out_desc, out_sz,
                 "%s[Status: Baseline %s | Pinned %s | VBHash %s%s, apply full OTA or init-baseline first]",
                 prefix, no_emo, ok_emo, vbh_emo, fw_seg);
    } else if (baseline_ok && !pinned_ok) {
        snprintf(out_desc, out_sz,
                 "%s[Status: Baseline %s | Pinned %s | VBHash %s%s, run capture-pinned first]",
                 prefix, ok_emo, no_emo, vbh_emo, fw_seg);
    } else {
        snprintf(out_desc, out_sz,
                 "%s[Status: Baseline %s | Pinned %s | VBHash %s%s, run capture-pinned & apply full OTA or init-baseline]",
                 prefix, no_emo, no_emo, vbh_emo, fw_seg);
    }
}

int pabld_rewrite_module_prop_description_file(const char *prop_path, const char *new_desc)
{
    if (!prop_path || !prop_path[0] || !new_desc) return -1;
    FILE *in = fopen(prop_path, "r");
    if (!in) return -1;
    char tmp[PATH_MAX];
    int tn = snprintf(tmp, sizeof(tmp), "%s.tmp", prop_path);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) {
        fclose(in);
        return -1;
    }
    int out_fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out_fd < 0) {
        fclose(in);
        return -1;
    }

    char line[1024];
    int replaced = 0;
    while (fgets(line, sizeof(line), in)) {
        if (strncmp(line, "description=", 12) == 0) {
            dprintf(out_fd, "description=%s\n", new_desc);
            replaced = 1;
        } else {
            size_t len = strlen(line);
            (void)write(out_fd, line, len);
            if (len > 0 && line[len - 1] != '\n') {
                (void)write(out_fd, "\n", 1);
            }
        }
    }
    if (!replaced) {
        dprintf(out_fd, "description=%s\n", new_desc);
    }
    fclose(in);
    (void)fchmod(out_fd, 0644);
    fsync(out_fd);
    close(out_fd);
    if (rename(tmp, prop_path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

void pabld_update_module_prop_description(const char *migrated_slot_opt)
{
    const char *prop_path = getenv("PABL_MODULE_PROP");
    if (!prop_path || !prop_path[0]) {
        prop_path = PABL_DEFAULT_MODULE_PROP;
    }
    if (access(prop_path, R_OK) != 0) {
        return;
    }

    pabld_load_config();
    int slot = pabld_detect_active_slot();
    int pinned_ok = pabld_check_all_pinned_ready();
    char clean_reason[128] = {0};
    int stock_clean = (slot >= 0)
                          ? pabld_is_stock_baseline_clean(slot, clean_reason, sizeof(clean_reason))
                          : 0;
    int has_pabl = 0, boot_ok = 0;
    pabld_inspect_active_boot_state(slot, &has_pabl, &boot_ok, NULL);
    int baseline_ok = (stock_clean && boot_ok);

    char err_txt[160] = {0};
    int has_err = (pabld_read_last_error(err_txt, sizeof(err_txt)) == 0);
    if (!has_err) {
        const pabl_plugin_paths_t *pp = pabld_plugin_paths();
        pabl_plugin_desc_t plugins[PABL_MAX_PLUGINS];
        size_t pcnt = pabl_plugin_discover(pp, plugins, PABL_MAX_PLUGINS);
        for (size_t i = 0; i < pcnt; i++) {
            if (!plugins[i].enabled) continue;
            if (!plugins[i].valid) {
                snprintf(err_txt, sizeof(err_txt), "plugin %s invalid: %s",
                         plugins[i].id, plugins[i].invalid_reason);
                has_err = 1;
                break;
            }
            pabl_plugin_state_snap_t snap;
            if (pabl_plugin_read_state(pp, plugins[i].id, &snap) == 0 &&
                strcmp(snap.status, "ERROR") == 0) {
                snprintf(err_txt, sizeof(err_txt), "plugin %s: %s",
                         plugins[i].id, snap.message[0] ? snap.message : snap.code);
                has_err = 1;
                break;
            }
        }
    }

    int vbh_ok = 0;
    {
        char live_digest[160] = {0}, live_verity[32] = {0};
        pabld_read_android_prop_or_fallback("ro.boot.vbmeta.digest", live_digest, sizeof(live_digest));
        pabld_read_android_prop_or_fallback("ro.boot.veritymode", live_verity, sizeof(live_verity));
        PABL_NO_AVB_VBH_STORE vstore;
        int vst = PABL_NO_AVB_VBH_STATE_EMPTY;
        char verr[128] = {0};
        if (pabld_read_misc_vbh_store_path(NULL, &vstore, &vst, verr, sizeof(verr)) == 0) {
            vbh_ok = pabld_eval_vbh_badge_ok(slot, migrated_slot_opt, &vstore, vst,
                                             live_digest, live_verity);
        }
    }

    int fw_update_avail = 0;
    {
        uint32_t run_pabl_code = 0;
        char run_pabl_name[64] = {0};
        pabld_detect_running_pabl_version(&run_pabl_code, run_pabl_name, sizeof(run_pabl_name));
        pabl_update_hint_t hint;
        memset(&hint, 0, sizeof(hint));
        int hstate = PABL_HINT_STATE_EMPTY;
        char herr[128] = {0};
        if (pabld_read_misc_update_hint_path(NULL, &hint, &hstate, herr, sizeof(herr)) == 0 &&
            hstate == PABL_HINT_STATE_VALID &&
            (hint.flags & PABL_UPD_FLAG_ENABLED) != 0U &&
            hint.latest_pabl_ver_code > run_pabl_code &&
            hint.dismissed_ver_code < hint.latest_pabl_ver_code) {
            fw_update_avail = 1;
        }
    }

    char new_desc[512];
    pabld_format_module_prop_description(slot, has_pabl, baseline_ok, pinned_ok,
                                         vbh_ok, fw_update_avail, has_err, err_txt,
                                         migrated_slot_opt, new_desc, sizeof(new_desc));
    (void)pabld_rewrite_module_prop_description_file(prop_path, new_desc);
}

int pabld_capture_pinned_from_active(int force, int quiet)
{
    pabld_ensure_dirs();
    pabld_load_config();
    int slot = pabld_detect_active_slot();
    if (slot < 0) {
        if (!quiet) fprintf(stderr, "capture-pinned: cannot detect active slot\n");
        return 1;
    }

    const pabld_config_t *cfg = pabld_cfg();
    int captured_any = 0;
    for (size_t i = 0; i < cfg->pinned_count; i++) {
        const pinned_part_cfg_t *pc = &cfg->pinned[i];
        char dst[PATH_MAX];
        snprintf(dst, sizeof(dst), "%s/%s.img", PABL_PINNED_DIR, pc->part_base);
        if (!force && access(dst, R_OK) == 0) {
            uint8_t existing_sha[32];
            char err[128];
            if (pabld_verify_optional_sha256_sidecar(dst, existing_sha, err, sizeof(err)) == 0) {
                if (!quiet) {
                    printf("pinned/%s.img already present (kept; pass --force to recapture)\n",
                           pc->part_base);
                }
                continue;
            }
        }

        char part_slot[64], part_dev[PATH_MAX];
        snprintf(part_slot, sizeof(part_slot), "%s%s", pc->part_base, pabld_slot_suffix(slot));
        if (pabld_resolve_real_part_dev(part_slot, part_dev, sizeof(part_dev)) != 0) {
            if (!quiet) fprintf(stderr, "capture-pinned: cannot resolve %s\n", part_slot);
            return 1;
        }
        char err[256] = {0};
        if (pabld_atomic_backup_partition(part_dev, dst, err, sizeof(err)) != 0) {
            if (!quiet) fprintf(stderr, "capture-pinned: %s\n", err);
            return 1;
        }
        uint8_t sha[32];
        char hex[65] = {0};
        if (pabld_hash_path_sha256(dst, sha, NULL, 0) == 0) {
            pabl_sha256_hex(sha, hex);
        }
        if (!quiet) {
            printf("Captured working NO_AVB %s (%s) -> %s (sha256=%.16s...)\n",
                   part_slot, part_dev, dst, hex);
        }
        pabld_log_msg("INFO", "Captured pinned/%s.img from active %s (sha256=%.16s...)",
                      pc->part_base, part_slot, hex);
        captured_any = 1;
    }

    if (captured_any || force) {
        pabld_write_pinned_meta("active_slot_capture", slot);
    }
    pabld_update_module_prop_description(NULL);
    return 0;
}

static int run_ksud_boot_restore_cmd(const char *ksud_path, const char *live_img,
                                     const char *out_dir, const char *out_name_opt,
                                     int log_append)
{
    int flags = O_WRONLY | O_CREAT | O_CLOEXEC | (log_append ? O_APPEND : O_TRUNC);
    int lfd = open(PABL_KSUD_RESTORE_LOG_FILE, flags, 0600);
    pid_t pid = fork();
    if (pid < 0) {
        if (lfd >= 0) close(lfd);
        return -1;
    }
    if (pid == 0) {
        setenv("PATH", "/data/adb/ksu/bin:/system/bin:/vendor/bin:/sbin", 1);
        if (chdir(out_dir) != 0) {
            _exit(125);
        }
        int dn = open("/dev/null", O_RDONLY);
        if (dn >= 0) {
            dup2(dn, STDIN_FILENO);
            close(dn);
        }
        if (lfd >= 0) {
            dup2(lfd, STDOUT_FILENO);
            dup2(lfd, STDERR_FILENO);
            close(lfd);
        }
        if (out_name_opt && out_name_opt[0]) {
            char *argv[] = {
                (char *)ksud_path,
                (char *)"boot-restore",
                (char *)"-b",
                (char *)live_img,
                (char *)"-o",
                (char *)out_dir,
                (char *)"--out-name",
                (char *)out_name_opt,
                NULL
            };
            execv(ksud_path, argv);
        } else {
            char *argv[] = {
                (char *)ksud_path,
                (char *)"boot-restore",
                (char *)"-b",
                (char *)live_img,
                (char *)"-o",
                (char *)out_dir,
                NULL
            };
            execv(ksud_path, argv);
        }
        _exit(127);
    }

    if (lfd >= 0) close(lfd);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return (WIFEXITED(status) && WEXITSTATUS(status) == 0) ? 0 : -1;
}

int pabld_find_restored_img_in_dir(const char *dir_path, const char *preferred_name,
                                   char *out_path, size_t out_sz)
{
    if (!dir_path || !out_path || out_sz == 0) return -1;
    if (preferred_name && preferred_name[0]) {
        char cand[PATH_MAX];
        snprintf(cand, sizeof(cand), "%s/%s", dir_path, preferred_name);
        struct stat st;
        if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            snprintf(out_path, out_sz, "%s", cand);
            return 0;
        }
    }

    DIR *d = opendir(dir_path);
    if (!d) return -1;
    struct dirent *de;
    int found = 0;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        size_t nlen = strlen(de->d_name);
        if (nlen < 5 || strcmp(de->d_name + nlen - 4, ".img") != 0) continue;
        char cand[PATH_MAX];
        snprintf(cand, sizeof(cand), "%s/%s", dir_path, de->d_name);
        struct stat st;
        if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
            snprintf(out_path, out_sz, "%s", cand);
            found = 1;
            break;
        }
    }
    closedir(d);
    return found ? 0 : -1;
}

int pabld_restore_init_boot_shadow(int slot, int force, char *out_sha_hex, size_t sha_sz,
                                   char *err, size_t err_sz)
{
    if (out_sha_hex && sha_sz) out_sha_hex[0] = '\0';
    if (slot != 0 && slot != 1) {
        snprintf(err, err_sz, "invalid slot %d", slot);
        return -1;
    }
    pabld_ensure_dirs();

    char dst_path[PATH_MAX];
    snprintf(dst_path, sizeof(dst_path), "%s/%s/init_boot.img",
             PABL_STOCK_DIR, pabld_slot_name(slot));
    if (!force && access(dst_path, R_OK) == 0) {
        uint8_t existing_sha[32];
        char verr[128] = {0};
        if (pabld_verify_optional_sha256_sidecar(dst_path, existing_sha, verr, sizeof(verr)) == 0) {
            if (out_sha_hex && sha_sz >= 65U) {
                pabl_sha256_hex(existing_sha, out_sha_hex);
            }
            return 0;
        }
    }

    char ksud_path[PATH_MAX] = {0};
    if (pabld_resolve_ksud_path(ksud_path, sizeof(ksud_path)) != 0) {
        snprintf(err, err_sz, "ksud binary not found (/data/adb/ksud or /data/adb/ksu/bin/ksud)");
        return -1;
    }

    char ib_name[32], ib_dev[PATH_MAX];
    snprintf(ib_name, sizeof(ib_name), "init_boot%s", pabld_slot_suffix(slot));
    if (pabld_resolve_real_part_dev(ib_name, ib_dev, sizeof(ib_dev)) != 0) {
        snprintf(err, err_sz, "cannot resolve %s block device", ib_name);
        return -1;
    }

    int sfd = open(ib_dev, O_RDONLY | O_CLOEXEC);
    if (sfd < 0) {
        snprintf(err, err_sz, "open %s failed: %s", ib_dev, strerror(errno));
        return -1;
    }
    uint64_t part_sz = 0;
    if (pabld_get_fd_byte_size(sfd, &part_sz) != 0 || part_sz < PABL_BOOT_PAGE_SIZE) {
        close(sfd);
        snprintf(err, err_sz, "invalid size for %s", ib_dev);
        return -1;
    }

    char out_dir[PATH_MAX];
    snprintf(out_dir, sizeof(out_dir), "%s/out", PABL_KSUD_RESTORE_TMP_DIR);
    pabld_cleanup_dir_files(out_dir);
    (void)rmdir(out_dir);
    pabld_cleanup_dir_files(PABL_KSUD_RESTORE_TMP_DIR);

    if (pabld_mkdir_p(out_dir, 0700) != 0) {
        close(sfd);
        snprintf(err, err_sz, "mkdir %s failed: %s", out_dir, strerror(errno));
        return -1;
    }

    char live_img[PATH_MAX];
    snprintf(live_img, sizeof(live_img), "%s/live_init_boot.img", PABL_KSUD_RESTORE_TMP_DIR);
    int lfd = open(live_img, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (lfd < 0) {
        close(sfd);
        pabld_cleanup_dir_files(out_dir);
        (void)rmdir(out_dir);
        pabld_cleanup_dir_files(PABL_KSUD_RESTORE_TMP_DIR);
        snprintf(err, err_sz, "create %s failed: %s", live_img, strerror(errno));
        return -1;
    }
    int drc = pabld_copy_fd_region(sfd, 0, lfd, 0, part_sz);
    if (drc == 0 && fsync(lfd) != 0) drc = -1;
    close(lfd);
    close(sfd);
    if (drc != 0) {
        pabld_cleanup_dir_files(out_dir);
        (void)rmdir(out_dir);
        pabld_cleanup_dir_files(PABL_KSUD_RESTORE_TMP_DIR);
        snprintf(err, err_sz, "dump %s -> %s failed", ib_dev, live_img);
        return -1;
    }

    char restored_path[PATH_MAX] = {0};
    int cmd_ok = (run_ksud_boot_restore_cmd(ksud_path, live_img, out_dir,
                                            "restored_init_boot.img", 0) == 0 &&
                  pabld_find_restored_img_in_dir(out_dir, "restored_init_boot.img",
                                                 restored_path, sizeof(restored_path)) == 0);
    if (!cmd_ok) {
        pabld_cleanup_dir_files(out_dir);
        cmd_ok = (run_ksud_boot_restore_cmd(ksud_path, live_img, out_dir, NULL, 1) == 0 &&
                  pabld_find_restored_img_in_dir(out_dir, NULL,
                                                 restored_path, sizeof(restored_path)) == 0);
    }

    if (!cmd_ok) {
        char last_line[256] = {0};
        FILE *lfp = fopen(PABL_KSUD_RESTORE_LOG_FILE, "r");
        if (lfp) {
            char line[256];
            while (fgets(line, sizeof(line), lfp)) {
                char *t = pabld_trim_ws(line);
                if (*t) snprintf(last_line, sizeof(last_line), "%s", t);
            }
            fclose(lfp);
        }
        pabld_cleanup_dir_files(out_dir);
        (void)rmdir(out_dir);
        pabld_cleanup_dir_files(PABL_KSUD_RESTORE_TMP_DIR);
        snprintf(err, err_sz, "ksud boot-restore failed: %s",
                 last_line[0] ? last_line : "see logs/ksud_restore.log (ensure stock backup exists in init_boot)");
        return -1;
    }

    struct stat rst;
    uint8_t magic[8] = {0};
    int rfd = open(restored_path, O_RDONLY | O_CLOEXEC);
    ssize_t mr = (rfd >= 0) ? pread(rfd, magic, sizeof(magic), 0) : -1;
    int st_ok = (rfd >= 0 && fstat(rfd, &rst) == 0 && S_ISREG(rst.st_mode));
    if (rfd >= 0) close(rfd);
    if (!st_ok || mr != 8 || (uint64_t)rst.st_size < PABL_BOOT_PAGE_SIZE ||
        (uint64_t)rst.st_size > part_sz || memcmp(magic, "ANDROID!", 8) != 0) {
        pabld_cleanup_dir_files(out_dir);
        (void)rmdir(out_dir);
        pabld_cleanup_dir_files(PABL_KSUD_RESTORE_TMP_DIR);
        snprintf(err, err_sz, "invalid restored init_boot image produced by ksud (%s)", restored_path);
        return -1;
    }

    int irc = pabld_atomic_import_padded_image(restored_path, dst_path, part_sz, err, err_sz);
    pabld_cleanup_dir_files(out_dir);
    (void)rmdir(out_dir);
    pabld_cleanup_dir_files(PABL_KSUD_RESTORE_TMP_DIR);
    if (irc != 0) {
        return -1;
    }

    uint8_t final_sha[32];
    if (pabld_hash_path_sha256(dst_path, final_sha, err, err_sz) != 0) {
        return -1;
    }
    if (out_sha_hex && sha_sz >= 65U) {
        pabl_sha256_hex(final_sha, out_sha_hex);
    }
    return 0;
}

int pabld_cmd_verify_boot(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        fprintf(stderr, "open %s failed: %s\n", path, strerror(errno));
        return 1;
    }

    pabl_trailing_boot_meta_t meta;
    uint64_t front_end = 0;
    int has_pk = 0;
    uint8_t pk[32];
    char err[256] = {0};

    if (pabl_inspect_phys_boot_fd(fd, &meta, &front_end, &has_pk, pk, err, sizeof(err)) == 0) {
        char pk_hex[65] = "none";
        if (has_pk) pabl_sha256_hex(pk, pk_hex);
        printf("Physical PABL-FB + TrailingBoot: %s\n", path);
        printf("  front_payload_end : 0x%llx (%llu B)\n",
               (unsigned long long)front_end, (unsigned long long)front_end);
        printf("  pabt_version      : %u\n", meta.version);
        printf("  payload_offset    : 0x%llx\n", (unsigned long long)meta.payload_offset);
        printf("  payload_size      : 0x%llx (%llu B)\n",
               (unsigned long long)meta.payload_size, (unsigned long long)meta.payload_size);
        printf("  flags             : 0x%x%s\n", meta.flags,
               (meta.flags & PABL_TB_FLAG_LOSSLESS_AVB) ? " (LOSSLESS_AVB)" : " (LEGACY_V1)");
        printf("  orig_image_size   : 0x%llx\n", (unsigned long long)meta.orig_image_size);
        printf("  orig_vbmeta_off   : 0x%llx\n", (unsigned long long)meta.orig_vbmeta_offset);
        printf("  orig_part_size    : 0x%llx\n", (unsigned long long)meta.orig_partition_size);
        printf("  oem_pubkey_sha256 : %s\n", pk_hex);

        if (meta.flags & PABL_TB_FLAG_LOSSLESS_AVB) {
            uint8_t rsha[32];
            if (pabl_reconstruct_stock_boot_fd(fd, -1, rsha, err, sizeof(err)) == 0) {
                char rhex[65];
                pabl_sha256_hex(rsha, rhex);
                printf("  lossless_stock_sha: %s (VERIFIED)\n", rhex);
            } else {
                printf("  lossless_recon    : FAILED (%s)\n", err);
            }
        }
        close(fd);
        return 0;
    }

    pabl_boot_avb_info_t info;
    if (pabl_inspect_stock_boot_fd(fd, &info, err, sizeof(err)) == 0) {
        char pk_hex[65] = "none";
        if (info.has_pubkey) pabl_sha256_hex(info.pubkey_sha256, pk_hex);
        printf("Stock Boot Image: %s\n", path);
        printf("  partition_size    : 0x%llx (%llu B)\n",
               (unsigned long long)info.partition_size, (unsigned long long)info.partition_size);
        printf("  header_version    : %u\n", info.header_version);
        printf("  pure_payload_end  : 0x%llx\n", (unsigned long long)info.pure_payload_end);
        printf("  orig_image_size   : 0x%llx\n", (unsigned long long)info.orig_image_size);
        printf("  orig_vbmeta_off   : 0x%llx\n", (unsigned long long)info.orig_vbmeta_offset);
        printf("  vbmeta_size       : 0x%llx\n", (unsigned long long)info.vbmeta_size);
        printf("  oem_pubkey_sha256 : %s\n", pk_hex);
        close(fd);
        return 0;
    }

    close(fd);
    fprintf(stderr, "verify-boot failed on %s: %s\n", path, err);
    return 1;
}

int pabld_check_clean_stock_candidate_at(const char *pinned_dir, int slot, int active_slot,
                                         const char *part_base, const char *src_path,
                                         int native_noavb, int check_live_dev,
                                         char *err, size_t err_sz)
{
    if (!native_noavb && strncmp(src_path, "/dev/block/", 11) == 0) {
        snprintf(err, err_sz,
                 "REFUSED: dumping live %s (%s) creates a DIRTY stock baseline that breaks incremental OTA diffing! "
                 "Supply the unmodified stock image for your current OS build, use 'capture-pinned' + 1 Full OTA "
                 "to self-heal, or pass --stock-is-native-noavb if this build's stock %s natively supports NO_AVB.",
                 part_base, src_path, part_base);
        return -1;
    }

    uint8_t cand_sha[32];
    if (pabld_hash_path_sha256(src_path, cand_sha, err, err_sz) != 0) {
        return -1;
    }

    if (!native_noavb && pabld_is_abl_or_xbl_part(part_base)) {
        const char *proot = (pinned_dir && pinned_dir[0]) ? pinned_dir : PABL_PINNED_DIR;
        char pinned_path[PATH_MAX];
        snprintf(pinned_path, sizeof(pinned_path), "%s/%s.img", proot, part_base);
        uint8_t pinned_sha[32];
        if (access(pinned_path, R_OK) == 0 &&
            pabld_hash_path_sha256(pinned_path, pinned_sha, NULL, 0) == 0 &&
            memcmp(cand_sha, pinned_sha, 32) == 0) {
            snprintf(err, err_sz,
                     "REFUSED: %s matches pinned NO_AVB %s.img (dirty baseline)! "
                     "Supply unmodified stock %s for your current OS build, or rely on 1 Full OTA to self-heal.",
                     src_path, part_base, part_base);
            return -1;
        }

        if (check_live_dev && slot == active_slot) {
            char part_slot[64], live_dev[PATH_MAX];
            snprintf(part_slot, sizeof(part_slot), "%s%s", part_base, pabld_slot_suffix(slot));
            uint8_t live_sha[32];
            if (pabld_resolve_real_part_dev(part_slot, live_dev, sizeof(live_dev)) == 0 &&
                pabld_hash_path_sha256(live_dev, live_sha, NULL, 0) == 0 &&
                memcmp(cand_sha, live_sha, 32) == 0) {
                snprintf(err, err_sz,
                         "REFUSED: %s is byte-identical to live booted %s (%s)! "
                         "Live booted %s is the replaced NO_AVB binary, not clean stock. "
                         "Use 'capture-pinned' + 1 Full OTA to self-heal, or pass --stock-is-native-noavb if confirmed native.",
                         src_path, part_slot, live_dev, part_base);
                return -1;
            }
        }
    }
    return 0;
}

typedef struct {
    char        part_base[32];
    const char *path;
} init_part_arg_t;

int pabld_cmd_init_baseline(int argc, char **argv)
{
    const char *slot_arg = NULL;
    const char *stock_boot = NULL;
    const char *stock_init_boot = NULL;
    const char *pinned_pabl = NULL;
    const char *stock_dir_ovr = NULL;
    const char *pinned_dir_ovr = NULL;
    init_part_arg_t stock_parts[MAX_PINNED_PARTS];
    size_t stock_part_cnt = 0;
    init_part_arg_t pinned_parts[MAX_PINNED_PARTS];
    size_t pinned_part_cnt = 0;
    int native_noavb = 0;
    int no_capture = 0;
    int no_reload = 0;
    char err[512] = {0};

    for (int i = 2; i < argc; i++) {
        const char *add_stock_name = NULL, *add_stock_path = NULL;
        const char *add_pinned_name = NULL, *add_pinned_path = NULL;

        if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
            slot_arg = argv[++i];
        } else if (strcmp(argv[i], "--stock-abl") == 0 && i + 1 < argc) {
            add_stock_name = "abl";
            add_stock_path = argv[++i];
        } else if (strcmp(argv[i], "--stock-xbl") == 0 && i + 1 < argc) {
            add_stock_name = "xbl";
            add_stock_path = argv[++i];
        } else if (strcmp(argv[i], "--stock-recovery") == 0 && i + 1 < argc) {
            add_stock_name = "recovery";
            add_stock_path = argv[++i];
        } else if (strcmp(argv[i], "--stock-part") == 0 && i + 2 < argc) {
            add_stock_name = argv[++i];
            add_stock_path = argv[++i];
        } else if (strcmp(argv[i], "--stock-boot") == 0 && i + 1 < argc) {
            stock_boot = argv[++i];
        } else if (strcmp(argv[i], "--stock-init-boot") == 0 && i + 1 < argc) {
            stock_init_boot = argv[++i];
        } else if (strcmp(argv[i], "--pinned-abl") == 0 && i + 1 < argc) {
            add_pinned_name = "abl";
            add_pinned_path = argv[++i];
        } else if (strcmp(argv[i], "--pinned-xbl") == 0 && i + 1 < argc) {
            add_pinned_name = "xbl";
            add_pinned_path = argv[++i];
        } else if (strcmp(argv[i], "--pinned-recovery") == 0 && i + 1 < argc) {
            add_pinned_name = "recovery";
            add_pinned_path = argv[++i];
        } else if (strcmp(argv[i], "--pinned-part") == 0 && i + 2 < argc) {
            add_pinned_name = argv[++i];
            add_pinned_path = argv[++i];
        } else if (strcmp(argv[i], "--pinned-pabl-fb") == 0 && i + 1 < argc) {
            pinned_pabl = argv[++i];
        } else if (strcmp(argv[i], "--stock-dir") == 0 && i + 1 < argc) {
            stock_dir_ovr = argv[++i];
        } else if (strcmp(argv[i], "--pinned-dir") == 0 && i + 1 < argc) {
            pinned_dir_ovr = argv[++i];
        } else if (strcmp(argv[i], "--stock-is-native-noavb") == 0) {
            native_noavb = 1;
        } else if (strcmp(argv[i], "--no-capture") == 0) {
            no_capture = 1;
        } else if (strcmp(argv[i], "--no-reload") == 0) {
            no_reload = 1;
        } else {
            fprintf(stderr, "unknown argument: %s\n", argv[i]);
            return 1;
        }

        if (add_stock_name) {
            if (!pabld_is_valid_pinned_part_name(add_stock_name, err, sizeof(err))) {
                fprintf(stderr, "invalid stock partition name: %s\n", err);
                return 1;
            }
            if (stock_part_cnt >= MAX_PINNED_PARTS) {
                fprintf(stderr, "too many --stock-* arguments (max %d)\n", MAX_PINNED_PARTS);
                return 1;
            }
            snprintf(stock_parts[stock_part_cnt].part_base,
                     sizeof(stock_parts[0].part_base), "%s", add_stock_name);
            stock_parts[stock_part_cnt].path = add_stock_path;
            stock_part_cnt++;
        }
        if (add_pinned_name) {
            if (!pabld_is_valid_pinned_part_name(add_pinned_name, err, sizeof(err))) {
                fprintf(stderr, "invalid pinned partition name: %s\n", err);
                return 1;
            }
            if (pinned_part_cnt >= MAX_PINNED_PARTS) {
                fprintf(stderr, "too many --pinned-* arguments (max %d)\n", MAX_PINNED_PARTS);
                return 1;
            }
            snprintf(pinned_parts[pinned_part_cnt].part_base,
                     sizeof(pinned_parts[0].part_base), "%s", add_pinned_name);
            pinned_parts[pinned_part_cnt].path = add_pinned_path;
            pinned_part_cnt++;
        }
    }

    int custom_dirs = (stock_dir_ovr != NULL || pinned_dir_ovr != NULL);
    const char *stock_root = stock_dir_ovr ? stock_dir_ovr : PABL_STOCK_DIR;
    const char *pinned_root = pinned_dir_ovr ? pinned_dir_ovr : PABL_PINNED_DIR;
    if (!custom_dirs) {
        pabld_ensure_dirs();
    }
    pabld_load_config();

    int active_slot = pabld_detect_active_slot();
    int target_slot = -1;
    if (slot_arg) {
        if (strcmp(slot_arg, "a") == 0 || strcmp(slot_arg, "_a") == 0) target_slot = 0;
        else if (strcmp(slot_arg, "b") == 0 || strcmp(slot_arg, "_b") == 0) target_slot = 1;
        else {
            fprintf(stderr, "invalid --slot %s (expected a or b)\n", slot_arg);
            return 1;
        }
    } else {
        target_slot = active_slot;
        if (target_slot < 0) {
            fprintf(stderr, "cannot auto-detect active slot; specify --slot a|b\n");
            return 1;
        }
    }
    const char *sname = pabld_slot_name(target_slot);
    {
        char sdir[PATH_MAX];
        snprintf(sdir, sizeof(sdir), "%s/%s", stock_root, sname);
        if (pabld_mkdir_p(sdir, 0700) != 0 || pabld_mkdir_p(pinned_root, 0700) != 0) {
            fprintf(stderr, "failed creating target directories (%s / %s)\n", sdir, pinned_root);
            return 1;
        }
    }

    if (!no_capture && !custom_dirs && pinned_part_cnt == 0) {
        (void)pabld_capture_pinned_from_active(0, 0);
    }

    for (size_t i = 0; i < pinned_part_cnt; i++) {
        uint64_t part_sz = pabld_get_slot_partition_size_opt(pinned_parts[i].part_base, target_slot);
        if (strcmp(pinned_parts[i].part_base, "recovery") == 0) {
            if (pabld_validate_android_boot_img_file(pinned_parts[i].path, part_sz,
                                                     err, sizeof(err)) != 0) {
                fprintf(stderr, "pinned-recovery error: %s\n", err);
                return 1;
            }
        } else if (part_sz > 0) {
            struct stat pst;
            if (stat(pinned_parts[i].path, &pst) == 0 && (uint64_t)pst.st_size > part_sz) {
                fprintf(stderr, "pinned-%s error: image size (%lld B) exceeds partition size (%llu B)\n",
                        pinned_parts[i].part_base, (long long)pst.st_size, (unsigned long long)part_sz);
                return 1;
            }
        }
        char dst[PATH_MAX];
        snprintf(dst, sizeof(dst), "%s/%s.img", pinned_root, pinned_parts[i].part_base);
        if (pabld_atomic_import_padded_image(pinned_parts[i].path, dst, 0, err, sizeof(err)) != 0) {
            fprintf(stderr, "pinned-%s error: %s\n", pinned_parts[i].part_base, err);
            return 1;
        }
        printf("Imported pinned %s -> %s\n", pinned_parts[i].part_base, dst);
    }
    if (pinned_part_cnt > 0 && !custom_dirs) {
        pabld_write_pinned_meta("user_import", -1);
    }
    if (pinned_pabl) {
        char dst[PATH_MAX];
        snprintf(dst, sizeof(dst), "%s/pabl_fb.img", pinned_root);
        if (pabld_atomic_import_padded_image(pinned_pabl, dst, 0, err, sizeof(err)) != 0) {
            fprintf(stderr, "pinned-pabl-fb error: %s\n", err);
            return 1;
        }
        printf("Imported pinned pabl_fb -> %s\n", dst);
    }

    int imported_stock = 0;
    int imported_core = 0;
    for (size_t i = 0; i < stock_part_cnt; i++) {
        const char *pbase = stock_parts[i].part_base;
        if (pabld_check_clean_stock_candidate_at(pinned_root, target_slot, active_slot, pbase,
                                                 stock_parts[i].path, native_noavb, 1,
                                                 err, sizeof(err)) != 0) {
            fprintf(stderr, "stock-%s error: %s\n", pbase, err);
            return 1;
        }
        uint64_t part_sz = pabld_get_slot_partition_size_opt(pbase, target_slot);
        if (strcmp(pbase, "recovery") == 0) {
            if (pabld_validate_android_boot_img_file(stock_parts[i].path, part_sz,
                                                     err, sizeof(err)) != 0) {
                fprintf(stderr, "stock-recovery error: %s\n", err);
                return 1;
            }
        }
        char dst[PATH_MAX];
        snprintf(dst, sizeof(dst), "%s/%s/%s.img", stock_root, sname, pbase);
        if (pabld_atomic_import_padded_image(stock_parts[i].path, dst, part_sz,
                                             err, sizeof(err)) != 0) {
            fprintf(stderr, "stock-%s error: %s\n", pbase, err);
            return 1;
        }
        printf("Imported CLEAN stock %s -> %s%s\n",
               pbase, dst, (part_sz > 0) ? " (partition-sized)" : "");
        imported_stock = 1;
        if (pabld_is_abl_or_xbl_part(pbase)) {
            imported_core = 1;
        }
    }
    if (stock_init_boot) {
        if (!native_noavb && strncmp(stock_init_boot, "/dev/block/", 11) == 0) {
            fprintf(stderr, "stock-init-boot error: REFUSED dumping live %s (dirty init_boot breaks OTA diff)\n",
                    stock_init_boot);
            return 1;
        }
        uint64_t part_sz = pabld_get_slot_partition_size_opt("init_boot", target_slot);
        if (pabld_validate_android_boot_img_file(stock_init_boot, part_sz, err, sizeof(err)) != 0) {
            fprintf(stderr, "stock-init-boot error: %s\n", err);
            return 1;
        }
        char dst[PATH_MAX];
        snprintf(dst, sizeof(dst), "%s/%s/init_boot.img", stock_root, sname);
        if (pabld_atomic_import_padded_image(stock_init_boot, dst, part_sz, err, sizeof(err)) != 0) {
            fprintf(stderr, "stock-init-boot error: %s\n", err);
            return 1;
        }
        printf("Imported CLEAN stock init_boot -> %s%s\n",
               dst, (part_sz > 0) ? " (partition-sized)" : "");
        imported_stock = 1;
    }
    if (stock_boot) {
        char dst[PATH_MAX];
        snprintf(dst, sizeof(dst), "%s/%s/boot.img", stock_root, sname);
        if (pabld_atomic_import_padded_image(stock_boot, dst, 0, err, sizeof(err)) != 0) {
            fprintf(stderr, "stock-boot error: %s\n", err);
            return 1;
        }
        printf("Imported stock boot -> %s\n", dst);
        imported_stock = 1;
    }

    if (imported_core && !custom_dirs) {
        char clean_reason[128] = {0};
        char fp[256] = {0};
        pabld_get_build_fingerprint(fp, sizeof(fp));
        pabld_write_baseline_meta(target_slot, "CLEAN",
                                  native_noavb ? "native_noavb_confirmed" : "user_clean_import",
                                  fp);
        if (pabld_is_stock_baseline_clean(target_slot, clean_reason, sizeof(clean_reason))) {
            printf("Baseline status (%s): %s\n", sname, clean_reason);
        }
        pabld_clear_last_error();
    }
    if (!no_reload && !custom_dirs && (imported_stock || pinned_part_cnt > 0)) {
        (void)pabld_send_daemon_reload(NULL, 0);
    }
    if (!custom_dirs) {
        pabld_update_module_prop_description(NULL);
    }
    return 0;
}

int pabld_cmd_restore_init_boot(int argc, char **argv)
{
    int force = 0;
    int no_reload = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--force") == 0) {
            force = 1;
        } else if (strcmp(argv[i], "--no-reload") == 0) {
            no_reload = 1;
        } else {
            fprintf(stderr, "Usage: %s restore-init-boot [--force] [--no-reload]\n", argv[0]);
            return 1;
        }
    }

    pabld_ensure_dirs();
    int slot = pabld_detect_active_slot();
    if (slot < 0) {
        fprintf(stderr, "restore-init-boot: cannot detect active slot\n");
        return 1;
    }

    char sha_hex[65] = {0};
    char err[256] = {0};
    if (pabld_restore_init_boot_shadow(slot, force, sha_hex, sizeof(sha_hex),
                                       err, sizeof(err)) != 0) {
        fprintf(stderr, "restore-init-boot failed: %s\n", err);
        return 1;
    }

    if (!no_reload) {
        char reply[256] = {0};
        (void)pabld_send_daemon_reload(reply, sizeof(reply));
    }

    pabld_log_msg("INFO", "Restored stock init_boot%s to RO shadow baseline (sha256=%s)",
                  pabld_slot_suffix(slot), sha_hex);
    printf("OK: restored stock init_boot%s to RO shadow baseline (sha256=%s)\n",
           pabld_slot_suffix(slot), sha_hex);
    return 0;
}
