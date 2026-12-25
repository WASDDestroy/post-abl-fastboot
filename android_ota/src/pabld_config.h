#ifndef PABL_PABLD_CONFIG_H
#define PABL_PABLD_CONFIG_H

#include "common.h"
#include "event_bus.h"
#include "plugin_mgr.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_PINNED_PARTS 16

typedef struct {
    char part_base[32]; /* e.g. "abl", "xbl" */
    char selinux_ctx[96];
} pinned_part_cfg_t;

typedef struct {
    pinned_part_cfg_t   pinned[MAX_PINNED_PARTS];
    size_t              pinned_count;
    int                 check_oem_pubkey;
    int                 use_pinned_pabl_fb;
    int                 ksud_patch_ota;
    int                 ksud_restore_init_boot;
    char                ksud_kmi[64];
    char                update_manifest_url[512];
    char                device_id[64];
    char                gpt_holes_spec[512];
    pabl_gpt_hole_def_t gpt_holes[PABL_MAX_GPT_HOLES];
    size_t              gpt_hole_count;
    int                 gpt_holes_config_error;
    char                gpt_holes_config_err[160];
    char                detected_device[64];
    char                device_model[64];
    char                effective_device_key[64];
} pabld_config_t;

typedef struct {
    char     name[256];
    int      is_dir;
    uint64_t size;
    int64_t  mtime;
} pabld_list_dir_ent_t;

/* Global configuration & plugin paths accessors */
pabld_config_t            *pabld_cfg(void);
const pabl_plugin_paths_t *pabld_plugin_paths(void);
void                       pabld_ensure_plugin_paths_init(const char *argv0_opt);
void                       pabld_reset_plugin_paths_for_test(void);

void pabld_build_plugin_exec_ctx(pabl_plugin_exec_ctx_t *ctx,
                                 pabl_event_id_t ev,
                                 int active_slot,
                                 int target_slot,
                                 int budget_ms);

/* Config validation & KV persistence */
int  pabld_is_valid_pinned_part_name(const char *name, char *err, size_t err_sz);
int  pabld_parse_pinned_partitions_csv(const char *spec, char out_names[MAX_PINNED_PARTS][32],
                                       size_t *out_count, char *err, size_t err_sz);
int  pabld_validate_manifest_url(const char *url, char *err, size_t err_sz);
void pabld_set_default_config_values(void);
void pabld_resolve_device_and_holes_profile(void);
void pabld_load_config_from_path(const char *cfg_path);
void pabld_load_config(void);
void pabld_reload_policy_fields_from_config_path(const char *cfg_path);
void pabld_reload_policy_fields_from_config(void);
int  pabld_update_config_kv_batch(const char *cfg_path, const char **keys, const char **vals,
                                  size_t count, char *err, size_t err_sz);

/* KSUD path & KMI helpers */
int pabld_resolve_ksud_path(char *out, size_t out_sz);
int pabld_is_valid_kmi_str(const char *s);
int pabld_parse_kmi_from_uname_release(const char *release, char *out_kmi, size_t out_sz);
int pabld_detect_ksud_kmi(const char *ksud_path, char *out_kmi, size_t out_sz,
                          char *err, size_t err_sz);

/* Directory entry comparator */
int pabld_cmp_list_dir_ent(const void *pa, const void *pb);

#ifdef __cplusplus
}
#endif

#endif /* PABL_PABLD_CONFIG_H */
