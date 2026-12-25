#ifndef PABL_PABLD_MISC_OPS_H
#define PABL_PABLD_MISC_OPS_H

#ifndef PABL_HOST_BUILD
#define PABL_HOST_BUILD 1
#endif

#include "common.h"
#include <Library/NoAvbStockVbhRecord.h>

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Misc partition wrappers (0x1000 config/oneshot, 0x2000 update hint, 0x2100 RTC anchor, 0x3000 AVB2 VBH store) */
int pabld_resolve_misc_target(const char *override_path, char *out_path, size_t out_sz);
int pabld_read_misc_update_hint_path(const char *misc_override, pabl_update_hint_t *out_hint,
                                     int *out_state, char *err, size_t err_sz);
int pabld_write_misc_update_hint_path(const char *misc_override, const pabl_update_hint_t *hint,
                                      char *err, size_t err_sz);
int pabld_clear_misc_update_hint_path(const char *misc_override, char *err, size_t err_sz);

int pabld_read_misc_cfg_path(const char *misc_override, pabl_misc_cfg_t *out_cfg,
                             int *out_state, char *err, size_t err_sz);
int pabld_arm_misc_oneshot_pabl_path(const char *misc_override, pabl_misc_cfg_t *out_cfg,
                                     char *err, size_t err_sz);

int pabld_read_misc_rtc_anchor_path(const char *misc_override, pabl_rtc_anchor_t *out_anchor,
                                    int *out_state, char *err, size_t err_sz);
int pabld_write_misc_rtc_anchor_path(const char *misc_override, const pabl_rtc_anchor_t *anchor,
                                     char *err, size_t err_sz);
int pabld_sync_misc_rtc_anchor(const char *misc_override, int force_write, int quiet_kmsg);

int pabld_read_misc_vbh_store_path(const char *misc_override, PABL_NO_AVB_VBH_STORE *out_store,
                                   int *out_state, char *err, size_t err_sz);
int pabld_write_misc_vbh_store_path(const char *misc_override, const PABL_NO_AVB_VBH_STORE *store,
                                    char *err, size_t err_sz);
int pabld_clear_misc_vbh_slot_path(const char *misc_override, int slot_to_clear);

/* PABL-FB slot probing & pinned pabl_fb.img helpers */
int pabld_probe_slot_has_pabl(const char *override_path, const char *slot_sfx,
                              int *out_has_trailing, uint64_t *out_trailing_sz);
int pabld_read_pinned_pabl_hex(char out_hex[65]);
int pabld_update_pinned_pabl_fb(const char *pinned_dir, const uint8_t *buf, size_t len,
                                uint8_t out_sha[32], char *err, size_t err_sz);

/* Update hint JSON emitter (shared with webui-init) */
int pabld_emit_update_hint_json_body(const char *misc_override, int slot);

/* CLI subcommands */
int pabld_cmd_stage_b64(int argc, char **argv);
int pabld_cmd_flash_pabl(int argc, char **argv);
int pabld_cmd_fetch_url(int argc, char **argv);
int pabld_cmd_update_hint_get(int argc, char **argv);
int pabld_cmd_update_hint_set(int argc, char **argv);
int pabld_cmd_update_hint_dismiss(int argc, char **argv);
int pabld_cmd_update_hint_clear(int argc, char **argv);
int pabld_cmd_sync_rtc_anchor(int argc, char **argv);
int pabld_cmd_reboot_pabl(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* PABL_PABLD_MISC_OPS_H */
