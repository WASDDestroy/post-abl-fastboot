#define _GNU_SOURCE
#include "pabld_misc_ops.h"
#include "http_fetch.h"
#include "pabld_baseline.h"
#include "pabld_config.h"
#include "pabld_util.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/rtc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#include <sys/wait.h>
#endif
#include <time.h>
#include <unistd.h>

int pabld_resolve_misc_target(const char *override_path, char *out_path, size_t out_sz)
{
    if (override_path && override_path[0]) {
        snprintf(out_path, out_sz, "%s", override_path);
        return 0;
    }
    return pabld_resolve_real_part_dev("misc", out_path, out_sz);
}

int pabld_read_misc_update_hint_path(const char *misc_override, pabl_update_hint_t *out_hint,
                                     int *out_state, char *err, size_t err_sz)
{
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "open %s failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz < PABL_UPD_MISC_OFFSET + PABL_UPD_MISC_BLOCK_SIZE) {
        close(fd);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x2000", path);
        return -1;
    }
    int rc = pabl_read_update_hint_fd(fd, out_hint, out_state, err, err_sz);
    close(fd);
    return rc;
}

int pabld_write_misc_update_hint_path(const char *misc_override, const pabl_update_hint_t *hint,
                                      char *err, size_t err_sz)
{
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    struct stat st;
    int is_blk = (stat(path, &st) == 0 && S_ISBLK(st.st_mode));
    int had_fro = 0, old_fro = 0, old_blkro = 0;
    if (is_blk) {
        pabld_prepare_block_rw(path, &had_fro, &old_fro, &old_blkro);
    }
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "open %s R/W failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz < PABL_UPD_MISC_OFFSET + PABL_UPD_MISC_BLOCK_SIZE) {
        close(fd);
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x2000", path);
        return -1;
    }
    int rc = pabl_write_update_hint_fd(fd, hint, err, err_sz);
    close(fd);
    if (is_blk) {
        pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
    }
    return rc;
}

int pabld_clear_misc_update_hint_path(const char *misc_override, char *err, size_t err_sz)
{
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    struct stat st;
    int is_blk = (stat(path, &st) == 0 && S_ISBLK(st.st_mode));
    int had_fro = 0, old_fro = 0, old_blkro = 0;
    if (is_blk) {
        pabld_prepare_block_rw(path, &had_fro, &old_fro, &old_blkro);
    }
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "open %s R/W failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz < PABL_UPD_MISC_OFFSET + PABL_UPD_MISC_BLOCK_SIZE) {
        close(fd);
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x2000", path);
        return -1;
    }
    int rc = pabl_clear_update_hint_fd(fd, err, err_sz);
    close(fd);
    if (is_blk) {
        pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
    }
    return rc;
}

int pabld_read_misc_cfg_path(const char *misc_override, pabl_misc_cfg_t *out_cfg,
                             int *out_state, char *err, size_t err_sz)
{
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "open %s failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz < PABL_CFG_MISC_OFFSET + PABL_CFG_MISC_BLOCK_SIZE) {
        close(fd);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x1000", path);
        return -1;
    }
    int rc = pabl_read_misc_cfg_fd(fd, out_cfg, out_state, err, err_sz);
    close(fd);
    return rc;
}

int pabld_arm_misc_oneshot_pabl_path(const char *misc_override, pabl_misc_cfg_t *out_cfg,
                                     char *err, size_t err_sz)
{
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    struct stat st;
    int is_blk = (stat(path, &st) == 0 && S_ISBLK(st.st_mode));
    int had_fro = 0, old_fro = 0, old_blkro = 0;
    if (is_blk) {
        pabld_prepare_block_rw(path, &had_fro, &old_fro, &old_blkro);
    }
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "open %s R/W failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz < PABL_CFG_MISC_OFFSET + PABL_CFG_MISC_BLOCK_SIZE) {
        close(fd);
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x1000", path);
        return -1;
    }
    int rc = pabl_arm_oneshot_pabl_fd(fd, out_cfg, err, err_sz);
    close(fd);
    if (is_blk) {
        pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
    }
    return rc;
}

static int read_hw_rtc_raw_sec(uint32_t *out_sec)
{
    if (!out_sec) return -1;
    *out_sec = 0U;

    int sfd = open("/sys/class/rtc/rtc0/since_epoch", O_RDONLY | O_CLOEXEC);
    if (sfd >= 0) {
        char buf[64];
        ssize_t n = read(sfd, buf, sizeof(buf) - 1);
        close(sfd);
        if (n > 0) {
            buf[n] = '\0';
            char *endp = NULL;
            errno = 0;
            unsigned long long v = strtoull(buf, &endp, 10);
            if (errno == 0 && endp != buf && v > 0ULL && v <= (unsigned long long)UINT32_MAX) {
                *out_sec = (uint32_t)v;
                return 0;
            }
        }
    }

    int rfd = open("/dev/rtc0", O_RDONLY | O_CLOEXEC);
    if (rfd >= 0) {
        struct rtc_time rtm;
        memset(&rtm, 0, sizeof(rtm));
        int rc = ioctl(rfd, RTC_RD_TIME, &rtm);
        close(rfd);
        if (rc == 0) {
            struct tm tmv;
            memset(&tmv, 0, sizeof(tmv));
            tmv.tm_sec = rtm.tm_sec;
            tmv.tm_min = rtm.tm_min;
            tmv.tm_hour = rtm.tm_hour;
            tmv.tm_mday = rtm.tm_mday;
            tmv.tm_mon = rtm.tm_mon;
            tmv.tm_year = rtm.tm_year;
            tmv.tm_isdst = 0;
            time_t raw_t = timegm(&tmv);
            if (raw_t > 0 && (int64_t)raw_t <= (int64_t)UINT32_MAX) {
                *out_sec = (uint32_t)raw_t;
                return 0;
            }
        }
    }

    return -1;
}

static int read_current_local_time_info(int64_t *out_utc_sec, int32_t *out_tz_offset_sec)
{
    if (!out_utc_sec || !out_tz_offset_sec) return -1;
    tzset();
    time_t now = time(NULL);
    if ((int64_t)now < PABL_RTC_MIN_UTC_SEC) {
        return -1;
    }
    struct tm ltm;
    memset(&ltm, 0, sizeof(ltm));
    if (!localtime_r(&now, &ltm)) {
        return -1;
    }
    long gmtoff = ltm.tm_gmtoff;
    if (gmtoff < PABL_RTC_MIN_TZ_OFFSET_SEC || gmtoff > PABL_RTC_MAX_TZ_OFFSET_SEC) {
        return -1;
    }
    *out_utc_sec = (int64_t)now;
    *out_tz_offset_sec = (int32_t)gmtoff;
    return 0;
}

int pabld_read_misc_rtc_anchor_path(const char *misc_override, pabl_rtc_anchor_t *out_anchor,
                                    int *out_state, char *err, size_t err_sz)
{
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "open %s failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz < PABL_UPD_MISC_OFFSET + PABL_UPD_MISC_BLOCK_SIZE) {
        close(fd);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x2100", path);
        return -1;
    }
    int rc = pabl_read_rtc_anchor_fd(fd, out_anchor, out_state, err, err_sz);
    close(fd);
    return rc;
}

int pabld_write_misc_rtc_anchor_path(const char *misc_override, const pabl_rtc_anchor_t *anchor,
                                     char *err, size_t err_sz)
{
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    struct stat st;
    int is_blk = (stat(path, &st) == 0 && S_ISBLK(st.st_mode));
    int had_fro = 0, old_fro = 0, old_blkro = 0;
    if (is_blk) {
        pabld_prepare_block_rw(path, &had_fro, &old_fro, &old_blkro);
    }
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "open %s R/W failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz < PABL_UPD_MISC_OFFSET + PABL_UPD_MISC_BLOCK_SIZE) {
        close(fd);
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x2100", path);
        return -1;
    }
    int rc = pabl_write_rtc_anchor_fd(fd, anchor, err, err_sz);
    close(fd);
    if (is_blk) {
        pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
    }
    return rc;
}

static int pread_vbh_block(int fd, void *buf, size_t len, uint64_t off)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

static int pwrite_vbh_block(int fd, const void *buf, size_t len, uint64_t off)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) {
            errno = EIO;
            return -1;
        }
        done += (size_t)n;
    }
    return 0;
}

int pabld_read_misc_vbh_store_path(const char *misc_override, PABL_NO_AVB_VBH_STORE *out_store,
                                   int *out_state, char *err, size_t err_sz)
{
    if (out_state) *out_state = PABL_NO_AVB_VBH_STATE_EMPTY;
    if (out_store) memset(out_store, 0, sizeof(*out_store));
    if (err && err_sz) err[0] = '\0';

    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "open %s failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 ||
        sz < PABL_NO_AVB_VBH_MISC_OFFSET + PABL_NO_AVB_VBH_MISC_BLOCK_SIZE) {
        close(fd);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x3000", path);
        return -1;
    }
    uint8_t blk[PABL_NO_AVB_VBH_MISC_BLOCK_SIZE];
    if (pread_vbh_block(fd, blk, sizeof(blk), PABL_NO_AVB_VBH_MISC_OFFSET) != 0) {
        int saved = errno;
        close(fd);
        if (err && err_sz) snprintf(err, err_sz, "read misc+0x3000 failed: %s", strerror(saved));
        return -1;
    }
    close(fd);

    PABL_NO_AVB_VBH_STORE parsed;
    const char *why = NULL;
    int st = (int)PablNoAvbVbhParseBlock(blk, sizeof(blk), &parsed, &why);
    if (out_state) *out_state = st;
    if (st == PABL_NO_AVB_VBH_STATE_VALID && out_store) {
        *out_store = parsed;
    } else if (st == PABL_NO_AVB_VBH_STATE_CORRUPT && why && err && err_sz) {
        snprintf(err, err_sz, "%s", why);
    }
    return 0;
}

int pabld_write_misc_vbh_store_path(const char *misc_override, const PABL_NO_AVB_VBH_STORE *store,
                                    char *err, size_t err_sz)
{
    if (!store) {
        if (err && err_sz) snprintf(err, err_sz, "null store");
        return -1;
    }
    PABL_NO_AVB_VBH_STORE sealed = *store;
    PablNoAvbVbhSealStore(&sealed);
    const char *why = PablNoAvbVbhValidateStore(&sealed);
    if (why != NULL) {
        if (err && err_sz) snprintf(err, err_sz, "invalid VBH store: %s", why);
        return -1;
    }

    uint8_t blk[PABL_NO_AVB_VBH_MISC_BLOCK_SIZE];
    memset(blk, 0, sizeof(blk));
    memcpy(blk, &sealed, sizeof(sealed));

    if (!misc_override || !misc_override[0]) {
        const char *side_file = PABL_WORK_DIR "/noavb_vbh.bin";
        const char *side_tmp = PABL_WORK_DIR "/noavb_vbh.bin.tmp";
        int sfd = open(side_tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (sfd >= 0) {
            if (pwrite_vbh_block(sfd, blk, sizeof(blk), 0ULL) == 0 && fsync(sfd) == 0) {
                close(sfd);
                (void)rename(side_tmp, side_file);
            } else {
                close(sfd);
                (void)unlink(side_tmp);
            }
        }
    }

    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    struct stat st;
    int is_blk = (stat(path, &st) == 0 && S_ISBLK(st.st_mode));
    int had_fro = 0, old_fro = 0, old_blkro = 0;
    if (is_blk) {
        pabld_prepare_block_rw(path, &had_fro, &old_fro, &old_blkro);
    }
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "open %s R/W failed: %s", path, strerror(errno));
        return -1;
    }
    uint64_t sz = 0;
    if (pabld_get_fd_byte_size(fd, &sz) != 0 ||
        sz < PABL_NO_AVB_VBH_MISC_OFFSET + sizeof(blk)) {
        close(fd);
        if (is_blk) pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
        if (err && err_sz) snprintf(err, err_sz, "%s too small for misc+0x3000", path);
        return -1;
    }
    int ok = (pwrite_vbh_block(fd, blk, sizeof(blk), PABL_NO_AVB_VBH_MISC_OFFSET) == 0 &&
              fsync(fd) == 0);
    int saved = errno;
    uint8_t rb[PABL_NO_AVB_VBH_MISC_BLOCK_SIZE];
    if (ok) {
        ok = (pread_vbh_block(fd, rb, sizeof(rb), PABL_NO_AVB_VBH_MISC_OFFSET) == 0 &&
              memcmp(rb, blk, sizeof(blk)) == 0);
        if (!ok) saved = EIO;
    }
    close(fd);
    if (is_blk) {
        pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
    }
    if (!ok) {
        if (err && err_sz) {
            snprintf(err, err_sz, "misc+0x3000 write/readback verify failed: %s", strerror(saved));
        }
        return -1;
    }
    return 0;
}

int pabld_clear_misc_vbh_slot_path(const char *misc_override, int slot_to_clear)
{
    /* slot_to_clear: 0 = _a only, 1 = _b only, <0 or >=2 = clear entire misc+0x3000 block */
    if (slot_to_clear == 0 || slot_to_clear == 1) {
        PABL_NO_AVB_VBH_STORE cur;
        int st = PABL_NO_AVB_VBH_STATE_EMPTY;
        char err[128] = {0};
        if (pabld_read_misc_vbh_store_path(misc_override, &cur, &st, err, sizeof(err)) == 0 &&
            st == PABL_NO_AVB_VBH_STATE_VALID) {
            int other = 1 - slot_to_clear;
            if ((cur.Slots[other].Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U) {
                memset(&cur.Slots[slot_to_clear], 0, sizeof(cur.Slots[slot_to_clear]));
                uint64_t now = (uint64_t)time(NULL);
                if (now > 0ULL && now <= PABL_NO_AVB_VBH_MAX_UNIX_TIME) {
                    cur.UpdatedUnixTime = now;
                }
                return pabld_write_misc_vbh_store_path(misc_override, &cur, err, sizeof(err));
            }
        }
    }

    if (!misc_override || !misc_override[0]) {
        (void)unlink(PABL_WORK_DIR "/noavb_vbh.bin");
        (void)unlink(PABL_WORK_DIR "/noavb_vbh.bin.tmp");
    }
    char path[PATH_MAX];
    if (pabld_resolve_misc_target(misc_override, path, sizeof(path)) != 0) {
        return -1;
    }
    struct stat st;
    int is_blk = (stat(path, &st) == 0 && S_ISBLK(st.st_mode));
    int had_fro = 0, old_fro = 0, old_blkro = 0;
    if (is_blk) {
        pabld_prepare_block_rw(path, &had_fro, &old_fro, &old_blkro);
    }
    int fd = open(path, O_RDWR | O_CLOEXEC);
    int rc = -1;
    if (fd >= 0) {
        uint8_t zero[PABL_NO_AVB_VBH_MISC_BLOCK_SIZE];
        memset(zero, 0, sizeof(zero));
        uint64_t sz = 0;
        if (pabld_get_fd_byte_size(fd, &sz) == 0 &&
            sz >= PABL_NO_AVB_VBH_MISC_OFFSET + sizeof(zero) &&
            pwrite_vbh_block(fd, zero, sizeof(zero), PABL_NO_AVB_VBH_MISC_OFFSET) == 0 &&
            fsync(fd) == 0) {
            rc = 0;
        }
        close(fd);
    }
    if (is_blk) {
        pabld_restore_block_ro(path, had_fro, old_fro, old_blkro);
    }
    return rc;
}

int pabld_sync_misc_rtc_anchor(const char *misc_override, int force_write, int quiet_kmsg)
{
    uint32_t cur_rtc = 0U;
    int64_t cur_utc = 0;
    int32_t cur_tz = 0;

    if (read_hw_rtc_raw_sec(&cur_rtc) != 0) {
        if (quiet_kmsg) {
            pabld_log_kmsg_only("pabld: sync_misc_rtc_anchor skipped (hw rtc unavailable/zero)\n");
        } else {
            pabld_log_msg("WARN", "sync-rtc-anchor skipped: hardware RTC unavailable or zeroed");
        }
        return -1;
    }
    if (read_current_local_time_info(&cur_utc, &cur_tz) != 0) {
        if (quiet_kmsg) {
            pabld_log_kmsg_only("pabld: sync_misc_rtc_anchor skipped (system clock unsynced)\n");
        } else {
            pabld_log_msg("WARN", "sync-rtc-anchor skipped: system clock not synchronized");
        }
        return -1;
    }

    pabl_rtc_anchor_t prev;
    memset(&prev, 0, sizeof(prev));
    int prev_state = PABL_RTC_STATE_EMPTY;
    char err[256] = {0};
    if (!force_write &&
        pabld_read_misc_rtc_anchor_path(misc_override, &prev, &prev_state, err, sizeof(err)) == 0 &&
        prev_state == PABL_RTC_STATE_VALID &&
        cur_rtc >= prev.anchor_rtc_raw &&
        prev.tz_offset_sec == cur_tz) {
        int64_t predicted_utc = prev.anchor_utc_sec + (int64_t)(cur_rtc - prev.anchor_rtc_raw);
        if (llabs(predicted_utc - cur_utc) <= 60LL) {
            return 0;
        }
    }

    pabl_rtc_anchor_t next;
    memset(&next, 0, sizeof(next));
    next.flags = PABL_RTC_FLAG_VALID;
    next.anchor_rtc_raw = cur_rtc;
    next.tz_offset_sec = cur_tz;
    next.anchor_utc_sec = cur_utc;
    if (pabld_write_misc_rtc_anchor_path(misc_override, &next, err, sizeof(err)) != 0) {
        if (quiet_kmsg) {
            pabld_log_kmsg_only("pabld: sync_misc_rtc_anchor write failed: %s\n", err);
        } else {
            pabld_log_msg("ERROR", "sync-rtc-anchor write failed: %s", err);
        }
        return -1;
    }

    if (quiet_kmsg) {
        pabld_log_kmsg_only("pabld: synced misc+0x2100 RTC anchor (rtc=%u, utc=%lld, tz=%d)\n",
                            cur_rtc, (long long)cur_utc, cur_tz);
    } else {
        pabld_log_msg("INFO", "Synced misc+0x2100 RTC anchor (rtc=%u, utc=%lld, tz=%d)",
                      cur_rtc, (long long)cur_utc, cur_tz);
    }
    return 0;
}

int pabld_probe_slot_has_pabl(const char *override_path, const char *slot_sfx,
                              int *out_has_trailing, uint64_t *out_trailing_sz)
{
    if (out_has_trailing) *out_has_trailing = 0;
    if (out_trailing_sz) *out_trailing_sz = 0;

    char path[PATH_MAX];
    if (override_path && override_path[0]) {
        snprintf(path, sizeof(path), "%s", override_path);
    } else {
        char part_name[32];
        snprintf(part_name, sizeof(part_name), "boot%s", slot_sfx);
        if (pabld_resolve_real_part_dev(part_name, path, sizeof(path)) != 0) {
            return 0;
        }
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;

    uint64_t front_end = 0;
    int had_trailing = 0;
    pabl_trailing_boot_meta_t meta;
    char err[128];
    int ok = (pabl_slot_hosts_pabl_fb_fd(fd, &front_end, &had_trailing, &meta, err, sizeof(err)) == 0);
    close(fd);

    if (ok) {
        if (out_has_trailing) *out_has_trailing = had_trailing;
        if (out_trailing_sz && had_trailing) *out_trailing_sz = meta.payload_size;
    }
    return ok;
}

int pabld_read_pinned_pabl_hex(char out_hex[65])
{
    out_hex[0] = '\0';
    char ppath[PATH_MAX];
    snprintf(ppath, sizeof(ppath), "%s/pabl_fb.img", PABL_PINNED_DIR);
    if (access(ppath, R_OK) != 0) return -1;
    uint8_t sha[32];
    char err[128];
    if (pabld_read_cached_sha256_fast(ppath, sha, err, sizeof(err)) != 0) {
        return -1;
    }
    pabl_sha256_hex(sha, out_hex);
    return 0;
}

int pabld_update_pinned_pabl_fb(const char *pinned_dir, const uint8_t *buf, size_t len,
                                uint8_t out_sha[32], char *err, size_t err_sz)
{
    if (!pinned_dir || !pinned_dir[0]) pinned_dir = PABL_PINNED_DIR;
    if (pabld_mkdir_p(pinned_dir, 0700) != 0) {
        snprintf(err, err_sz, "mkdir %s failed: %s", pinned_dir, strerror(errno));
        return -1;
    }

    char dst[PATH_MAX], tmp[PATH_MAX];
    snprintf(dst, sizeof(dst), "%s/pabl_fb.img", pinned_dir);
    snprintf(tmp, sizeof(tmp), "%s/pabl_fb.img.tmp", pinned_dir);

    int dfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (dfd < 0) {
        snprintf(err, err_sz, "create %s failed: %s", tmp, strerror(errno));
        return -1;
    }
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(dfd, buf + done, len - done);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            close(dfd);
            unlink(tmp);
            snprintf(err, err_sz, "write %s failed: %s", tmp, strerror(errno));
            return -1;
        }
        done += (size_t)n;
    }
    if (fsync(dfd) != 0) {
        close(dfd);
        unlink(tmp);
        snprintf(err, err_sz, "fsync %s failed: %s", tmp, strerror(errno));
        return -1;
    }
    close(dfd);

    uint8_t sha[32];
    int vfd = open(tmp, O_RDONLY | O_CLOEXEC);
    if (vfd < 0 || pabl_sha256_fd(vfd, 0, (uint64_t)len, sha) != 0) {
        if (vfd >= 0) close(vfd);
        unlink(tmp);
        snprintf(err, err_sz, "hash %s failed", tmp);
        return -1;
    }
    close(vfd);

    if (rename(tmp, dst) != 0) {
        unlink(tmp);
        snprintf(err, err_sz, "rename %s -> %s failed: %s", tmp, dst, strerror(errno));
        return -1;
    }
    if (pabld_write_sha256_sidecar(dst, sha) != 0) {
        snprintf(err, err_sz, "write %s.sha256 failed", dst);
        return -1;
    }
    if (out_sha) memcpy(out_sha, sha, 32);
    return 0;
}

int pabld_cmd_stage_b64(int argc, char **argv)
{
    int stage_target = 0; /* 0=pabl, 1=import, 2=plugin */
    const char *work_dir_ovr = NULL;
    int action = 0; /* 1=begin, 2=append, 3=commit, 4=abort */
    int use_stdin = 0;
    const char *b64_arg = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) {
            const char *tgt = argv[++i];
            if (strcmp(tgt, "pabl") == 0) {
                stage_target = 0;
            } else if (strcmp(tgt, "import") == 0) {
                stage_target = 1;
            } else if (strcmp(tgt, "plugin") == 0) {
                stage_target = 2;
            } else {
                fprintf(stderr, "stage-b64: invalid --target %s (expected pabl|import|plugin)\n", tgt);
                return 1;
            }
        } else if (strcmp(argv[i], "--work-dir") == 0 && i + 1 < argc) {
            work_dir_ovr = argv[++i];
        } else if (strcmp(argv[i], "--begin") == 0 && i + 1 < argc && action == 0) {
            action = 1;
            b64_arg = argv[++i];
        } else if (strcmp(argv[i], "--append") == 0 && i + 1 < argc && action == 0) {
            action = 2;
            b64_arg = argv[++i];
        } else if (strcmp(argv[i], "--begin-stdin") == 0 && action == 0) {
            action = 1;
            use_stdin = 1;
        } else if (strcmp(argv[i], "--append-stdin") == 0 && action == 0) {
            action = 2;
            use_stdin = 1;
        } else if (strcmp(argv[i], "--commit") == 0 && action == 0) {
            action = 3;
        } else if (strcmp(argv[i], "--abort") == 0 && action == 0) {
            action = 4;
        } else {
            fprintf(stderr,
                    "Usage: %s stage-b64 [--target pabl|import|plugin] [--work-dir <dir>] "
                    "<--begin b64|--append b64|--begin-stdin|--append-stdin|--commit|--abort>\n",
                    argv[0]);
            return 1;
        }
    }

    if (action == 0) {
        fprintf(stderr,
                "Usage: %s stage-b64 [--target pabl|import|plugin] [--work-dir <dir>] "
                "<--begin b64|--append b64|--begin-stdin|--append-stdin|--commit|--abort>\n",
                argv[0]);
        return 1;
    }

    if (work_dir_ovr) {
        if (pabld_mkdir_p(work_dir_ovr, 0700) != 0) {
            fprintf(stderr, "stage-b64: mkdir %s failed: %s\n", work_dir_ovr, strerror(errno));
            return 1;
        }
    } else {
        pabld_ensure_dirs();
    }

    const char *base_dir = work_dir_ovr ? work_dir_ovr : PABL_WORK_DIR;
    const char *img_name = (stage_target == 2) ? "plugin_stage.zip"
                                               : (stage_target == 1 ? "import_stage.img" : "pabl_stage.img");
    const char *tmp_name = (stage_target == 2) ? "plugin_stage.zip.tmp"
                                               : (stage_target == 1 ? "import_stage.img.tmp" : "pabl_stage.img.tmp");
    uint64_t max_stage_sz = (stage_target == 2) ? PABL_PLUGIN_ZIP_MAX_SIZE
                                                : (stage_target == 1 ? PABL_IMPORT_MAX_SIZE : PABL_BOOT_META_OFFSET);

    char tmp_path[PATH_MAX], img_path[PATH_MAX];
    snprintf(tmp_path, sizeof(tmp_path), "%s/%s", base_dir, tmp_name);
    snprintf(img_path, sizeof(img_path), "%s/%s", base_dir, img_name);

    if (action == 4) {
        unlink(tmp_path);
        unlink(img_path);
        printf("OK aborted\n");
        return 0;
    }

    if (action == 3) {
        int fd = open(tmp_path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            fprintf(stderr, "stage-b64 commit: open failed: %s\n", strerror(errno));
            return 1;
        }
        uint64_t sz = 0;
        uint8_t sha[32];
        if (pabld_get_fd_byte_size(fd, &sz) != 0 || sz == 0 || sz > max_stage_sz ||
            pabl_sha256_fd(fd, 0, sz, sha) != 0) {
            close(fd);
            fprintf(stderr, "stage-b64 commit: invalid staged file\n");
            return 1;
        }
        (void)fsync(fd);
        close(fd);
        if (rename(tmp_path, img_path) != 0) {
            fprintf(stderr, "stage-b64 commit: rename failed: %s\n", strerror(errno));
            return 1;
        }
        char hex[65];
        pabl_sha256_hex(sha, hex);
        printf("OK size=%llu sha256=%s\n", (unsigned long long)sz, hex);
        return 0;
    }

    int is_begin = (action == 1);
    char *stdin_buf = NULL;
    size_t in_len = 0;
    if (use_stdin) {
        static const size_t MAX_STDIN_B64 = 4U * 1024U * 1024U;
        if (pabld_read_stdin_capped(&stdin_buf, &in_len, MAX_STDIN_B64) != 0) {
            fprintf(stderr, "stage-b64: failed reading stdin (limit 4 MiB): %s\n", strerror(errno));
            return 1;
        }
        b64_arg = stdin_buf;
    } else {
        in_len = strlen(b64_arg);
    }

    size_t max_dec = (in_len / 4U + 1U) * 3U + 4U;
    uint8_t *dec = malloc(max_dec);
    if (!dec) {
        free(stdin_buf);
        fprintf(stderr, "stage-b64: oom\n");
        return 1;
    }
    size_t dec_len = 0;
    if (pabld_decode_b64_to_buf(b64_arg, dec, max_dec, &dec_len) != 0) {
        free(dec);
        free(stdin_buf);
        fprintf(stderr, "stage-b64: invalid base64 payload\n");
        return 1;
    }
    free(stdin_buf);

    int flags = O_WRONLY | O_CLOEXEC | (is_begin ? (O_CREAT | O_TRUNC) : O_APPEND);
    int fd = open(tmp_path, flags, 0600);
    if (fd < 0) {
        free(dec);
        fprintf(stderr, "stage-b64: open %s failed: %s\n", tmp_path, strerror(errno));
        return 1;
    }

    uint64_t cur_sz = 0;
    if (!is_begin && pabld_get_fd_byte_size(fd, &cur_sz) != 0) {
        close(fd);
        free(dec);
        fprintf(stderr, "stage-b64: stat failed\n");
        return 1;
    }
    if (cur_sz + dec_len > max_stage_sz) {
        close(fd);
        free(dec);
        unlink(tmp_path);
        fprintf(stderr, "stage-b64: staged size exceeds 0x%llx limit\n",
                (unsigned long long)max_stage_sz);
        return 1;
    }

    size_t done = 0;
    while (done < dec_len) {
        ssize_t n = write(fd, dec + done, dec_len - done);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            close(fd);
            free(dec);
            fprintf(stderr, "stage-b64: write failed: %s\n", strerror(errno));
            return 1;
        }
        done += (size_t)n;
    }
    close(fd);
    free(dec);
    printf("OK total=%llu\n", (unsigned long long)(cur_sz + dec_len));
    return 0;
}

static void push_local_device_candidate(char storage[][64], const char *ptrs[],
                                        size_t max_cnt, size_t *cnt, const char *val)
{
    if (!val || !val[0] || !cnt || *cnt >= max_cnt) return;
    if (strcasecmp(val, "unknown") == 0 || strcasecmp(val, "auto") == 0) return;
    for (size_t i = 0; i < *cnt; i++) {
        if (strcasecmp(storage[i], val) == 0) return;
    }
    snprintf(storage[*cnt], 64, "%s", val);
    ptrs[*cnt] = storage[*cnt];
    (*cnt)++;
}

static size_t collect_local_flash_device_candidates(char storage[8][64], const char *ptrs[8])
{
    static const char *const k_props[] = {
        "ro.product.vendor.device",
        "ro.product.device",
        "ro.product.odm.device",
        "ro.build.product",
        "ro.product.vendor.model",
        "ro.product.model",
    };
    size_t cnt = 0;
    for (size_t i = 0; i < sizeof(k_props) / sizeof(k_props[0]); i++) {
        char val[64] = {0};
        pabld_read_android_prop_or_fallback(k_props[i], val, sizeof(val));
        push_local_device_candidate(storage, ptrs, 8, &cnt, val);
    }
    if (cnt == 0) {
        const pabld_config_t *cfg = pabld_cfg();
        push_local_device_candidate(storage, ptrs, 8, &cnt, cfg->device_id);
    }
    return cnt;
}

int pabld_cmd_flash_pabl(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr,
                "Usage: %s flash-pabl <img_path> [--sha256 <64hex>] [--slot auto|a|b|ab] "
                "[--boot-a <path>] [--boot-b <path>] [--pinned-dir <dir>]\n",
                argv[0]);
        return 1;
    }

    const char *img_path = argv[2];
    const char *req_sha_hex = NULL;
    const char *slot_mode = "auto";
    const char *boot_a_ovr = NULL;
    const char *boot_b_ovr = NULL;
    const char *pinned_dir_ovr = NULL;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--sha256") == 0 && i + 1 < argc) {
            req_sha_hex = argv[++i];
        } else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
            slot_mode = argv[++i];
        } else if (strcmp(argv[i], "--boot-a") == 0 && i + 1 < argc) {
            boot_a_ovr = argv[++i];
        } else if (strcmp(argv[i], "--boot-b") == 0 && i + 1 < argc) {
            boot_b_ovr = argv[++i];
        } else if (strcmp(argv[i], "--pinned-dir") == 0 && i + 1 < argc) {
            pinned_dir_ovr = argv[++i];
        } else {
            fprintf(stderr, "flash-pabl: unknown option %s\n", argv[i]);
            return 1;
        }
    }

    uint8_t exp_sha[32];
    if (req_sha_hex) {
        if (pabld_parse_hex_sha256(req_sha_hex, exp_sha) != 0) {
            fprintf(stderr, "flash-pabl: invalid --sha256 (expected 64 hex chars)\n");
            return 1;
        }
    }

    int sfd = open(img_path, O_RDONLY | O_CLOEXEC);
    if (sfd < 0) {
        fprintf(stderr, "flash-pabl: open %s failed: %s\n", img_path, strerror(errno));
        return 1;
    }
    uint64_t img_sz = 0;
    if (pabld_get_fd_byte_size(sfd, &img_sz) != 0 || img_sz < PABL_BOOT_PAGE_SIZE ||
        img_sz > 16ULL * 1024ULL * 1024ULL) {
        close(sfd);
        fprintf(stderr, "flash-pabl: invalid image size %llu B\n", (unsigned long long)img_sz);
        return 1;
    }

    uint8_t *img_buf = malloc((size_t)img_sz);
    if (!img_buf) {
        close(sfd);
        fprintf(stderr, "flash-pabl: oom allocating %llu B\n", (unsigned long long)img_sz);
        return 1;
    }
    size_t done = 0;
    while (done < (size_t)img_sz) {
        ssize_t n = read(sfd, img_buf + done, (size_t)img_sz - done);
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            free(img_buf);
            close(sfd);
            fprintf(stderr, "flash-pabl: failed reading %s\n", img_path);
            return 1;
        }
        done += (size_t)n;
    }
    close(sfd);

    uint8_t file_sha[32];
    pabl_sha256_ctx_t ctx;
    pabl_sha256_init(&ctx);
    pabl_sha256_update(&ctx, img_buf, (size_t)img_sz);
    pabl_sha256_final(&ctx, file_sha);
    char file_sha_hex[65];
    pabl_sha256_hex(file_sha, file_sha_hex);

    if (req_sha_hex && memcmp(file_sha, exp_sha, 32) != 0) {
        free(img_buf);
        fprintf(stderr, "flash-pabl: SHA-256 mismatch! got=%s exp=%s\n",
                file_sha_hex, req_sha_hex);
        return 1;
    }

    char err[256] = {0};
    uint64_t pure_end = 0;
    uint32_t hdr_ver = 0;
    if (pabl_validate_front_pabl_buf(img_buf, (size_t)img_sz, &pure_end, &hdr_ver, err, sizeof(err)) != 0) {
        free(img_buf);
        fprintf(stderr, "flash-pabl: image validation failed: %s\n", err);
        return 1;
    }

    pabl_boot_device_id_t img_dev;
    if (pabl_extract_boot_cmdline_device(img_buf, (size_t)img_sz, &img_dev, err, sizeof(err)) != 0) {
        free(img_buf);
        fprintf(stderr, "flash-pabl: device metadata check failed: %s\n", err);
        return 1;
    }

    pabld_load_config();
    char local_cand_buf[8][64];
    const char *local_cand_ptrs[8];
    size_t local_cand_cnt = collect_local_flash_device_candidates(local_cand_buf, local_cand_ptrs);

    int active_slot = pabld_detect_active_slot();
    int want_a = 0, want_b = 0;
    if (strcmp(slot_mode, "auto") == 0) {
        want_a = pabld_probe_slot_has_pabl(boot_a_ovr, "_a", NULL, NULL);
        want_b = pabld_probe_slot_has_pabl(boot_b_ovr, "_b", NULL, NULL);
        if (!want_a && !want_b) {
            free(img_buf);
            fprintf(stderr, "flash-pabl: neither boot_a nor boot_b currently hosts PABL-FB\n");
            return 1;
        }
    } else if (strcmp(slot_mode, "a") == 0) {
        want_a = 1;
    } else if (strcmp(slot_mode, "b") == 0) {
        want_b = 1;
    } else if (strcmp(slot_mode, "ab") == 0) {
        want_a = 1;
        want_b = 1;
    } else {
        free(img_buf);
        fprintf(stderr, "flash-pabl: invalid --slot %s (expected auto|a|b|ab)\n", slot_mode);
        return 1;
    }

    /* Order inactive slot first, active slot second. */
    int order[2];
    size_t order_cnt = 0;
    if (active_slot == 0) {
        if (want_b) order[order_cnt++] = 1;
        if (want_a) order[order_cnt++] = 0;
    } else {
        if (want_a) order[order_cnt++] = 0;
        if (want_b) order[order_cnt++] = 1;
    }

    /* Pre-flight resolve target paths & strictly verify device match before writing any slot. */
    char target_paths[2][PATH_MAX];
    int checked_installed_tag = 0;
    for (size_t i = 0; i < order_cnt; i++) {
        int s = order[i];
        const char *sfx = pabld_slot_suffix(s);
        const char *ovr = (s == 0) ? boot_a_ovr : boot_b_ovr;
        if (ovr && ovr[0]) {
            snprintf(target_paths[i], sizeof(target_paths[i]), "%s", ovr);
        } else {
            char pname[32];
            snprintf(pname, sizeof(pname), "boot%s", sfx);
            if (pabld_resolve_real_part_dev(pname, target_paths[i], sizeof(target_paths[i])) != 0) {
                free(img_buf);
                fprintf(stderr, "flash-pabl: cannot resolve %s\n", pname);
                return 1;
            }
        }

        int pfd = open(target_paths[i], O_RDONLY | O_CLOEXEC);
        if (pfd < 0) {
            free(img_buf);
            fprintf(stderr, "flash-pabl: open %s failed: %s\n", target_paths[i], strerror(errno));
            return 1;
        }
        pabl_boot_device_id_t slot_dev;
        int has_slot_dev = 0;
        if (pabl_extract_slot_pabl_device_fd(pfd, &slot_dev, &has_slot_dev, err, sizeof(err)) != 0) {
            close(pfd);
            free(img_buf);
            fprintf(stderr, "flash-pabl: failed inspecting boot%s (%s): %s\n",
                    sfx, target_paths[i], err);
            return 1;
        }
        close(pfd);

        if (has_slot_dev) {
            checked_installed_tag = 1;
            if (pabl_match_boot_device_id(&img_dev, local_cand_ptrs, local_cand_cnt,
                                          slot_dev.device_spec, err, sizeof(err)) != 0) {
                free(img_buf);
                fprintf(stderr, "flash-pabl: %s\n", err);
                return 1;
            }
        }
    }
    if (!checked_installed_tag) {
        if (pabl_match_boot_device_id(&img_dev, local_cand_ptrs, local_cand_cnt,
                                      NULL, err, sizeof(err)) != 0) {
            free(img_buf);
            fprintf(stderr, "flash-pabl: %s\n", err);
            return 1;
        }
    }

    int flashed_active = 0;
    for (size_t i = 0; i < order_cnt; i++) {
        int s = order[i];
        const char *sfx = pabld_slot_suffix(s);
        const char *part_path = target_paths[i];

        struct stat st;
        int is_blk = (stat(part_path, &st) == 0 && S_ISBLK(st.st_mode));
        int had_fro = 0, old_fro = 0, old_blkro = 0;
        if (is_blk) {
            pabld_prepare_block_rw(part_path, &had_fro, &old_fro, &old_blkro);
        }

        int bfd = open(part_path, O_RDWR | O_CLOEXEC);
        if (bfd < 0) {
            if (is_blk) pabld_restore_block_ro(part_path, had_fro, old_fro, old_blkro);
            free(img_buf);
            fprintf(stderr, "flash-pabl: open %s R/W failed: %s\n", part_path, strerror(errno));
            return 1;
        }

        int preserved = 0;
        uint64_t trailing_sz = 0;
        int frc = pabl_flash_front_pabl_fd(bfd, img_buf, (size_t)img_sz, pure_end,
                                           &preserved, &trailing_sz, err, sizeof(err));
        close(bfd);
        if (is_blk) {
            pabld_restore_block_ro(part_path, had_fro, old_fro, old_blkro);
        }
        if (frc != 0) {
            free(img_buf);
            fprintf(stderr, "flash-pabl: failed on boot%s (%s): %s\n", sfx, part_path, err);
            return 1;
        }

        if (s == active_slot) flashed_active = 1;
        printf("Flashed PABL-FB to boot%s (%llu B, trailing=%s",
               sfx, (unsigned long long)pure_end,
               preserved ? "preserved" : "none");
        if (preserved) {
            printf(" %llu B", (unsigned long long)trailing_sz);
        }
        printf(")\n");
        pabld_log_msg("INFO", "Flashed PABL-FB to boot%s (%s, %llu B, trailing_preserved=%d, sha256=%s)",
                      sfx, part_path, (unsigned long long)pure_end, preserved, file_sha_hex);
    }

    uint8_t pinned_sha[32];
    if (pabld_update_pinned_pabl_fb(pinned_dir_ovr, img_buf, (size_t)pure_end,
                                    pinned_sha, err, sizeof(err)) != 0) {
        free(img_buf);
        fprintf(stderr, "flash-pabl: warning: slots flashed but pinned update failed: %s\n", err);
        return 1;
    }
    char pinned_hex[65];
    pabl_sha256_hex(pinned_sha, pinned_hex);
    printf("Updated pinned/pabl_fb.img (%llu B, sha256=%s)\n",
           (unsigned long long)pure_end, pinned_hex);
    pabld_log_msg("INFO", "Updated pinned/pabl_fb.img (%llu B, sha256=%s)",
                  (unsigned long long)pure_end, pinned_hex);

    if (!pinned_dir_ovr && !boot_a_ovr && !boot_b_ovr && flashed_active) {
        unlink(PABL_SRC_BOOT_META_PATH);
    }

    free(img_buf);
    return 0;
}

int pabld_cmd_fetch_url(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr,
                "Usage: %s fetch-url <url> <--out <path>|--stdout> [--sha256 <64hex>] "
                "[--min-size <bytes>] [--max-size <bytes>] [--timeout <sec>] "
                "[--ca-file <path>] [--ca-dir <dir>] [--no-curl] [--json]\n",
                argv[0]);
        return 1;
    }

    pabl_http_fetch_opts_t opts;
    memset(&opts, 0, sizeof(opts));
    opts.url = argv[2];
    opts.timeout_sec = 120;
    int use_stdout = 0;
    int json_out = 0;

    for (int i = 3; i < argc; i++) {
        if (strcmp(argv[i], "--out") == 0 && i + 1 < argc) {
            opts.out_path = argv[++i];
        } else if (strcmp(argv[i], "--stdout") == 0) {
            use_stdout = 1;
        } else if (strcmp(argv[i], "--sha256") == 0 && i + 1 < argc) {
            opts.expected_sha256 = argv[++i];
        } else if (strcmp(argv[i], "--min-size") == 0 && i + 1 < argc) {
            char *endp = NULL;
            errno = 0;
            unsigned long long v = strtoull(argv[++i], &endp, 10);
            if (errno != 0 || !endp || *endp != '\0') {
                fprintf(stderr, "fetch-url: invalid --min-size\n");
                return 1;
            }
            opts.min_size = (uint64_t)v;
        } else if (strcmp(argv[i], "--max-size") == 0 && i + 1 < argc) {
            char *endp = NULL;
            errno = 0;
            unsigned long long v = strtoull(argv[++i], &endp, 10);
            if (errno != 0 || !endp || *endp != '\0') {
                fprintf(stderr, "fetch-url: invalid --max-size\n");
                return 1;
            }
            opts.max_size = (uint64_t)v;
        } else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            char *endp = NULL;
            errno = 0;
            long v = strtol(argv[++i], &endp, 10);
            if (errno != 0 || !endp || *endp != '\0' || v <= 0 || v > 3600) {
                fprintf(stderr, "fetch-url: invalid --timeout (expected 1..3600)\n");
                return 1;
            }
            opts.timeout_sec = (int)v;
        } else if (strcmp(argv[i], "--ca-file") == 0 && i + 1 < argc) {
            opts.ca_file = argv[++i];
        } else if (strcmp(argv[i], "--ca-dir") == 0 && i + 1 < argc) {
            opts.ca_dir = argv[++i];
        } else if (strcmp(argv[i], "--no-curl") == 0) {
            opts.disable_curl = 1;
        } else if (strcmp(argv[i], "--json") == 0) {
            json_out = 1;
        } else {
            fprintf(stderr, "fetch-url: unknown option %s\n", argv[i]);
            return 1;
        }
    }

    if ((opts.out_path && use_stdout) || (!opts.out_path && !use_stdout)) {
        fprintf(stderr, "fetch-url: specify exactly one of --out <path> or --stdout\n");
        return 1;
    }
    if (json_out && use_stdout) {
        fprintf(stderr, "fetch-url: --json cannot be combined with --stdout\n");
        return 1;
    }
    if (opts.max_size > 0 && opts.min_size > opts.max_size) {
        fprintf(stderr, "fetch-url: --min-size cannot exceed --max-size\n");
        return 1;
    }
    if (opts.expected_sha256) {
        uint8_t dummy[32];
        if (pabld_parse_hex_sha256(opts.expected_sha256, dummy) != 0) {
            fprintf(stderr, "fetch-url: invalid --sha256 (expected 64 hex chars)\n");
            return 1;
        }
    }

    pabl_http_fetch_result_t res;
    char err[512] = {0};
    if (pabl_http_fetch_url(&opts, &res, err, sizeof(err)) != 0) {
        fprintf(stderr, "fetch-url: %s\n", err[0] ? err : "download failed");
        return 1;
    }

    if (use_stdout) {
        size_t off = 0;
        while (off < (size_t)res.bytes) {
            ssize_t w = write(STDOUT_FILENO, res.buf + off, (size_t)res.bytes - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                fprintf(stderr, "fetch-url: write stdout failed: %s\n", strerror(errno));
                free(res.buf);
                return 1;
            }
            off += (size_t)w;
        }
        free(res.buf);
        return 0;
    }

    if (json_out) {
        printf("{\"size\":%llu,\"sha256\":", (unsigned long long)res.bytes);
        pabld_print_json_escaped(res.sha256_hex);
        printf(",\"engine\":");
        pabld_print_json_escaped(res.engine);
        printf("}\n");
    } else {
        printf("OK size=%llu sha256=%s engine=%s\n",
               (unsigned long long)res.bytes, res.sha256_hex, res.engine);
    }
    return 0;
}

int pabld_emit_update_hint_json_body(const char *misc_override, int slot)
{
    const pabld_config_t *cfg = pabld_cfg();
    uint32_t run_pabl_code = 0;
    char run_pabl_name[64] = {0};
    pabld_detect_running_pabl_version(&run_pabl_code, run_pabl_name, sizeof(run_pabl_name));

    char mod_ver[64] = {0}, mod_uj[512] = {0};
    uint32_t mod_code = 0;
    pabld_read_module_prop_meta(mod_ver, sizeof(mod_ver), &mod_code, mod_uj, sizeof(mod_uj));

    pabl_update_hint_t hint;
    memset(&hint, 0, sizeof(hint));
    int state = PABL_HINT_STATE_EMPTY;
    char err[256] = {0};
    int io_rc = pabld_read_misc_update_hint_path(misc_override, &hint, &state, err, sizeof(err));

    int valid = (io_rc == 0 && state == PABL_HINT_STATE_VALID);
    int update_active = (valid &&
                         (hint.flags & PABL_UPD_FLAG_ENABLED) != 0U &&
                         hint.latest_pabl_ver_code > run_pabl_code &&
                         hint.dismissed_ver_code < hint.latest_pabl_ver_code);

    int boot_a_pabl = pabld_probe_slot_has_pabl(NULL, "_a", NULL, NULL);
    int boot_b_pabl = pabld_probe_slot_has_pabl(NULL, "_b", NULL, NULL);
    char pinned_pabl_hex[65];
    (void)pabld_read_pinned_pabl_hex(pinned_pabl_hex);

    pabl_misc_cfg_t misc_cfg;
    memset(&misc_cfg, 0, sizeof(misc_cfg));
    int cfg_state = PABL_CFG_STATE_EMPTY;
    char cfg_err[256] = {0};
    int cfg_io_rc = pabld_read_misc_cfg_path(misc_override, &misc_cfg, &cfg_state, cfg_err, sizeof(cfg_err));
    const char *primary_os_str = "unavailable";
    uint32_t oneshot_action = 0U;
    if (cfg_io_rc == 0) {
        if (cfg_state == PABL_CFG_STATE_EMPTY) {
            primary_os_str = "Post-ABL Fastboot (default)";
        } else if (cfg_state == PABL_CFG_STATE_CORRUPT) {
            primary_os_str = "corrupt";
        } else {
            primary_os_str = pabl_primary_boot_name(misc_cfg.primary_boot_esp);
            oneshot_action = misc_cfg.one_shot_action;
        }
    }

    printf("{");
    printf("\"io_ok\":%s,", (io_rc == 0) ? "true" : "false");
    printf("\"state\":%d,", state);
    printf("\"valid\":%s,", valid ? "true" : "false");
    printf("\"update_active\":%s,", update_active ? "true" : "false");
    printf("\"error\":"); pabld_print_json_escaped(err); printf(",");
    printf("\"manifest_url\":"); pabld_print_json_escaped(cfg->update_manifest_url); printf(",");
    printf("\"device_id\":"); pabld_print_json_escaped(cfg->device_id); printf(",");
    printf("\"detected_device\":"); pabld_print_json_escaped(cfg->detected_device); printf(",");
    printf("\"device_model\":"); pabld_print_json_escaped(cfg->device_model); printf(",");
    printf("\"effective_device\":"); pabld_print_json_escaped(cfg->effective_device_key); printf(",");
    printf("\"gpt_hole_count\":0,");
    printf("\"active_slot\":"); pabld_print_json_escaped((slot >= 0) ? pabld_slot_suffix(slot) : "unknown"); printf(",");
    printf("\"boot_a_has_pabl\":%s,", boot_a_pabl ? "true" : "false");
    printf("\"boot_b_has_pabl\":%s,", boot_b_pabl ? "true" : "false");
    printf("\"pinned_pabl_sha256\":"); pabld_print_json_escaped(pinned_pabl_hex); printf(",");
    printf("\"misc_cfg_state\":%d,", (cfg_io_rc == 0) ? cfg_state : PABL_CFG_STATE_CORRUPT);
    printf("\"primary_boot_os\":"); pabld_print_json_escaped(primary_os_str); printf(",");
    printf("\"oneshot_action\":%u,", oneshot_action);
    printf("\"running_pabl_code\":%u,", run_pabl_code);
    printf("\"running_pabl_name\":"); pabld_print_json_escaped(run_pabl_name); printf(",");
    printf("\"module_version\":"); pabld_print_json_escaped(mod_ver); printf(",");
    printf("\"module_version_code\":%u,", mod_code);
    printf("\"module_update_json\":"); pabld_print_json_escaped(mod_uj); printf(",");
    printf("\"flags\":%u,", valid ? hint.flags : 0U);
    printf("\"latest_pabl_code\":%u,", valid ? hint.latest_pabl_ver_code : 0U);
    printf("\"latest_pabl_name\":"); pabld_print_json_escaped(valid ? hint.latest_pabl_ver_name : ""); printf(",");
    printf("\"dismissed_code\":%u,", valid ? hint.dismissed_ver_code : 0U);
    printf("\"latest_mod_code\":%u,", valid ? hint.latest_mod_ver_code : 0U);
    printf("\"latest_mod_name\":"); pabld_print_json_escaped(valid ? hint.latest_mod_ver_name : ""); printf(",");
    printf("\"checked_unix_time\":%u", valid ? hint.checked_unix_time : 0U);
    printf("}");
    return io_rc;
}

int pabld_cmd_update_hint_get(int argc, char **argv)
{
    int json_out = 0;
    const char *misc_override = NULL;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json_out = 1;
        } else if (strcmp(argv[i], "--misc-file") == 0 && i + 1 < argc) {
            misc_override = argv[++i];
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }

    pabld_load_config();
    int slot = pabld_detect_active_slot();
    if (json_out) {
        int io_rc = pabld_emit_update_hint_json_body(misc_override, slot);
        putchar('\n');
        return (io_rc == 0) ? 0 : 1;
    }

    const pabld_config_t *cfg = pabld_cfg();
    uint32_t run_pabl_code = 0;
    char run_pabl_name[64] = {0};
    pabld_detect_running_pabl_version(&run_pabl_code, run_pabl_name, sizeof(run_pabl_name));

    char mod_ver[64] = {0}, mod_uj[512] = {0};
    uint32_t mod_code = 0;
    pabld_read_module_prop_meta(mod_ver, sizeof(mod_ver), &mod_code, mod_uj, sizeof(mod_uj));

    pabl_update_hint_t hint;
    memset(&hint, 0, sizeof(hint));
    int state = PABL_HINT_STATE_EMPTY;
    char err[256] = {0};
    int io_rc = pabld_read_misc_update_hint_path(misc_override, &hint, &state, err, sizeof(err));

    int valid = (io_rc == 0 && state == PABL_HINT_STATE_VALID);
    int update_active = (valid &&
                         (hint.flags & PABL_UPD_FLAG_ENABLED) != 0U &&
                         hint.latest_pabl_ver_code > run_pabl_code &&
                         hint.dismissed_ver_code < hint.latest_pabl_ver_code);

    pabl_misc_cfg_t misc_cfg;
    memset(&misc_cfg, 0, sizeof(misc_cfg));
    int cfg_state = PABL_CFG_STATE_EMPTY;
    char cfg_err[256] = {0};
    int cfg_io_rc = pabld_read_misc_cfg_path(misc_override, &misc_cfg, &cfg_state, cfg_err, sizeof(cfg_err));
    const char *primary_os_str = "unavailable";
    uint32_t oneshot_action = 0U;
    if (cfg_io_rc == 0) {
        if (cfg_state == PABL_CFG_STATE_EMPTY) {
            primary_os_str = "Post-ABL Fastboot (default)";
        } else if (cfg_state == PABL_CFG_STATE_CORRUPT) {
            primary_os_str = "corrupt";
        } else {
            primary_os_str = pabl_primary_boot_name(misc_cfg.primary_boot_esp);
            oneshot_action = misc_cfg.one_shot_action;
        }
    }

    printf("Module Version    : %s (#%u)\n", mod_ver, mod_code);
    printf("Running PABL-FB   : %s (#%u)\n", run_pabl_name, run_pabl_code);
    printf("Primary Boot OS   : %s%s\n", primary_os_str,
           (oneshot_action == PABL_ONESHOT_FASTBOOT_MENU) ? " [one-shot PABL-FB armed]" : "");
    printf("Device Profile    : %s (model=%s, device_id=%s)\n",
           cfg->effective_device_key, cfg->device_model, cfg->device_id);
    printf("Manifest URL      : %s\n", cfg->update_manifest_url);
    if (io_rc != 0) {
        fprintf(stderr, "misc+0x2000 Error : %s\n", err);
        return 1;
    }
    if (state == PABL_HINT_STATE_EMPTY) {
        printf("misc+0x2000 State : EMPTY (no PABU hint)\n");
    } else if (state == PABL_HINT_STATE_CORRUPT) {
        printf("misc+0x2000 State : CORRUPT (%s)\n", err);
    } else {
        printf("misc+0x2000 State : VALID (flags=0x%04x, active=%s)\n",
               hint.flags, update_active ? "YES" : "NO");
        printf("  Latest PABL-FB  : %s (#%u)\n", hint.latest_pabl_ver_name, hint.latest_pabl_ver_code);
        printf("  Dismissed Code  : %u\n", hint.dismissed_ver_code);
        printf("  Latest Module   : %s (#%u)\n", hint.latest_mod_ver_name, hint.latest_mod_ver_code);
        printf("  Checked Time    : %u\n", hint.checked_unix_time);
    }
    return 0;
}

int pabld_cmd_update_hint_set(int argc, char **argv)
{
    uint32_t pabl_code = 0;
    int has_pabl_code = 0;
    const char *pabl_name = NULL;
    uint32_t mod_code = 0;
    int has_mod_code = 0;
    const char *mod_name = NULL;
    int module_upd = -1;
    int enabled = 1;
    int reset_dismiss = 0;
    const char *misc_override = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--pabl-code") == 0 && i + 1 < argc) {
            pabl_code = (uint32_t)strtoul(argv[++i], NULL, 10);
            has_pabl_code = 1;
        } else if (strcmp(argv[i], "--pabl-name") == 0 && i + 1 < argc) {
            pabl_name = argv[++i];
        } else if (strcmp(argv[i], "--mod-code") == 0 && i + 1 < argc) {
            mod_code = (uint32_t)strtoul(argv[++i], NULL, 10);
            has_mod_code = 1;
        } else if (strcmp(argv[i], "--mod-name") == 0 && i + 1 < argc) {
            mod_name = argv[++i];
        } else if (strcmp(argv[i], "--module-upd") == 0 && i + 1 < argc) {
            module_upd = (atoi(argv[++i]) != 0) ? 1 : 0;
        } else if (strcmp(argv[i], "--enabled") == 0 && i + 1 < argc) {
            enabled = (atoi(argv[++i]) != 0) ? 1 : 0;
        } else if (strcmp(argv[i], "--reset-dismiss") == 0) {
            reset_dismiss = 1;
        } else if (strcmp(argv[i], "--misc-file") == 0 && i + 1 < argc) {
            misc_override = argv[++i];
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }

    if (!has_pabl_code || !pabl_name || pabl_validate_ver_name(pabl_name, 0) != 0) {
        fprintf(stderr, "update-hint-set requires valid --pabl-code <u32> and --pabl-name <str>\n");
        return 1;
    }
    if (mod_name && pabl_validate_ver_name(mod_name, 1) != 0) {
        fprintf(stderr, "update-hint-set: invalid --mod-name\n");
        return 1;
    }

    pabl_update_hint_t prev;
    memset(&prev, 0, sizeof(prev));
    int prev_state = PABL_HINT_STATE_EMPTY;
    char err[256] = {0};
    if (pabld_read_misc_update_hint_path(misc_override, &prev, &prev_state, err, sizeof(err)) != 0) {
        fprintf(stderr, "update-hint-set: %s\n", err);
        return 1;
    }

    pabl_update_hint_t next;
    memset(&next, 0, sizeof(next));
    if (prev_state == PABL_HINT_STATE_VALID && !reset_dismiss) {
        next.dismissed_ver_code = prev.dismissed_ver_code;
        next.latest_mod_ver_code = prev.latest_mod_ver_code;
        snprintf(next.latest_mod_ver_name, sizeof(next.latest_mod_ver_name),
                 "%s", prev.latest_mod_ver_name);
    }

    next.flags = enabled ? PABL_UPD_FLAG_ENABLED : 0U;
    if (module_upd > 0 || (module_upd < 0 && prev_state == PABL_HINT_STATE_VALID &&
                           (prev.flags & PABL_UPD_FLAG_MODULE_UPD) != 0U)) {
        next.flags |= PABL_UPD_FLAG_MODULE_UPD;
    }
    next.latest_pabl_ver_code = pabl_code;
    snprintf(next.latest_pabl_ver_name, sizeof(next.latest_pabl_ver_name), "%s", pabl_name);
    if (has_mod_code) {
        next.latest_mod_ver_code = mod_code;
    }
    if (mod_name) {
        snprintf(next.latest_mod_ver_name, sizeof(next.latest_mod_ver_name), "%s", mod_name);
    }
    time_t now = time(NULL);
    next.checked_unix_time = (now > 0) ? (uint32_t)now : 0U;

    if (pabld_write_misc_update_hint_path(misc_override, &next, err, sizeof(err)) != 0) {
        fprintf(stderr, "update-hint-set write failed: %s\n", err);
        return 1;
    }
    if (!misc_override) {
        pabld_update_module_prop_description(NULL);
    }

    pabld_log_msg("INFO", "Updated misc+0x2000 hint: pabl=%s (#%u), mod=%s (#%u), flags=0x%04x, dismissed=%u",
                  next.latest_pabl_ver_name, next.latest_pabl_ver_code,
                  next.latest_mod_ver_name, next.latest_mod_ver_code,
                  next.flags, next.dismissed_ver_code);
    printf("OK: wrote misc+0x2000 hint pabl=%s (#%u)\n",
           next.latest_pabl_ver_name, next.latest_pabl_ver_code);
    return 0;
}

int pabld_cmd_update_hint_dismiss(int argc, char **argv)
{
    uint32_t pabl_code = 0;
    int has_pabl_code = 0;
    const char *misc_override = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--pabl-code") == 0 && i + 1 < argc) {
            pabl_code = (uint32_t)strtoul(argv[++i], NULL, 10);
            has_pabl_code = 1;
        } else if (strcmp(argv[i], "--misc-file") == 0 && i + 1 < argc) {
            misc_override = argv[++i];
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }

    pabl_update_hint_t hint;
    int state = PABL_HINT_STATE_EMPTY;
    char err[256] = {0};
    if (pabld_read_misc_update_hint_path(misc_override, &hint, &state, err, sizeof(err)) != 0) {
        fprintf(stderr, "update-hint-dismiss: %s\n", err);
        return 1;
    }
    if (state != PABL_HINT_STATE_VALID) {
        if (!has_pabl_code) {
            fprintf(stderr, "update-hint-dismiss: no valid hint present (pass --pabl-code <u32>)\n");
            return 1;
        }
        memset(&hint, 0, sizeof(hint));
        hint.flags = PABL_UPD_FLAG_ENABLED;
        hint.latest_pabl_ver_code = pabl_code;
        snprintf(hint.latest_pabl_ver_name, sizeof(hint.latest_pabl_ver_name), "#%u", pabl_code);
    }

    uint32_t target_code = has_pabl_code ? pabl_code : hint.latest_pabl_ver_code;
    if (target_code > hint.dismissed_ver_code) {
        hint.dismissed_ver_code = target_code;
    }
    if (pabld_write_misc_update_hint_path(misc_override, &hint, err, sizeof(err)) != 0) {
        fprintf(stderr, "update-hint-dismiss write failed: %s\n", err);
        return 1;
    }
    if (!misc_override) {
        pabld_update_module_prop_description(NULL);
    }
    pabld_log_msg("INFO", "Dismissed misc+0x2000 PABL-FB update up to #%u", hint.dismissed_ver_code);
    printf("OK: dismissed PABL-FB update #%u\n", hint.dismissed_ver_code);
    return 0;
}

int pabld_cmd_update_hint_clear(int argc, char **argv)
{
    const char *misc_override = NULL;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--misc-file") == 0 && i + 1 < argc) {
            misc_override = argv[++i];
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }
    char err[256] = {0};
    if (pabld_clear_misc_update_hint_path(misc_override, err, sizeof(err)) != 0) {
        fprintf(stderr, "update-hint-clear failed: %s\n", err);
        return 1;
    }
    if (!misc_override) {
        pabld_update_module_prop_description(NULL);
    }
    pabld_log_msg("INFO", "Cleared misc+0x2000 update hint");
    printf("OK: cleared misc+0x2000 update hint\n");
    return 0;
}

int pabld_cmd_sync_rtc_anchor(int argc, char **argv)
{
    int force = 0;
    const char *misc_override = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--force") == 0) {
            force = 1;
        } else if (strcmp(argv[i], "--misc-file") == 0 && i + 1 < argc) {
            misc_override = argv[++i];
        } else {
            fprintf(stderr, "Unknown option: %s\n", argv[i]);
            return 1;
        }
    }

    if (pabld_sync_misc_rtc_anchor(misc_override, force, 0) != 0) {
        fprintf(stderr, "sync-rtc-anchor failed (check /data/adb/pabl_ota/logs/pabld.log)\n");
        return 1;
    }
    printf("OK: synced misc+0x2100 RTC anchor\n");
    return 0;
}

#ifdef __ANDROID__
static int sys_shutdown_props_active(void)
{
    char val[PROP_VALUE_MAX] = {0};
    if (__system_property_get("sys.powerctl", val) > 0 && val[0] != '\0') return 1;
    val[0] = '\0';
    if (__system_property_get("sys.shutdown.requested", val) > 0 && val[0] != '\0') return 1;
    return 0;
}
#endif

static int trigger_android_reboot(char *err, size_t err_sz)
{
#ifdef __ANDROID__
    sync();

    pid_t p1 = fork();
    if (p1 < 0) {
        pabld_log_msg("WARN", "fork() for reboot helper failed (%s), falling back to sys.powerctl=reboot",
                      strerror(errno));
        if (__system_property_set("sys.powerctl", "reboot") != 0) {
            if (err && err_sz) {
                snprintf(err, err_sz, "fork failed and sys.powerctl reboot failed");
            }
            return -1;
        }
        return 0;
    }

    if (p1 == 0) {
        (void)setsid();
        pid_t p2 = fork();
        if (p2 < 0) {
            _exit(1);
        }
        if (p2 > 0) {
            _exit(0);
        }

        int devnull = open("/dev/null", O_RDWR | O_CLOEXEC);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            (void)dup2(devnull, STDOUT_FILENO);
            (void)dup2(devnull, STDERR_FILENO);
            if (devnull > STDERR_FILENO) {
                close(devnull);
            }
        }

        /* Allow caller stdout to flush back to ksu.exec() before shutdown begins. */
        usleep(200000);

        pid_t svc_pid = fork();
        if (svc_pid == 0) {
            execl("/system/bin/svc", "svc", "power", "reboot", (char *)NULL);
            _exit(127);
        }

        if (svc_pid > 0) {
            for (int i = 0; i < 40; i++) {
                if (sys_shutdown_props_active()) {
                    _exit(0);
                }
                int st = 0;
                pid_t w = waitpid(svc_pid, &st, WNOHANG);
                if (w == svc_pid) {
                    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
                        for (int j = 0; j < 15; j++) {
                            if (sys_shutdown_props_active()) {
                                _exit(0);
                            }
                            usleep(100000);
                        }
                    }
                    break;
                }
                usleep(100000);
            }
        }

        pabld_log_kmsg_only("pabld: svc power reboot did not trigger shutdown, falling back to sys.powerctl=reboot\n");
        if (__system_property_set("sys.powerctl", "reboot") != 0) {
            execl("/system/bin/reboot", "reboot", (char *)NULL);
        }
        _exit(0);
    }

    int st1 = 0;
    while (waitpid(p1, &st1, 0) < 0 && errno == EINTR) {
    }
    return 0;
#else
    if (err && err_sz) {
        snprintf(err, err_sz, "reboot unsupported on non-Android host (use --no-reboot)");
    }
    return -1;
#endif
}

int pabld_cmd_reboot_pabl(int argc, char **argv)
{
    int no_reboot = 0;
    int force = 0;
    const char *misc_override = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--no-reboot") == 0) {
            no_reboot = 1;
        } else if (strcmp(argv[i], "--force") == 0) {
            force = 1;
        } else if (strcmp(argv[i], "--misc-file") == 0 && i + 1 < argc) {
            misc_override = argv[++i];
            no_reboot = 1;
        } else {
            fprintf(stderr, "Usage: %s reboot-pabl [--no-reboot] [--force] [--misc-file <path>]\n", argv[0]);
            return 1;
        }
    }

    if (!force && !misc_override) {
        int slot = pabld_detect_active_slot();
        int has_pabl = 0;
        if (slot >= 0) {
            has_pabl = pabld_probe_slot_has_pabl(NULL, pabld_slot_suffix(slot), NULL, NULL);
        } else {
            has_pabl = pabld_probe_slot_has_pabl(NULL, "_a", NULL, NULL) ||
                       pabld_probe_slot_has_pabl(NULL, "_b", NULL, NULL);
        }
        if (!has_pabl) {
            fprintf(stderr,
                    "reboot-pabl: active slot (%s) does not host PABL-FB (pass --force to override)\n",
                    (slot >= 0) ? pabld_slot_suffix(slot) : "unknown");
            return 1;
        }
    }

    pabl_misc_cfg_t cfg;
    char err[256] = {0};
    if (pabld_arm_misc_oneshot_pabl_path(misc_override, &cfg, err, sizeof(err)) != 0) {
        fprintf(stderr, "reboot-pabl: failed to arm misc+0x1000 flag: %s\n", err);
        return 1;
    }

    const char *primary_name = pabl_primary_boot_name(cfg.primary_boot_esp);
    if (!misc_override) {
        pabld_log_msg("INFO", "Armed misc+0x1000 one-shot PABL-FB flag (primary_boot_os=%s, no_reboot=%d)",
                      primary_name, no_reboot);
    }

    if (no_reboot) {
        printf("OK: armed misc+0x1000 one-shot PABL-FB flag (primary_boot_os=%s, reboot skipped)\n",
               primary_name);
        return 0;
    }

    printf("OK: armed misc+0x1000 one-shot PABL-FB flag (primary_boot_os=%s); rebooting...\n",
           primary_name);
    fflush(stdout);

    if (trigger_android_reboot(err, sizeof(err)) != 0) {
        fprintf(stderr, "reboot-pabl: armed flag, but reboot failed: %s\n", err);
        return 1;
    }
    return 0;
}
