#define _GNU_SOURCE
#include "pabld_util.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
#include <sys/types.h>
#include <sys/un.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

void pabld_log_kmsg_only(const char *fmt, ...)
{
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    char out[520];
    if (msg[0] != '<') {
        snprintf(out, sizeof(out), "<3>%s", msg);
    } else {
        snprintf(out, sizeof(out), "%s", msg);
    }

    int kfd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (kfd >= 0) {
        (void)write(kfd, out, strlen(out));
        close(kfd);
    }
}

void pabld_log_msg(const char *level, const char *fmt, ...)
{
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_now);

    fprintf(stderr, "[%s] [%s] %s\n", ts, level, msg);

    int lfd = open(PABL_LOG_FILE, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (lfd >= 0) {
        dprintf(lfd, "[%s] [%s] %s\n", ts, level, msg);
        close(lfd);
    }

    if (strcmp(level, "ERROR") == 0 || strcmp(level, "WARN") == 0) {
        int kfd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
        if (kfd >= 0) {
            dprintf(kfd, "pabld[%s]: %s\n", level, msg);
            close(kfd);
        }
    }
}

int64_t pabld_monotonic_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

int pabld_mkdir_p(const char *path, mode_t mode)
{
    if (!path) return -1;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return -1;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';

    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
                return -1;
            }
            *p = '/';
        }
    }
    if (mkdir(tmp, mode) != 0 && errno != EEXIST) {
        return -1;
    }
    return 0;
}

void pabld_ensure_dirs(void)
{
    pabld_mkdir_p(PABL_RUN_DIR, 0700);
    (void)chmod(PABL_RUN_DIR, 0700);
    pabld_mkdir_p(PABL_PLUGIN_STATE_DIR, 0700);
    pabld_mkdir_p(PABL_DATA_DIR, 0700);
    pabld_mkdir_p(PABL_PINNED_DIR, 0700);
    pabld_mkdir_p(PABL_STOCK_DIR "/slot_a", 0700);
    pabld_mkdir_p(PABL_STOCK_DIR "/slot_b", 0700);
    pabld_mkdir_p(PABL_WORK_DIR, 0700);
    pabld_mkdir_p(PABL_LOGS_DIR, 0700);
    pabld_mkdir_p(PABL_PLUGIN_LOGS_DIR, 0700);
    pabld_mkdir_p(PABL_USER_PLUGINS_DIR, 0700);
    pabld_mkdir_p(PABL_PLUGIN_OVERRIDES_DIR, 0700);
    pabld_mkdir_p(PABL_PLUGIN_DATA_DIR, 0700);
}

void pabld_cleanup_dir_files(const char *dir_path)
{
    if (!dir_path) return;
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
        unlink(full);
    }
    closedir(d);
}

int pabld_write_kv_meta(const char *path, const char *fmt, ...)
{
    if (!path || !path[0]) return -1;
    char tmp[PATH_MAX];
    int tn = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return -1;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    va_list ap;
    va_start(ap, fmt);
    vdprintf(fd, fmt, ap);
    va_end(ap);
    fsync(fd);
    close(fd);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int pabld_read_trimmed_line_file(const char *path, char *out, size_t out_sz)
{
    if (!path || !out || out_sz == 0) return -1;
    out[0] = '\0';
    FILE *fp = fopen(path, "r");
    if (!fp) return -1;
    char buf[512];
    if (!fgets(buf, sizeof(buf), fp)) {
        fclose(fp);
        return -1;
    }
    fclose(fp);
    char *t = pabld_trim_ws(buf);
    if (*t == '\0') return -1;
    snprintf(out, out_sz, "%s", t);
    return 0;
}

char *pabld_trim_ws(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[--n] = '\0';
    }
    return s;
}

void pabld_fprint_json_escaped(FILE *fp, const char *s)
{
    if (!fp) return;
    fputc('"', fp);
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            if (*p == '"' || *p == '\\') {
                fputc('\\', fp);
                fputc((int)*p, fp);
            } else if (*p == '\n') {
                fputs("\\n", fp);
            } else if (*p == '\r') {
                fputs("\\r", fp);
            } else if (*p == '\t') {
                fputs("\\t", fp);
            } else if (*p < 0x20) {
                fprintf(fp, "\\u%04x", *p);
            } else {
                fputc((int)*p, fp);
            }
        }
    }
    fputc('"', fp);
}

void pabld_print_json_escaped(const char *s)
{
    pabld_fprint_json_escaped(stdout, s);
}

int pabld_hex_nibble(unsigned char c)
{
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

int pabld_parse_hex64_to_bytes(const char *hex, uint8_t out[32])
{
    if (!hex || !out) return -1;
    for (size_t i = 0; i < 32U; i++) {
        int hi = pabld_hex_nibble((unsigned char)hex[i * 2U]);
        int lo = pabld_hex_nibble((unsigned char)hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

int pabld_parse_hex_sha256(const char *hex, uint8_t out[32])
{
    if (!hex || !out || strlen(hex) != 64U) return -1;
    return pabld_parse_hex64_to_bytes(hex, out);
}

static int b64_val(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int pabld_decode_b64_to_buf(const char *in, uint8_t *out, size_t out_cap, size_t *out_len)
{
    if (!in || !out || !out_len) return -1;
    uint32_t acc = 0;
    int bits = 0;
    int pad = 0;
    size_t n = 0;

    for (const unsigned char *p = (const unsigned char *)in; *p; p++) {
        if (isspace(*p)) continue;
        if (*p == '=') {
            pad++;
            continue;
        }
        if (pad > 0) return -1;
        int v = b64_val(*p);
        if (v < 0) return -1;
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= out_cap) return -1;
            out[n++] = (uint8_t)((acc >> bits) & 0xFFU);
        }
    }
    if (pad > 2) return -1;
    *out_len = n;
    return 0;
}

int pabld_read_stdin_capped(char **out_buf, size_t *out_len, size_t max_bytes)
{
    if (!out_buf || !out_len) return -1;
    *out_buf = NULL;
    *out_len = 0;

    size_t cap = 65536U;
    size_t len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) return -1;

    for (;;) {
        if (len + 1U >= cap) {
            if (len >= max_bytes) {
                free(buf);
                errno = EFBIG;
                return -1;
            }
            size_t next_cap = cap * 2U;
            if (next_cap > max_bytes + 2U) next_cap = max_bytes + 2U;
            char *nb = (char *)realloc(buf, next_cap);
            if (!nb) {
                free(buf);
                return -1;
            }
            buf = nb;
            cap = next_cap;
        }
        size_t avail = cap - 1U - len;
        if (avail > (max_bytes + 1U - len)) {
            avail = max_bytes + 1U - len;
        }
        ssize_t n = read(STDIN_FILENO, buf + len, avail);
        if (n < 0) {
            if (errno == EINTR) continue;
            free(buf);
            return -1;
        }
        if (n == 0) break;
        len += (size_t)n;
        if (len > max_bytes) {
            free(buf);
            errno = EFBIG;
            return -1;
        }
    }
    buf[len] = '\0';
    *out_buf = buf;
    *out_len = len;
    return 0;
}

int pabld_has_file_ext(const char *name, const char *ext)
{
    if (!name || !ext || !ext[0]) return 0;
    size_t len = strlen(name);
    size_t elen = strlen(ext);
    return (len > elen && strcasecmp(name + len - elen, ext) == 0);
}

void pabld_strip_trailing_slashes(char *p)
{
    if (!p) return;
    size_t len = strlen(p);
    while (len > 1U && p[len - 1U] == '/') {
        p[--len] = '\0';
    }
}

int pabld_is_dir_path(const char *p)
{
    struct stat st;
    return (p && stat(p, &st) == 0 && S_ISDIR(st.st_mode));
}

int pabld_path_matches_prefix(const char *path, const char *prefix, const char **out_suffix)
{
    if (!path || !prefix) return 0;
    size_t plen = strlen(prefix);
    if (strncmp(path, prefix, plen) != 0) return 0;
    if (path[plen] == '\0') {
        if (out_suffix) *out_suffix = "";
        return 1;
    }
    if (path[plen] == '/') {
        if (out_suffix) *out_suffix = path + plen;
        return 1;
    }
    return 0;
}

const char *pabld_slot_suffix(int slot)
{
    return (slot == 0) ? "_a" : "_b";
}

const char *pabld_slot_name(int slot)
{
    return (slot == 0) ? "slot_a" : "slot_b";
}

const char *pabld_default_ctx_for_part(const char *part_base)
{
    if (!part_base) return SELINUX_CTX_VENDOR_AB_BLK;
    if (strcmp(part_base, "boot") == 0 ||
        strcmp(part_base, "init_boot") == 0 ||
        strcmp(part_base, "vendor_boot") == 0) {
        return SELINUX_CTX_BOOT_BLK;
    }
    if (strcmp(part_base, "recovery") == 0) {
        return SELINUX_CTX_RECOVERY_BLK;
    }
    if (strncmp(part_base, "xbl", 3) == 0) {
        return SELINUX_CTX_XBL_BLK;
    }
    return SELINUX_CTX_VENDOR_AB_BLK;
}

int pabld_is_abl_or_xbl_part(const char *part_base)
{
    return (part_base && (strcmp(part_base, "abl") == 0 || strcmp(part_base, "xbl") == 0));
}

void pabld_read_android_prop_or_fallback(const char *prop_name, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) return;
    out[0] = '\0';
    if (!prop_name || !prop_name[0]) return;
#ifdef __ANDROID__
    (void)__system_property_get(prop_name, out);
#else
    char cmd[160];
    snprintf(cmd, sizeof(cmd), "getprop %s 2>/dev/null", prop_name);
    FILE *fp = popen(cmd, "r");
    if (fp) {
        char buf[256] = {0};
        if (fgets(buf, sizeof(buf), fp)) {
            char *t = pabld_trim_ws(buf);
            if (*t) snprintf(out, out_sz, "%s", t);
        }
        pclose(fp);
    }
#endif
}

int pabld_parse_proc_kv_token(const char *buf, const char *key_bc, const char *key_cmd,
                              char *out, size_t out_sz)
{
    if (!buf || !out || out_sz == 0) return -1;
    const char *p = key_bc ? strstr(buf, key_bc) : NULL;
    if (p) {
        p += strlen(key_bc);
        while (*p && (*p == ' ' || *p == '=' || *p == '"')) p++;
        size_t i = 0;
        while (*p && *p != '"' && *p != '\n' && *p != '\r' && i + 1 < out_sz) {
            out[i++] = *p++;
        }
        out[i] = '\0';
        if (i > 0) return 0;
    }
    p = key_cmd ? strstr(buf, key_cmd) : NULL;
    if (p) {
        p += strlen(key_cmd);
        size_t i = 0;
        while (*p && !isspace((unsigned char)*p) && i + 1 < out_sz) {
            out[i++] = *p++;
        }
        out[i] = '\0';
        if (i > 0) return 0;
    }
    return -1;
}

int pabld_detect_active_slot(void)
{
    char pbuf[32] = {0};
    pabld_read_android_prop_or_fallback("ro.boot.slot_suffix", pbuf, sizeof(pbuf));
    if (pbuf[0]) {
        char *t = pabld_trim_ws(pbuf);
        if (strcmp(t, "_a") == 0 || strcmp(t, "a") == 0) return 0;
        if (strcmp(t, "_b") == 0 || strcmp(t, "b") == 0) return 1;
    }

    const char *proc_paths[] = { "/proc/bootconfig", "/proc/cmdline" };
    for (size_t i = 0; i < 2; i++) {
        int fd = open(proc_paths[i], O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            char buf[8192];
            ssize_t n = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (n > 0) {
                buf[n] = '\0';
                if (strstr(buf, "slot_suffix = \"_a\"") || strstr(buf, "androidboot.slot_suffix=_a")) return 0;
                if (strstr(buf, "slot_suffix = \"_b\"") || strstr(buf, "androidboot.slot_suffix=_b")) return 1;
            }
        }
    }
    return -1;
}

void pabld_get_build_fingerprint(char *out, size_t out_sz)
{
    char buf[256] = {0};
    pabld_read_android_prop_or_fallback("ro.build.fingerprint", buf, sizeof(buf));
    char *t = pabld_trim_ws(buf);
    snprintf(out, out_sz, "%s", *t ? t : "unknown");
}

static int active_boot_part_hosts_pabl_fast(int active_slot)
{
    if (active_slot < 0 || active_slot > 1) {
        return 1;
    }
    char boot_name[32];
    char boot_dev[PATH_MAX];
    snprintf(boot_name, sizeof(boot_name), "boot%s", pabld_slot_suffix(active_slot));
    if (pabld_resolve_real_part_dev(boot_name, boot_dev, sizeof(boot_dev)) != 0) {
        return 1;
    }
    int fd = open(boot_dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return 1;
    }

    pabl_trailing_boot_meta_t meta;
    if (pread(fd, &meta, sizeof(meta), (off_t)PABL_BOOT_META_OFFSET) == (ssize_t)sizeof(meta) &&
        meta.magic == PABL_TRAILING_BOOT_MAGIC &&
        meta.version == PABL_TRAILING_BOOT_VERSION &&
        meta.header_size == sizeof(pabl_trailing_boot_meta_t)) {
        uint32_t crc = pabl_crc32_update(0U, &meta, offsetof(pabl_trailing_boot_meta_t, meta_crc32));
        if (crc == meta.meta_crc32) {
            close(fd);
            return 1;
        }
    }

    /* Standalone PABL-FB front boot image (without trailing Android kernel):
     * check ANDROID! header + ARM64 BootShim/MZ-PE signature at first kernel page (0x1000). */
    uint8_t hdr[8192];
    ssize_t hn = pread(fd, hdr, sizeof(hdr), 0);
    close(fd);
    if (hn >= 0x1040 && memcmp(hdr, "ANDROID!", 8) == 0) {
        /* PABL-FB v4 boot image always has ramdisk_size == 0 at offset 12 and
         * UEFI FD / BootShim at page offset 0x1000 (unlike GKI kernel 'ARM\x64' with large kernel_size). */
        uint32_t ksz = 0, rsz = 0;
        memcpy(&ksz, hdr + 8, 4);
        memcpy(&rsz, hdr + 12, 4);
        if (rsz == 0U && ksz > 0U && ksz <= PABL_BOOT_RESERVED_SIZE) {
            return 1;
        }
    }
    return 0;
}

static int read_misc_boot_ver_stamp(int active_slot, uint32_t *out_code, char *out_name, size_t name_sz)
{
    const char *override_path = getenv("PABL_MISC_DEV_OVERRIDE");
    char misc_path[PATH_MAX];
    if (override_path && override_path[0]) {
        snprintf(misc_path, sizeof(misc_path), "%s", override_path);
    } else if (pabld_resolve_real_part_dev("misc", misc_path, sizeof(misc_path)) != 0) {
        return -1;
    }

    int fd = open(misc_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    pabl_boot_ver_stamp_t st;
    ssize_t n = pread(fd, &st, sizeof(st), (off_t)PABL_VER_MISC_OFFSET);
    close(fd);
    if (n != (ssize_t)sizeof(st)) {
        return -1;
    }
    if (st.magic != PABL_VER_MISC_MAGIC ||
        st.struct_version != PABL_VER_MISC_VERSION ||
        (st.flags & PABL_VER_FLAG_VALID) == 0U) {
        return -1;
    }
    uint32_t crc = pabl_crc32_update(0U, &st, offsetof(pabl_boot_ver_stamp_t, crc32));
    if (crc != st.crc32) {
        return -1;
    }
    if (active_slot >= 0 &&
        st.boot_slot != PABL_VER_SLOT_NONE &&
        (int)st.boot_slot != active_slot) {
        return -1;
    }
    if ((!override_path || !override_path[0]) &&
        !active_boot_part_hosts_pabl_fast(active_slot)) {
        return -1;
    }

    st.ver_name[sizeof(st.ver_name) - 1U] = '\0';
    for (size_t i = 0; i < sizeof(st.ver_name) && st.ver_name[i] != '\0'; i++) {
        unsigned char c = (unsigned char)st.ver_name[i];
        if (c < 0x20U || c > 0x7EU) {
            st.ver_name[i] = '\0';
            break;
        }
    }

    if (out_code) *out_code = st.ver_code;
    if (out_name && name_sz > 0) {
        snprintf(out_name, name_sz, "%s", st.ver_name[0] ? st.ver_name : "unknown");
    }
    return 0;
}

void pabld_detect_running_pabl_version(uint32_t *out_code, char *out_name, size_t name_sz)
{
    uint32_t code = 0;
    char code_buf[64] = {0};
    char name_buf[64] = {0};

    /* 1. Legacy fallback for pre-stealth PABL-FB firmware (<= v2.1.0 / #197) that
     * still exported androidboot.pabl_fb.ver_* via bootconfig/cmdline. */
    pabld_read_android_prop_or_fallback("ro.boot.pabl_fb.ver_code", code_buf, sizeof(code_buf));
    pabld_read_android_prop_or_fallback("ro.boot.pabl_fb.ver_name", name_buf, sizeof(name_buf));

    if (!code_buf[0] || !name_buf[0]) {
        const char *proc_paths[] = { "/proc/bootconfig", "/proc/cmdline" };
        for (size_t i = 0; i < 2; i++) {
            int fd = open(proc_paths[i], O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            char buf[8192];
            ssize_t n = read(fd, buf, sizeof(buf) - 1);
            close(fd);
            if (n <= 0) continue;
            buf[n] = '\0';
            if (!code_buf[0]) {
                (void)pabld_parse_proc_kv_token(buf, "androidboot.pabl_fb.ver_code",
                                                "androidboot.pabl_fb.ver_code=",
                                                code_buf, sizeof(code_buf));
            }
            if (!name_buf[0]) {
                (void)pabld_parse_proc_kv_token(buf, "androidboot.pabl_fb.ver_name",
                                                "androidboot.pabl_fb.ver_name=",
                                                name_buf, sizeof(name_buf));
            }
        }
    }

    if (code_buf[0]) {
        char *endp = NULL;
        unsigned long v = strtoul(code_buf, &endp, 10);
        if (endp != code_buf) {
            code = (uint32_t)v;
        }
    }

    /* 2. Primary stealth path: read PABV boot version stamp at misc+0x2200. */
    if (code == 0U && !name_buf[0]) {
        int active_slot = pabld_detect_active_slot();
        uint32_t st_code = 0U;
        char st_name[64] = {0};
        if (read_misc_boot_ver_stamp(active_slot, &st_code, st_name, sizeof(st_name)) == 0) {
            code = st_code;
            snprintf(name_buf, sizeof(name_buf), "%s", st_name);
        }
    }

    if (out_code) *out_code = code;
    if (out_name && name_sz > 0) {
        snprintf(out_name, name_sz, "%s", name_buf[0] ? name_buf : "unknown");
    }
}

int pabld_parse_preinit_fstab_mountinfo(const char *mountinfo_txt,
                                        int *out_fstab_qcom_mounted,
                                        int *out_fstab_default_mounted,
                                        unsigned int *out_loop_minor,
                                        int *out_has_loop_minor)
{
    if (out_fstab_qcom_mounted) *out_fstab_qcom_mounted = 0;
    if (out_fstab_default_mounted) *out_fstab_default_mounted = 0;
    if (out_loop_minor) *out_loop_minor = 0U;
    if (out_has_loop_minor) *out_has_loop_minor = 0;
    if (!mountinfo_txt) return -1;

    int found = 0;
    const char *p = mountinfo_txt;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len > 0 && len < 2048) {
            char line[2048];
            memcpy(line, p, len);
            line[len] = '\0';

            unsigned int mnt_id = 0, parent_id = 0, maj = 0, min = 0;
            char root[256] = {0};
            char target[256] = {0};
            int consumed = 0;
            if (sscanf(line, "%u %u %u:%u %255s %255s %n",
                       &mnt_id, &parent_id, &maj, &min, root, target, &consumed) >= 6) {
                int is_qcom = (strcmp(target, "/vendor/etc/fstab.qcom") == 0);
                int is_def = (strcmp(target, "/vendor/etc/fstab.default") == 0);
                if (is_qcom || is_def) {
                    const char *sep = strstr(line + consumed, " - ");
                    char fstype[64] = {0};
                    char src[256] = {0};
                    if (sep) {
                        (void)sscanf(sep + 3, "%63s %255s", fstype, src);
                    }
                    int is_preinit_loop = (maj == 7U);
                    int is_preinit_tmpfs = (strcmp(fstype, "tmpfs") == 0 &&
                                            (strcmp(root, "/fstab.raw") == 0 ||
                                             strncmp(src, "tmpfs", 5) == 0));
                    if (is_preinit_loop || is_preinit_tmpfs) {
                        if (is_qcom && out_fstab_qcom_mounted) *out_fstab_qcom_mounted = 1;
                        if (is_def && out_fstab_default_mounted) *out_fstab_default_mounted = 1;
                        if (is_preinit_loop) {
                            if (out_loop_minor) *out_loop_minor = min;
                            if (out_has_loop_minor) *out_has_loop_minor = 1;
                        }
                        found++;
                    }
                }
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return found;
}

static int resolve_loop_nr_from_minor(unsigned int minor)
{
    char sys_link[128];
    char target[256];
    snprintf(sys_link, sizeof(sys_link), "/sys/dev/block/7:%u", minor);
    ssize_t rn = readlink(sys_link, target, sizeof(target) - 1);
    if (rn > 0) {
        target[rn] = '\0';
        const char *base = strrchr(target, '/');
        base = base ? (base + 1) : target;
        if (strncmp(base, "loop", 4) == 0 && isdigit((unsigned char)base[4])) {
            return atoi(base + 4);
        }
    }
    return -1;
}

int pabld_cleanup_preinit_fstab_mounts(void)
{
    FILE *fp = fopen("/proc/self/mountinfo", "r");
    if (!fp) {
        return 0;
    }
    size_t cap = 65536;
    char *buf = (char *)malloc(cap);
    if (!buf) {
        fclose(fp);
        return -1;
    }
    size_t total = 0;
    while (!feof(fp)) {
        if (total + 4096 >= cap) {
            size_t ncap = cap * 2;
            if (ncap > (2U * 1024U * 1024U)) break;
            char *nb = (char *)realloc(buf, ncap);
            if (!nb) break;
            buf = nb;
            cap = ncap;
        }
        size_t n = fread(buf + total, 1, 4096, fp);
        if (n == 0) break;
        total += n;
    }
    fclose(fp);
    buf[total] = '\0';

    int qcom_mounted = 0;
    int def_mounted = 0;
    unsigned int loop_min = 0U;
    int has_loop_min = 0;
    int found = pabld_parse_preinit_fstab_mountinfo(buf, &qcom_mounted, &def_mounted,
                                                    &loop_min, &has_loop_min);
    free(buf);
    if (found <= 0) {
        return 0;
    }

    int loop_nr = has_loop_min ? resolve_loop_nr_from_minor(loop_min) : -1;
    int detached_qcom = 0;
    int detached_def = 0;

    if (qcom_mounted) {
        for (int i = 0; i < 4; i++) {
            if (umount2("/vendor/etc/fstab.qcom", MNT_DETACH) == 0) {
                detached_qcom = 1;
            } else {
                break;
            }
        }
    }
    if (def_mounted) {
        for (int i = 0; i < 4; i++) {
            if (umount2("/vendor/etc/fstab.default", MNT_DETACH) == 0) {
                detached_def = 1;
            } else {
                break;
            }
        }
    }

    /* Release preinit's dedicated loop29 node once LO_FLAGS_AUTOCLEAR drops its backing file. */
    if (loop_nr == 29) {
        char bf_path[128];
        snprintf(bf_path, sizeof(bf_path), "/sys/block/loop%d/loop/backing_file", loop_nr);
        char bf_buf[128] = {0};
        (void)pabld_read_trimmed_line_file(bf_path, bf_buf, sizeof(bf_buf));
        if (bf_buf[0] != '\0' && strstr(bf_buf, "fstab.erofs") != NULL) {
            char ldev[64];
            snprintf(ldev, sizeof(ldev), "/dev/block/loop%d", loop_nr);
            int lfd = open(ldev, O_RDONLY | O_CLOEXEC);
            if (lfd >= 0) {
                (void)ioctl(lfd, LOOP_CLR_FD, 0);
                close(lfd);
            }
            bf_buf[0] = '\0';
            (void)pabld_read_trimmed_line_file(bf_path, bf_buf, sizeof(bf_buf));
        }
        if (bf_buf[0] == '\0') {
            int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
            if (ctl >= 0) {
                (void)ioctl(ctl, LOOP_CTL_REMOVE, loop_nr);
                close(ctl);
            }
        }
    }

    if (detached_qcom || detached_def) {
        pabld_log_msg("INFO",
                      "detached preinit fstab bind-mount(s) (qcom=%d default=%d loop=%d)",
                      detached_qcom, detached_def, loop_nr);
    }
    return 0;
}

void pabld_read_module_prop_meta(char *out_ver, size_t ver_sz,
                                 uint32_t *out_ver_code,
                                 char *out_update_json, size_t uj_sz)
{
    if (out_ver && ver_sz > 0) snprintf(out_ver, ver_sz, "unknown");
    if (out_ver_code) *out_ver_code = 0;
    if (out_update_json && uj_sz > 0) out_update_json[0] = '\0';

    const char *prop_path = getenv("PABL_MODULE_PROP");
    if (!prop_path || !prop_path[0]) {
        prop_path = PABL_DEFAULT_MODULE_PROP;
    }
    FILE *fp = fopen(prop_path, "r");
    if (!fp) return;

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        char *s = pabld_trim_ws(line);
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = pabld_trim_ws(s);
        char *v = pabld_trim_ws(eq + 1);
        if (strcmp(k, "version") == 0 && out_ver && ver_sz > 0) {
            snprintf(out_ver, ver_sz, "%s", v);
        } else if (strcmp(k, "versionCode") == 0 && out_ver_code) {
            *out_ver_code = (uint32_t)strtoul(v, NULL, 10);
        } else if (strcmp(k, "updateJson") == 0 && out_update_json && uj_sz > 0) {
            snprintf(out_update_json, uj_sz, "%s", v);
        }
    }
    fclose(fp);
}

int pabld_get_fd_byte_size(int fd, uint64_t *out_sz)
{
    if (fd < 0 || !out_sz) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0) return -1;
    if (S_ISBLK(st.st_mode)) {
        uint64_t bsz = 0;
        if (ioctl(fd, BLKGETSIZE64, &bsz) == 0) {
            *out_sz = bsz;
            return 0;
        }
        return -1;
    }
    *out_sz = (uint64_t)st.st_size;
    return 0;
}

int pabld_copy_fd_region(int src_fd, uint64_t src_off, int dst_fd, uint64_t dst_off, uint64_t len)
{
    uint8_t buf[65536];
    uint64_t rem = len;
    uint64_t s = src_off;
    uint64_t d = dst_off;
    while (rem > 0) {
        size_t chunk = (rem > sizeof(buf)) ? sizeof(buf) : (size_t)rem;
        ssize_t n = pread(src_fd, buf, chunk, (off_t)s);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = ENODATA;
            return -1;
        }
        size_t wdone = 0;
        while (wdone < (size_t)n) {
            ssize_t w = pwrite(dst_fd, buf + wdone, (size_t)n - wdone, (off_t)(d + wdone));
            if (w < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            wdone += (size_t)w;
        }
        s += (uint64_t)n;
        d += (uint64_t)n;
        rem -= (uint64_t)n;
    }
    return 0;
}

int pabld_write_zeros_fd(int fd, uint64_t offset, uint64_t len)
{
    uint8_t zbuf[65536];
    memset(zbuf, 0, sizeof(zbuf));
    uint64_t rem = len;
    uint64_t off = offset;
    while (rem > 0) {
        size_t chunk = (rem > sizeof(zbuf)) ? sizeof(zbuf) : (size_t)rem;
        size_t wdone = 0;
        while (wdone < chunk) {
            ssize_t w = pwrite(fd, zbuf + wdone, chunk - wdone, (off_t)(off + wdone));
            if (w < 0) {
                if (errno == EINTR) continue;
                return -1;
            }
            wdone += (size_t)w;
        }
        off += (uint64_t)chunk;
        rem -= (uint64_t)chunk;
    }
    return 0;
}

int pabld_verify_zeros_fd(int fd, uint64_t offset, uint64_t len)
{
    uint8_t buf[65536];
    uint64_t rem = len;
    uint64_t off = offset;
    while (rem > 0) {
        size_t chunk = (rem > sizeof(buf)) ? sizeof(buf) : (size_t)rem;
        ssize_t n = pread(fd, buf, chunk, (off_t)off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) return -1;
        for (ssize_t i = 0; i < n; i++) {
            if (buf[i] != 0) return -1;
        }
        off += (uint64_t)n;
        rem -= (uint64_t)n;
    }
    return 0;
}

int pabld_write_sha256_sidecar(const char *file_path, const uint8_t hash[32])
{
    if (!file_path || !hash) return -1;
    char sidecar[PATH_MAX];
    char hex[65];
    pabl_sha256_hex(hash, hex);
    int sn = snprintf(sidecar, sizeof(sidecar), "%s.sha256", file_path);
    if (sn <= 0 || (size_t)sn >= sizeof(sidecar)) return -1;

    char tmp[PATH_MAX];
    int tn = snprintf(tmp, sizeof(tmp), "%s.tmp", sidecar);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return -1;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    dprintf(fd, "%s\n", hex);
    fsync(fd);
    close(fd);
    if (rename(tmp, sidecar) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

int pabld_verify_optional_sha256_sidecar(const char *file_path, uint8_t out_hash[32],
                                         char *err, size_t err_sz)
{
    int fd = open(file_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot open %s: %s", file_path, strerror(errno));
        return -1;
    }
    uint64_t fsz = 0;
    if (pabld_get_fd_byte_size(fd, &fsz) != 0 || pabl_sha256_fd(fd, 0, fsz, out_hash) != 0) {
        close(fd);
        if (err && err_sz) snprintf(err, err_sz, "failed hashing %s", file_path);
        return -1;
    }
    close(fd);

    char sidecar[PATH_MAX];
    snprintf(sidecar, sizeof(sidecar), "%s.sha256", file_path);
    FILE *fp = fopen(sidecar, "r");
    if (!fp) {
        return 0; /* sidecar optional if absent */
    }
    char exp_hex[128] = {0};
    if (!fgets(exp_hex, sizeof(exp_hex), fp)) {
        fclose(fp);
        if (err && err_sz) snprintf(err, err_sz, "empty sidecar %s", sidecar);
        return -1;
    }
    fclose(fp);
    char *t = pabld_trim_ws(exp_hex);
    char got_hex[65];
    pabl_sha256_hex(out_hash, got_hex);
    if (strncasecmp(t, got_hex, 64) != 0) {
        if (err && err_sz) {
            snprintf(err, err_sz, "sha256 mismatch for %s (got=%s exp=%.64s)",
                     file_path, got_hex, t);
        }
        return -1;
    }
    return 0;
}

int pabld_read_cached_sha256_fast(const char *file_path, uint8_t out_hash[32],
                                  char *err, size_t err_sz)
{
    struct stat fst;
    if (!file_path || stat(file_path, &fst) != 0 || !S_ISREG(fst.st_mode) || fst.st_size <= 0) {
        return pabld_verify_optional_sha256_sidecar(file_path, out_hash, err, err_sz);
    }

    char sidecar[PATH_MAX];
    int sn = snprintf(sidecar, sizeof(sidecar), "%s.sha256", file_path);
    if (sn > 0 && (size_t)sn < sizeof(sidecar)) {
        struct stat sst;
        if (stat(sidecar, &sst) == 0 && S_ISREG(sst.st_mode) &&
            (sst.st_mtim.tv_sec > fst.st_mtim.tv_sec ||
             (sst.st_mtim.tv_sec == fst.st_mtim.tv_sec &&
              sst.st_mtim.tv_nsec >= fst.st_mtim.tv_nsec))) {
            FILE *fp = fopen(sidecar, "r");
            if (fp) {
                char exp_hex[128] = {0};
                if (fgets(exp_hex, sizeof(exp_hex), fp)) {
                    char *t = pabld_trim_ws(exp_hex);
                    if (strlen(t) >= 64U &&
                        (t[64] == '\0' || isspace((unsigned char)t[64])) &&
                        pabld_parse_hex64_to_bytes(t, out_hash) == 0) {
                        fclose(fp);
                        return 0;
                    }
                }
                fclose(fp);
            }
        }
    }

    return pabld_verify_optional_sha256_sidecar(file_path, out_hash, err, err_sz);
}

int pabld_hash_path_sha256(const char *path, uint8_t out_sha[32], char *err, size_t err_sz)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot open %s: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz == 0 || pabl_sha256_fd(fd, 0, sz, out_sha) != 0) {
        close(fd);
        if (err && err_sz) snprintf(err, err_sz, "cannot hash %s", path);
        return -1;
    }
    close(fd);
    return 0;
}

int pabld_resolve_platform_byname_dir(char *out_dir, size_t out_sz)
{
    if (!out_dir || out_sz == 0) return -1;
    out_dir[0] = '\0';

    char resolved[PATH_MAX];
    if (realpath("/dev/block/bootdevice/by-name", resolved) != NULL) {
        struct stat st;
        if (stat(resolved, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(out_dir, out_sz, "%s", resolved);
            return 0;
        }
    }

    DIR *d = opendir("/dev/block/platform/soc");
    if (d) {
        char first_cand[PATH_MAX] = {0};
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            if (strstr(de->d_name, "ufshc") == NULL) continue;
            char cand[PATH_MAX];
            int n = snprintf(cand, sizeof(cand), "/dev/block/platform/soc/%s/by-name", de->d_name);
            if (n <= 0 || (size_t)n >= sizeof(cand)) continue;
            struct stat st;
            if (stat(cand, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            if (!first_cand[0]) {
                snprintf(first_cand, sizeof(first_cand), "%s", cand);
            }
            char probe[PATH_MAX];
            snprintf(probe, sizeof(probe), "%s/boot_a", cand);
            if (access(probe, F_OK) == 0) {
                snprintf(out_dir, out_sz, "%s", cand);
                closedir(d);
                return 0;
            }
            snprintf(probe, sizeof(probe), "%s/boot_b", cand);
            if (access(probe, F_OK) == 0) {
                snprintf(out_dir, out_sz, "%s", cand);
                closedir(d);
                return 0;
            }
        }
        closedir(d);
        if (first_cand[0]) {
            snprintf(out_dir, out_sz, "%s", first_cand);
            return 0;
        }
    }

    struct stat st_fb;
    if (stat(PABL_BYNAME_DIR_B, &st_fb) == 0 && S_ISDIR(st_fb.st_mode)) {
        snprintf(out_dir, out_sz, "%s", PABL_BYNAME_DIR_B);
        return 0;
    }
    return -1;
}

int pabld_resolve_real_part_dev(const char *part_name, char *out_dev, size_t out_sz)
{
    if (!part_name || !out_dev || out_sz == 0) return -1;
    char link_path[PATH_MAX];
    char resolved[PATH_MAX];
    snprintf(link_path, sizeof(link_path), "%s/%s", PABL_BYNAME_DIR_A, part_name);
    if (realpath(link_path, resolved) != NULL) {
        if (strlen(resolved) >= out_sz) return -1;
        snprintf(out_dev, out_sz, "%s", resolved);
        return 0;
    }
    char plat_byname[PATH_MAX];
    if (pabld_resolve_platform_byname_dir(plat_byname, sizeof(plat_byname)) == 0) {
        int n = snprintf(link_path, sizeof(link_path), "%s/%s", plat_byname, part_name);
        if (n > 0 && (size_t)n < sizeof(link_path) && realpath(link_path, resolved) != NULL) {
            if (strlen(resolved) >= out_sz) return -1;
            snprintf(out_dev, out_sz, "%s", resolved);
            return 0;
        }
    }
    return -1;
}

void pabld_resolve_part_selinux_ctx(const char *part_base, int slot, char *out_ctx, size_t out_sz)
{
    if (!out_ctx || out_sz == 0) return;
    snprintf(out_ctx, out_sz, "%s", pabld_default_ctx_for_part(part_base));
    if (slot != 0 && slot != 1) return;

    char part_slot[64], real_dev[PATH_MAX];
    snprintf(part_slot, sizeof(part_slot), "%s%s", part_base, pabld_slot_suffix(slot));
    if (pabld_resolve_real_part_dev(part_slot, real_dev, sizeof(real_dev)) != 0) {
        return;
    }
    char ctx[128] = {0};
    ssize_t n = lgetxattr(real_dev, "security.selinux", ctx, sizeof(ctx) - 1);
    if (n > 0) {
        ctx[n] = '\0';
        if (strncmp(ctx, "u:object_r:", 11) == 0) {
            snprintf(out_ctx, out_sz, "%s", ctx);
        }
    }
}

int pabld_part_exists_on_device(const char *part_base, int active_slot)
{
    if (!part_base || !part_base[0]) return 0;
    char part_slot[64], dev[PATH_MAX];
    if (active_slot == 0 || active_slot == 1) {
        snprintf(part_slot, sizeof(part_slot), "%s%s", part_base, pabld_slot_suffix(active_slot));
        return (pabld_resolve_real_part_dev(part_slot, dev, sizeof(dev)) == 0);
    }
    snprintf(part_slot, sizeof(part_slot), "%s_a", part_base);
    if (pabld_resolve_real_part_dev(part_slot, dev, sizeof(dev)) == 0) return 1;
    snprintf(part_slot, sizeof(part_slot), "%s_b", part_base);
    return (pabld_resolve_real_part_dev(part_slot, dev, sizeof(dev)) == 0);
}

uint64_t pabld_get_slot_partition_size_opt(const char *part_base, int slot)
{
    if (!part_base || !part_base[0] || (slot != 0 && slot != 1)) return 0;
    char part_slot[64], dev[PATH_MAX];
    snprintf(part_slot, sizeof(part_slot), "%s%s", part_base, pabld_slot_suffix(slot));
    if (pabld_resolve_real_part_dev(part_slot, dev, sizeof(dev)) != 0) return 0;
    int fd = open(dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0) sz = 0;
    close(fd);
    return sz;
}

int pabl_extract_sd_parent_name(const char *part_base, char *out_disk, size_t out_sz)
{
    if (!part_base || !out_disk || out_sz == 0) {
        return -1;
    }
    if (part_base[0] != 's' || part_base[1] != 'd') {
        return -1;
    }
    size_t i = 2;
    while (part_base[i] >= 'a' && part_base[i] <= 'z') {
        i++;
    }
    if (i <= 2 || part_base[i] == '\0') {
        return -1;
    }
    size_t disk_len = i;
    while (part_base[i] != '\0') {
        if (!isdigit((unsigned char)part_base[i])) {
            return -1;
        }
        i++;
    }
    if (disk_len >= out_sz) {
        return -1;
    }
    memcpy(out_disk, part_base, disk_len);
    out_disk[disk_len] = '\0';
    return 0;
}

int pabld_resolve_parent_disk_from_part(const char *part_dev, char *out_disk, size_t out_sz)
{
    if (!part_dev || !part_dev[0] || !out_disk || out_sz == 0) return -1;
    const char *part_base = strrchr(part_dev, '/');
    part_base = part_base ? (part_base + 1) : part_dev;
    if (!part_base[0]) return -1;

    char sys_part[PATH_MAX + 64];
    char real_sys[PATH_MAX];
    snprintf(sys_part, sizeof(sys_part), "/sys/class/block/%s", part_base);
    if (realpath(sys_part, real_sys) != NULL) {
        char part_marker[PATH_MAX + 32];
        snprintf(part_marker, sizeof(part_marker), "%s/partition", real_sys);
        if (access(part_marker, F_OK) == 0) {
            char *slash = strrchr(real_sys, '/');
            if (slash && slash != real_sys) {
                *slash = '\0';
                char parent_part_marker[PATH_MAX + 32];
                char parent_dev_marker[PATH_MAX + 32];
                snprintf(parent_part_marker, sizeof(parent_part_marker), "%s/partition", real_sys);
                snprintf(parent_dev_marker, sizeof(parent_dev_marker), "%s/dev", real_sys);
                if (access(parent_part_marker, F_OK) != 0 && access(parent_dev_marker, R_OK) == 0) {
                    const char *disk_name = strrchr(real_sys, '/');
                    disk_name = disk_name ? (disk_name + 1) : real_sys;
                    int valid_name = (disk_name[0] != '\0');
                    for (size_t i = 0; disk_name[i] != '\0'; i++) {
                        unsigned char c = (unsigned char)disk_name[i];
                        if (!isalnum(c) && c != '_' && c != '-') {
                            valid_name = 0;
                            break;
                        }
                    }
                    if (valid_name) {
                        char cand[PATH_MAX + 32];
                        int n = snprintf(cand, sizeof(cand), "/dev/block/%s", disk_name);
                        if (n > 0 && (size_t)n < sizeof(cand) && (size_t)n < out_sz) {
                            struct stat st;
                            if (stat(cand, &st) == 0 && S_ISBLK(st.st_mode)) {
                                snprintf(out_disk, out_sz, "%s", cand);
                                return 0;
                            }
                        }
                    }
                }
            }
        }
    }

    char disk_name[64];
    if (pabl_extract_sd_parent_name(part_base, disk_name, sizeof(disk_name)) == 0) {
        char cand[PATH_MAX];
        int n = snprintf(cand, sizeof(cand), "/dev/block/%s", disk_name);
        if (n > 0 && (size_t)n < sizeof(cand) && (size_t)n < out_sz) {
            struct stat st;
            if (stat(cand, &st) == 0 && S_ISBLK(st.st_mode)) {
                snprintf(out_disk, out_sz, "%s", cand);
                return 0;
            }
        }
    }
    return -1;
}

int pabld_resolve_lun4_whole_disk(char *out_dev, size_t out_sz, uint64_t *out_disk_sz,
                                  char *err, size_t err_sz)
{
    static const char *const anchors[] = { "vbmeta_b", "boot_a", "boot_b", "abl_a", "abl_b" };
    const size_t num_anchors = sizeof(anchors) / sizeof(anchors[0]);

    char resolved_disk[PATH_MAX] = {0};
    size_t matched = 0;

    for (int attempt = 0; attempt < 20; attempt++) {
        resolved_disk[0] = '\0';
        matched = 0;
        for (size_t i = 0; i < num_anchors; i++) {
            char part_dev[PATH_MAX];
            if (pabld_resolve_real_part_dev(anchors[i], part_dev, sizeof(part_dev)) != 0) {
                continue;
            }
            char parent_disk[PATH_MAX];
            if (pabld_resolve_parent_disk_from_part(part_dev, parent_disk, sizeof(parent_disk)) != 0) {
                if (err && err_sz > 0) {
                    snprintf(err, err_sz, "cannot resolve parent whole-disk for %s (%s)",
                             anchors[i], part_dev);
                }
                return -1;
            }
            if (resolved_disk[0] == '\0') {
                snprintf(resolved_disk, sizeof(resolved_disk), "%s", parent_disk);
            } else if (strcmp(resolved_disk, parent_disk) != 0) {
                if (err && err_sz > 0) {
                    snprintf(err, err_sz,
                             "LUN4 anchor mismatch: %s -> %s vs prior %s",
                             anchors[i], parent_disk, resolved_disk);
                }
                return -1;
            }
            matched++;
        }
        if (matched >= 2) {
            break;
        }
        if (attempt < 19) {
            usleep(100000);
        }
    }

    if (matched < 2 || resolved_disk[0] == '\0') {
        if (err && err_sz > 0) {
            snprintf(err, err_sz,
                     "failed to resolve LUN4 whole-disk from anchor partitions (matched=%zu)",
                     matched);
        }
        return -1;
    }

    int fd = open(resolved_disk, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz > 0) {
            snprintf(err, err_sz, "open %s failed: %s", resolved_disk, strerror(errno));
        }
        return -1;
    }
    uint64_t disk_sz = 0;
    if (pabld_get_fd_byte_size(fd, &disk_sz) != 0 || disk_sz < 6ULL * PABL_SECTOR_SIZE) {
        close(fd);
        if (err && err_sz > 0) {
            snprintf(err, err_sz, "cannot query size of %s", resolved_disk);
        }
        return -1;
    }
    close(fd);

    snprintf(out_dev, out_sz, "%s", resolved_disk);
    if (out_disk_sz) *out_disk_sz = disk_sz;
    return 0;
}

void pabld_acquire_wakelock(int acquire)
{
    int fd = open(acquire ? "/sys/power/wake_lock" : "/sys/power/wake_unlock", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        const char *name = "pabl_ota_migrate";
        (void)write(fd, name, strlen(name));
        close(fd);
    }
}

static int toggle_force_ro_if_exists(const char *part_dev, int new_val, int *had_sysfs, int *old_val)
{
    *had_sysfs = 0;
    *old_val = 0;
    const char *base = strrchr(part_dev, '/');
    if (!base) return 0;
    base++;

    char sys_part[PATH_MAX];
    snprintf(sys_part, sizeof(sys_part), "/sys/class/block/%s", base);
    char real_sys[PATH_MAX];
    if (!realpath(sys_part, real_sys)) return 0;

    char fro_path[PATH_MAX];
    snprintf(fro_path, sizeof(fro_path), "%s/force_ro", real_sys);
    if (access(fro_path, F_OK) != 0) {
        char *slash = strrchr(real_sys, '/');
        if (!slash) return 0;
        *slash = '\0';
        snprintf(fro_path, sizeof(fro_path), "%s/force_ro", real_sys);
        if (access(fro_path, F_OK) != 0) return 0;
    }

    int fd = open(fro_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    char cur[8] = {0};
    ssize_t n = read(fd, cur, sizeof(cur) - 1);
    if (n > 0) {
        *had_sysfs = 1;
        *old_val = atoi(cur);
        if (*old_val != new_val) {
            lseek(fd, 0, SEEK_SET);
            dprintf(fd, "%d\n", new_val);
        }
    }
    close(fd);
    return 0;
}

void pabld_prepare_block_rw(const char *part_dev, int *out_had_fro, int *out_old_fro, int *out_old_blkro)
{
    *out_had_fro = 0;
    *out_old_fro = 0;
    *out_old_blkro = 0;
    (void)toggle_force_ro_if_exists(part_dev, 0, out_had_fro, out_old_fro);

    int rfd = open(part_dev, O_RDONLY | O_CLOEXEC);
    if (rfd >= 0) {
        int cur_ro = 0;
        if (ioctl(rfd, BLKROGET, &cur_ro) == 0 && cur_ro != 0) {
            *out_old_blkro = cur_ro;
            int zero = 0;
            if (ioctl(rfd, BLKROSET, &zero) == 0) {
                pabld_log_msg("INFO", "Cleared BLKROSET on %s (was %d)", part_dev, cur_ro);
            } else {
                pabld_log_msg("WARN", "BLKROSET(0) failed on %s: %s", part_dev, strerror(errno));
            }
        }
        close(rfd);
    }
}

void pabld_restore_block_ro(const char *part_dev, int had_fro, int old_fro, int old_blkro)
{
    if (old_blkro != 0) {
        int rfd = open(part_dev, O_RDONLY | O_CLOEXEC);
        if (rfd >= 0) {
            (void)ioctl(rfd, BLKROSET, &old_blkro);
            close(rfd);
        }
    }
    if (had_fro && old_fro != 0) {
        int dummy_h = 0, dummy_o = 0;
        (void)toggle_force_ro_if_exists(part_dev, old_fro, &dummy_h, &dummy_o);
    }
}

int pabld_atomic_import_padded_image(const char *src_path, const char *dst_path,
                                     uint64_t pad_to_size, char *err, size_t err_sz)
{
    int sfd = open(src_path, O_RDONLY | O_CLOEXEC);
    if (sfd < 0) {
        snprintf(err, err_sz, "open %s failed: %s", src_path, strerror(errno));
        return -1;
    }
    uint64_t src_sz = 0;
    if (pabld_get_fd_byte_size(sfd, &src_sz) != 0 || src_sz == 0) {
        close(sfd);
        snprintf(err, err_sz, "stat %s failed", src_path);
        return -1;
    }
    if (pad_to_size > 0 && src_sz > pad_to_size) {
        close(sfd);
        snprintf(err, err_sz, "image %s (%llu B) exceeds partition size (%llu B)",
                 src_path, (unsigned long long)src_sz, (unsigned long long)pad_to_size);
        return -1;
    }

    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst_path);
    int dfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (dfd < 0) {
        close(sfd);
        snprintf(err, err_sz, "create %s failed: %s", tmp, strerror(errno));
        return -1;
    }
    int copy_ok = (pabld_copy_fd_region(sfd, 0, dfd, 0, src_sz) == 0);
    close(sfd);
    if (copy_ok && pad_to_size > 0 && src_sz < pad_to_size) {
        copy_ok = (pabld_write_zeros_fd(dfd, src_sz, pad_to_size - src_sz) == 0);
    }
    if (!copy_ok || fsync(dfd) != 0) {
        close(dfd);
        unlink(tmp);
        snprintf(err, err_sz, "copy/pad %s -> %s failed", src_path, tmp);
        return -1;
    }
    close(dfd);

    uint64_t out_sz = (pad_to_size > 0) ? pad_to_size : src_sz;
    uint8_t sha[32];
    int vfd = open(tmp, O_RDONLY | O_CLOEXEC);
    if (vfd < 0 || pabl_sha256_fd(vfd, 0, out_sz, sha) != 0) {
        if (vfd >= 0) close(vfd);
        unlink(tmp);
        snprintf(err, err_sz, "hash imported %s failed", tmp);
        return -1;
    }
    close(vfd);

    if (rename(tmp, dst_path) != 0) {
        unlink(tmp);
        snprintf(err, err_sz, "rename %s -> %s failed: %s", tmp, dst_path, strerror(errno));
        return -1;
    }
    if (pabld_write_sha256_sidecar(dst_path, sha) != 0) {
        snprintf(err, err_sz, "write sidecar for %s failed", dst_path);
        return -1;
    }
    return 0;
}

int pabld_atomic_backup_partition(const char *part_dev, const char *dst_path,
                                  char *err, size_t err_sz)
{
    int sfd = open(part_dev, O_RDONLY | O_CLOEXEC);
    if (sfd < 0) {
        snprintf(err, err_sz, "open %s failed: %s", part_dev, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(sfd, &sz) != 0 || sz == 0) {
        close(sfd);
        snprintf(err, err_sz, "stat %s failed", part_dev);
        return -1;
    }

    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst_path);
    int dfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (dfd < 0) {
        close(sfd);
        snprintf(err, err_sz, "create %s failed: %s", tmp, strerror(errno));
        return -1;
    }
    if (pabld_copy_fd_region(sfd, 0, dfd, 0, sz) != 0 || fsync(dfd) != 0) {
        close(dfd);
        close(sfd);
        unlink(tmp);
        snprintf(err, err_sz, "copy %s -> %s failed", part_dev, tmp);
        return -1;
    }
    close(dfd);
    close(sfd);

    uint8_t sha[32];
    int vfd = open(tmp, O_RDONLY | O_CLOEXEC);
    if (vfd < 0 || pabl_sha256_fd(vfd, 0, sz, sha) != 0) {
        if (vfd >= 0) close(vfd);
        unlink(tmp);
        snprintf(err, err_sz, "hash backup %s failed", tmp);
        return -1;
    }
    close(vfd);

    if (rename(tmp, dst_path) != 0) {
        unlink(tmp);
        snprintf(err, err_sz, "rename backup %s failed: %s", dst_path, strerror(errno));
        return -1;
    }
    if (pabld_write_sha256_sidecar(dst_path, sha) != 0) {
        snprintf(err, err_sz, "write sidecar for %s failed", dst_path);
        return -1;
    }
    return 0;
}

int pabld_write_file_to_block_verified(const char *src_path, const char *part_dev,
                                       const uint8_t expected_sha[32],
                                       char *err, size_t err_sz)
{
    int sfd = open(src_path, O_RDONLY | O_CLOEXEC);
    if (sfd < 0) {
        snprintf(err, err_sz, "open %s failed: %s", src_path, strerror(errno));
        return -1;
    }
    uint64_t src_sz = 0;
    if (pabld_get_fd_byte_size(sfd, &src_sz) != 0 || src_sz == 0) {
        close(sfd);
        snprintf(err, err_sz, "stat %s failed", src_path);
        return -1;
    }

    int had_fro = 0, old_fro = 0, old_blkro = 0;
    pabld_prepare_block_rw(part_dev, &had_fro, &old_fro, &old_blkro);

    int dfd = open(part_dev, O_RDWR | O_CLOEXEC);
    if (dfd < 0) {
        pabld_restore_block_ro(part_dev, had_fro, old_fro, old_blkro);
        close(sfd);
        snprintf(err, err_sz, "open block %s rw failed: %s", part_dev, strerror(errno));
        return -1;
    }
    uint64_t dst_sz = 0;
    if (pabld_get_fd_byte_size(dfd, &dst_sz) != 0 || src_sz == 0 || src_sz > dst_sz) {
        close(dfd);
        close(sfd);
        pabld_restore_block_ro(part_dev, had_fro, old_fro, old_blkro);
        snprintf(err, err_sz, "size mismatch writing %s (%llu) -> %s (%llu)",
                 src_path, (unsigned long long)src_sz, part_dev, (unsigned long long)dst_sz);
        return -1;
    }

    int rc = pabld_copy_fd_region(sfd, 0, dfd, 0, src_sz);
    if (rc == 0 && src_sz < dst_sz) {
        rc = pabld_write_zeros_fd(dfd, src_sz, dst_sz - src_sz);
    }
    if (rc == 0 && fsync(dfd) != 0) rc = -1;
    close(sfd);

    uint8_t rb_sha[32];
    if (rc == 0) {
        (void)ioctl(dfd, BLKFLSBUF, 0);
        if (pabl_sha256_fd(dfd, 0, src_sz, rb_sha) != 0 || memcmp(rb_sha, expected_sha, 32) != 0) {
            rc = -1;
            snprintf(err, err_sz, "readback sha256 mismatch on %s", part_dev);
        } else if (src_sz < dst_sz && pabld_verify_zeros_fd(dfd, src_sz, dst_sz - src_sz) != 0) {
            rc = -1;
            snprintf(err, err_sz, "readback zero-pad verification failed on %s", part_dev);
        }
    } else {
        snprintf(err, err_sz, "write failed on %s: %s", part_dev, strerror(errno));
    }
    close(dfd);
    pabld_restore_block_ro(part_dev, had_fro, old_fro, old_blkro);
    return rc;
}

int pabld_validate_android_boot_img_file(const char *path, uint64_t max_sz,
                                         char *err, size_t err_sz)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        snprintf(err, err_sz, "open %s failed: %s", path, strerror(errno));
        return -1;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        snprintf(err, err_sz, "%s is not a regular file", path);
        return -1;
    }
    if (st.st_size < (off_t)PABL_BOOT_PAGE_SIZE) {
        close(fd);
        snprintf(err, err_sz, "%s is too small (%lld B)", path, (long long)st.st_size);
        return -1;
    }
    if (max_sz > 0 && (uint64_t)st.st_size > max_sz) {
        close(fd);
        snprintf(err, err_sz, "%s (%lld B) exceeds partition size (%llu B)",
                 path, (long long)st.st_size, (unsigned long long)max_sz);
        return -1;
    }
    uint8_t magic[8] = {0};
    ssize_t nr = pread(fd, magic, sizeof(magic), 0);
    close(fd);
    if (nr != 8 || memcmp(magic, "ANDROID!", 8) != 0) {
        snprintf(err, err_sz, "%s lacks ANDROID! boot/recovery header magic", path);
        return -1;
    }
    return 0;
}

int pabld_connect_unix_sock_with_timeout(const char *sock_path, int timeout_sec)
{
    if (!sock_path || !sock_path[0]) {
        errno = EINVAL;
        return -1;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    struct timeval tv;
    tv.tv_sec = timeout_sec;
    tv.tv_usec = 0;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", sock_path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

int pabld_send_daemon_reload(char *reply_buf, size_t reply_sz)
{
    if (reply_buf && reply_sz) reply_buf[0] = '\0';
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    struct timeval tv;
    tv.tv_sec = 30;
    tv.tv_usec = 0;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", PABL_SOCK_PATH);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return 1; /* daemon offline */
    }
    if (write(fd, "RELOAD\n", 7) != 7) {
        close(fd);
        return -1;
    }
    char resp[256] = {0};
    ssize_t n = read(fd, resp, sizeof(resp) - 1);
    close(fd);
    if (n <= 0) return -1;
    resp[n] = '\0';
    char *t = pabld_trim_ws(resp);
    if (reply_buf && reply_sz) snprintf(reply_buf, reply_sz, "%s", t);
    return (strncmp(t, "OK", 2) == 0) ? 0 : -1;
}
