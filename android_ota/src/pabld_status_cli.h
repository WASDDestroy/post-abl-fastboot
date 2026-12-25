#ifndef PABL_PABLD_STATUS_CLI_H
#define PABL_PABLD_STATUS_CLI_H

#ifdef __cplusplus
extern "C" {
#endif

/* WebUI, configuration & diagnostic status CLI subcommands */
void pabld_emit_config_json_body(const char *cfg_path, int cfg_exists, int slot);

int pabld_cmd_config_set_url(const char *url);
int pabld_cmd_config_get(int argc, char **argv);
int pabld_cmd_config_set(int argc, char **argv);
int pabld_cmd_webui_init(int argc, char **argv);
int pabld_cmd_list_dir(int argc, char **argv);
int pabld_cmd_status(void);

#ifdef __cplusplus
}
#endif

#endif /* PABL_PABLD_STATUS_CLI_H */
