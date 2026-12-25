#ifndef PABL_PABLD_PLUGIN_CLI_H
#define PABL_PABLD_PLUGIN_CLI_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* JSON plugin array serializer (shared by `plugins list --json` and `config-get --json`) */
void pabld_emit_plugins_json_array(void);

/* Slot & block target resolution (exposed for unit tests) */
int pabld_resolve_slot_arg_ex(const char *spec, int *out_slot, int *out_active_slot);
int pabld_resolve_block_target(const char *part,
                               const char *slot_spec,
                               const char *dev_override,
                               int allow_active_write,
                               int is_write,
                               char *out_dev,
                               size_t out_sz,
                               char *err,
                               size_t err_sz);

/* Plugin management, Control-FD hook helpers & slot-guarded block subcommands */
int pabld_cmd_plugins(int argc, char **argv);
int pabld_cmd_notify(int argc, char **argv);
int pabld_cmd_report(int argc, char **argv);
int pabld_cmd_heartbeat(int argc, char **argv);
int pabld_cmd_shadow_add(int argc, char **argv);
int pabld_cmd_plugin_meta(int argc, char **argv);
int pabld_cmd_block_backup(int argc, char **argv);
int pabld_cmd_block_write(int argc, char **argv);
int pabld_cmd_block_exec_rw(int argc, char **argv);

#ifdef __cplusplus
}
#endif

#endif /* PABL_PABLD_PLUGIN_CLI_H */
