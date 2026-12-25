#ifndef PABL_PABLD_UTIL_H
#define PABL_PABLD_UTIL_H

#include "common.h"

#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Logging */
void pabld_log_kmsg_only(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void pabld_log_msg(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* Time */
int64_t pabld_monotonic_now_ms(void);

/* Directory & atomic KV helpers */
int  pabld_mkdir_p(const char *path, mode_t mode);
void pabld_ensure_dirs(void);
void pabld_cleanup_dir_files(const char *dir_path);
int  pabld_write_kv_meta(const char *path, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
int  pabld_read_trimmed_line_file(const char *path, char *out, size_t out_sz);

/* String, JSON, hex, Base64, path & stdin helpers */
char *pabld_trim_ws(char *s);
void  pabld_fprint_json_escaped(FILE *fp, const char *s);
void  pabld_print_json_escaped(const char *s);
int   pabld_hex_nibble(unsigned char c);
int   pabld_parse_hex64_to_bytes(const char *hex, uint8_t out[32]);
int   pabld_parse_hex_sha256(const char *hex, uint8_t out[32]);
int   pabld_decode_b64_to_buf(const char *in, uint8_t *out, size_t out_cap, size_t *out_len);
int   pabld_read_stdin_capped(char **out_buf, size_t *out_len, size_t max_bytes);
int   pabld_has_file_ext(const char *name, const char *ext);
void  pabld_strip_trailing_slashes(char *p);
int   pabld_is_dir_path(const char *p);
int   pabld_path_matches_prefix(const char *path, const char *prefix, const char **out_suffix);

/* Slot, SELinux context & Android property/bootconfig helpers */
const char *pabld_slot_suffix(int slot);
const char *pabld_slot_name(int slot);
const char *pabld_default_ctx_for_part(const char *part_base);
int         pabld_is_abl_or_xbl_part(const char *part_base);

void pabld_read_android_prop_or_fallback(const char *prop_name, char *out, size_t out_sz);
int  pabld_parse_proc_kv_token(const char *buf, const char *key_bc, const char *key_cmd,
                               char *out, size_t out_sz);
int  pabld_detect_active_slot(void);
void pabld_get_build_fingerprint(char *out, size_t out_sz);
void pabld_detect_running_pabl_version(uint32_t *out_code, char *out_name, size_t name_sz);
int  pabld_parse_preinit_fstab_mountinfo(const char *mountinfo_txt,
                                         int *out_fstab_qcom_mounted,
                                         int *out_fstab_default_mounted,
                                         unsigned int *out_loop_minor,
                                         int *out_has_loop_minor);
int  pabld_cleanup_preinit_fstab_mounts(void);
void pabld_read_module_prop_meta(char *out_ver, size_t ver_sz,
                                 uint32_t *out_ver_code,
                                 char *out_update_json, size_t uj_sz);

/* File/block I/O & SHA-256 sidecars */
int pabld_get_fd_byte_size(int fd, uint64_t *out_sz);
int pabld_copy_fd_region(int src_fd, uint64_t src_off, int dst_fd, uint64_t dst_off, uint64_t len);
int pabld_write_zeros_fd(int fd, uint64_t offset, uint64_t len);
int pabld_verify_zeros_fd(int fd, uint64_t offset, uint64_t len);

int pabld_write_sha256_sidecar(const char *file_path, const uint8_t hash[32]);
int pabld_verify_optional_sha256_sidecar(const char *file_path, uint8_t out_hash[32],
                                         char *err, size_t err_sz);
int pabld_read_cached_sha256_fast(const char *file_path, uint8_t out_hash[32],
                                  char *err, size_t err_sz);
int pabld_hash_path_sha256(const char *path, uint8_t out_sha[32], char *err, size_t err_sz);

/* Partition, LUN4 & block device RW/RO helpers */
int      pabld_resolve_platform_byname_dir(char *out_dir, size_t out_sz);
int      pabld_resolve_real_part_dev(const char *part_name, char *out_dev, size_t out_sz);
void     pabld_resolve_part_selinux_ctx(const char *part_base, int slot, char *out_ctx, size_t out_sz);
int      pabld_part_exists_on_device(const char *part_base, int active_slot);
uint64_t pabld_get_slot_partition_size_opt(const char *part_base, int slot);
int      pabl_extract_sd_parent_name(const char *part_base, char *out_disk, size_t out_sz);
int      pabld_resolve_parent_disk_from_part(const char *part_dev, char *out_disk, size_t out_sz);
int      pabld_resolve_lun4_whole_disk(char *out_dev, size_t out_sz, uint64_t *out_disk_sz,
                                       char *err, size_t err_sz);

void pabld_acquire_wakelock(int acquire);
void pabld_prepare_block_rw(const char *part_dev, int *out_had_fro, int *out_old_fro, int *out_old_blkro);
void pabld_restore_block_ro(const char *part_dev, int had_fro, int old_fro, int old_blkro);

int pabld_atomic_import_padded_image(const char *src_path, const char *dst_path,
                                     uint64_t pad_to_size, char *err, size_t err_sz);
int pabld_atomic_backup_partition(const char *part_dev, const char *dst_path,
                                  char *err, size_t err_sz);
int pabld_write_file_to_block_verified(const char *src_path, const char *part_dev,
                                       const uint8_t expected_sha[32],
                                       char *err, size_t err_sz);
int pabld_validate_android_boot_img_file(const char *path, uint64_t max_sz,
                                         char *err, size_t err_sz);

/* Unix domain socket client helpers */
int pabld_connect_unix_sock_with_timeout(const char *sock_path, int timeout_sec);
int pabld_send_daemon_reload(char *reply_buf, size_t reply_sz);

#ifdef __cplusplus
}
#endif

#endif /* PABL_PABLD_UTIL_H */
