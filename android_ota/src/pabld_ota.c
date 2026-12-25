#define _GNU_SOURCE
#include "pabld_ota.h"
#include "noavb_vbh_capture.h"
#include "pabld_baseline.h"
#include "pabld_config.h"
#include "pabld_misc_ops.h"
#include "pabld_util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/mount.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

static int g_active_slot = -1; /* 0 = _a, 1 = _b */
static shadow_loop_t g_loops[MAX_SHADOW_LOOPS];
static size_t g_loop_count = 0;
static int g_holes_ready = 0;
static char g_lun4_dev[PATH_MAX] = {0};
static pthread_mutex_t g_ota_status_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_mig_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t g_mig_active = 0;

int pabld_ota_get_active_slot(void)
{
    return g_active_slot;
}

void pabld_ota_set_active_slot(int slot)
{
    g_active_slot = slot;
}

size_t pabld_ota_get_loop_count(void)
{
    pthread_mutex_lock(&g_ota_status_lock);
    size_t cnt = g_loop_count;
    pthread_mutex_unlock(&g_ota_status_lock);
    return cnt;
}

void pabld_ota_get_shadow_status(int *out_holes_ready, size_t *out_loop_count,
                                 char *out_lun4, size_t lun4_sz)
{
    pthread_mutex_lock(&g_ota_status_lock);
    if (out_holes_ready) *out_holes_ready = g_holes_ready;
    if (out_loop_count) *out_loop_count = g_loop_count;
    if (out_lun4 && lun4_sz > 0) {
        snprintf(out_lun4, lun4_sz, "%s", g_lun4_dev[0] ? g_lun4_dev : "unknown");
    }
    pthread_mutex_unlock(&g_ota_status_lock);
}

static void detach_stale_loops(void)
{
    for (size_t i = 0; i < g_loop_count && i < MAX_SHADOW_LOOPS; i++) {
        if (strncmp(g_loops[i].loop_dev, "/dev/block/loop", 15) == 0) {
            int lfd = open(g_loops[i].loop_dev, O_RDONLY | O_CLOEXEC);
            if (lfd >= 0) {
                (void)ioctl(lfd, LOOP_CLR_FD, 0);
                close(lfd);
            }
        }
    }
    pthread_mutex_lock(&g_ota_status_lock);
    g_loop_count = 0;
    pthread_mutex_unlock(&g_ota_status_lock);

    FILE *fp = fopen(PABL_LOOPS_STATE_PATH, "r");
    if (fp) {
        char line[128];
        while (fgets(line, sizeof(line), fp)) {
            char *dev = pabld_trim_ws(line);
            if (strncmp(dev, "/dev/block/loop", 15) == 0) {
                int lfd = open(dev, O_RDONLY | O_CLOEXEC);
                if (lfd >= 0) {
                    (void)ioctl(lfd, LOOP_CLR_FD, 0);
                    close(lfd);
                }
            }
        }
        fclose(fp);
    }
    unlink(PABL_LOOPS_STATE_PATH);
}

static void save_loops_state(void)
{
    int fd = open(PABL_LOOPS_STATE_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    for (size_t i = 0; i < g_loop_count; i++) {
        dprintf(fd, "%s\n", g_loops[i].loop_dev);
    }
    close(fd);
}

static int ensure_loop_node(int nr, const char *loop_dev)
{
    for (int i = 0; i < 100; i++) {
        if (access(loop_dev, F_OK) == 0) {
            return 0;
        }
        usleep(20000); /* wait up to 2s for ueventd */
    }

    char sys_dev[128];
    snprintf(sys_dev, sizeof(sys_dev), "/sys/class/block/loop%d/dev", nr);
    FILE *fp = fopen(sys_dev, "r");
    if (!fp) {
        pabld_log_msg("ERROR", "loop node %s missing and %s unreadable: %s",
                      loop_dev, sys_dev, strerror(errno));
        return -1;
    }
    unsigned int maj = 0, min = 0;
    int scanned = fscanf(fp, "%u:%u", &maj, &min);
    fclose(fp);
    if (scanned != 2) {
        pabld_log_msg("ERROR", "failed parsing %s", sys_dev);
        return -1;
    }
    if (mknod(loop_dev, S_IFBLK | 0600, makedev(maj, min)) != 0 && errno != EEXIST) {
        pabld_log_msg("ERROR", "mknod %s (%u:%u) failed: %s", loop_dev, maj, min, strerror(errno));
        return -1;
    }
    pabld_log_msg("INFO", "Created missing loop node %s (%u:%u) via sysfs", loop_dev, maj, min);
    return 0;
}

static int attach_loop_device(const char *backing_path, int readonly, const char *selinux_ctx,
                              int *out_loop_nr, char *out_loop_dev, size_t out_sz)
{
    int nr = -1;
    int bfd = -1;
    int lfd = -1;
    int attached = 0;

    /* Label loop backing file as stock media_rw_data_file so kernel loop kworker
     * (u:r:kernel:s0) uses built-in AOSP file permissions without adb_data_file sepolicy rules. */
    (void)lsetxattr(backing_path, "security.selinux", SELINUX_CTX_LOOP_BACKING,
                    strlen(SELINUX_CTX_LOOP_BACKING) + 1, 0);

    for (int attempt = 0; attempt < 8; attempt++) {
        int ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
        if (ctl < 0) {
            pabld_log_msg("ERROR", "open /dev/loop-control failed: %s", strerror(errno));
            return -1;
        }

        nr = ioctl(ctl, LOOP_CTL_GET_FREE);
        close(ctl);
        if (nr < 0) {
            pabld_log_msg("ERROR", "LOOP_CTL_GET_FREE failed: %s", strerror(errno));
            return -1;
        }

        snprintf(out_loop_dev, out_sz, "/dev/block/loop%d", nr);
        if (ensure_loop_node(nr, out_loop_dev) != 0) {
            return -1;
        }

        bfd = open(backing_path, (readonly ? O_RDONLY : O_RDWR) | O_CLOEXEC);
        if (bfd < 0) {
            pabld_log_msg("ERROR", "open backing %s failed: %s", backing_path, strerror(errno));
            return -1;
        }
        lfd = open(out_loop_dev, (readonly ? O_RDONLY : O_RDWR) | O_CLOEXEC);
        if (lfd < 0) {
            close(bfd);
            pabld_log_msg("ERROR", "open %s failed: %s", out_loop_dev, strerror(errno));
            return -1;
        }

        if (ioctl(lfd, LOOP_SET_FD, bfd) == 0) {
            attached = 1;
            break;
        }

        int serr = errno;
        close(lfd);
        close(bfd);
        lfd = -1;
        bfd = -1;

        if ((serr == EBUSY || serr == EAGAIN) && attempt < 7) {
            pabld_log_msg("WARN", "LOOP_SET_FD %s -> %s returned %s (attempt %d/8), retrying",
                          out_loop_dev, backing_path, strerror(serr), attempt + 1);
            usleep(50000);
            continue;
        }
        pabld_log_msg("ERROR", "LOOP_SET_FD %s -> %s failed: %s",
                      out_loop_dev, backing_path, strerror(serr));
        return -1;
    }

    if (!attached) {
        return -1;
    }

    struct loop_info64 li;
    memset(&li, 0, sizeof(li));
    li.lo_flags = readonly ? LO_FLAGS_READ_ONLY : 0;
    snprintf((char *)li.lo_file_name, LO_NAME_SIZE, "%s", backing_path);
    if (ioctl(lfd, LOOP_SET_STATUS64, &li) != 0) {
        pabld_log_msg("WARN", "LOOP_SET_STATUS64 on %s failed: %s", out_loop_dev, strerror(errno));
    }
    if (ioctl(lfd, LOOP_SET_BLOCK_SIZE, (unsigned long)PABL_SECTOR_SIZE) != 0) {
        pabld_log_msg("WARN", "LOOP_SET_BLOCK_SIZE(4096) on %s failed: %s",
                      out_loop_dev, strerror(errno));
    }

    close(lfd);
    close(bfd);

    if (selinux_ctx && selinux_ctx[0]) {
        if (lsetxattr(out_loop_dev, "security.selinux", selinux_ctx, strlen(selinux_ctx) + 1, 0) != 0) {
            pabld_log_msg("WARN", "lsetxattr(%s, %s) failed: %s",
                          out_loop_dev, selinux_ctx, strerror(errno));
        }
    }

    int pfd = open(out_loop_dev, O_RDONLY | O_CLOEXEC);
    uint8_t probe_buf[4096];
    ssize_t pr = -1;
    int probe_errno = errno;
    if (pfd >= 0) {
        (void)ioctl(pfd, BLKFLSBUF, 0);
        pr = pread(pfd, probe_buf, sizeof(probe_buf), 0);
        probe_errno = errno;
        if (pr <= 0) {
            (void)ioctl(pfd, LOOP_CLR_FD, 0);
        }
        close(pfd);
    }
    if (pr <= 0) {
        pabld_log_msg("ERROR", "loop readback probe failed on %s (%s): %s (check kernel sepolicy for loop backing file)",
                      out_loop_dev, backing_path, strerror(probe_errno));
        return -1;
    }

    *out_loop_nr = nr;
    return 0;
}

int pabld_read_src_boot_meta_at(const char *meta_path,
                                char *out_slot, size_t slot_sz,
                                char *out_fp_hex, size_t fp_sz,
                                uint64_t *out_orig_part_sz, uint32_t *out_payload_crc,
                                uint64_t *out_cache_size, uint64_t *out_cache_ino,
                                long long *out_mtime_sec, long long *out_mtime_nsec,
                                char *out_stock_sha, size_t sha_sz)
{
    if (out_slot && slot_sz) out_slot[0] = '\0';
    if (out_fp_hex && fp_sz) out_fp_hex[0] = '\0';
    if (out_stock_sha && sha_sz) out_stock_sha[0] = '\0';
    if (out_orig_part_sz) *out_orig_part_sz = 0;
    if (out_payload_crc) *out_payload_crc = 0;
    if (out_cache_size) *out_cache_size = 0;
    if (out_cache_ino) *out_cache_ino = 0;
    if (out_mtime_sec) *out_mtime_sec = 0;
    if (out_mtime_nsec) *out_mtime_nsec = 0;

    const char *mpath = (meta_path && meta_path[0]) ? meta_path : PABL_SRC_BOOT_META_PATH;
    FILE *fp = fopen(mpath, "r");
    if (!fp) return -1;

    char line[256];
    while (fgets(line, sizeof(line), fp)) {
        char *s = pabld_trim_ws(line);
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = pabld_trim_ws(s);
        char *v = pabld_trim_ws(eq + 1);
        if (strcmp(k, "slot") == 0 && out_slot) snprintf(out_slot, slot_sz, "%s", v);
        else if (strcmp(k, "phys_fp") == 0 && out_fp_hex) snprintf(out_fp_hex, fp_sz, "%s", v);
        else if (strcmp(k, "orig_partition_size") == 0 && out_orig_part_sz) *out_orig_part_sz = strtoull(v, NULL, 10);
        else if (strcmp(k, "payload_crc32") == 0 && out_payload_crc) *out_payload_crc = (uint32_t)strtoul(v, NULL, 16);
        else if (strcmp(k, "cache_size") == 0 && out_cache_size) *out_cache_size = strtoull(v, NULL, 10);
        else if (strcmp(k, "cache_ino") == 0 && out_cache_ino) *out_cache_ino = strtoull(v, NULL, 10);
        else if (strcmp(k, "cache_mtime_sec") == 0 && out_mtime_sec) *out_mtime_sec = strtoll(v, NULL, 10);
        else if (strcmp(k, "cache_mtime_nsec") == 0 && out_mtime_nsec) *out_mtime_nsec = strtoll(v, NULL, 10);
        else if (strcmp(k, "stock_sha256") == 0 && out_stock_sha) snprintf(out_stock_sha, sha_sz, "%s", v);
    }
    fclose(fp);
    return (out_slot && out_slot[0] && out_fp_hex && out_fp_hex[0]) ? 0 : -1;
}

static int try_reuse_cached_src_boot(int phys_fd, const char *backing_path,
                                     pabl_trailing_boot_meta_t *out_meta,
                                     char out_fp_hex[65], int *out_have_fast)
{
    *out_have_fast = 0;
    if (out_fp_hex) out_fp_hex[0] = '\0';
    if (phys_fd < 0) return 0;

    pabl_trailing_boot_meta_t meta;
    uint8_t phys_fp[32];
    char fast_err[256] = {0};
    if (pabl_read_phys_boot_meta_fast(phys_fd, &meta, phys_fp, fast_err, sizeof(fast_err)) != 0) {
        return 0;
    }
    if (out_meta) *out_meta = meta;
    pabl_sha256_hex(phys_fp, out_fp_hex);
    *out_have_fast = 1;

    struct stat st;
    if (stat(backing_path, &st) != 0 || !S_ISREG(st.st_mode)) {
        return 0;
    }

    char m_slot[32], m_fp[65], m_stock_sha[65];
    uint64_t m_orig_sz = 0, m_cache_sz = 0, m_ino = 0;
    uint32_t m_crc = 0;
    long long m_sec = 0, m_nsec = 0;
    if (pabld_read_src_boot_meta_at(PABL_SRC_BOOT_META_PATH,
                                    m_slot, sizeof(m_slot), m_fp, sizeof(m_fp),
                                    &m_orig_sz, &m_crc, &m_cache_sz, &m_ino,
                                    &m_sec, &m_nsec, m_stock_sha, sizeof(m_stock_sha)) != 0) {
        return 0;
    }

    if (strcmp(m_slot, pabld_slot_suffix(g_active_slot)) != 0 ||
        strcmp(m_fp, out_fp_hex) != 0 ||
        m_orig_sz != meta.orig_partition_size ||
        m_crc != meta.payload_crc32 ||
        (uint64_t)st.st_size != meta.orig_partition_size ||
        m_cache_sz != (uint64_t)st.st_size ||
        m_ino != (uint64_t)st.st_ino ||
        m_sec != (long long)st.st_mtim.tv_sec ||
        m_nsec != (long long)st.st_mtim.tv_nsec) {
        return 0;
    }

    pabld_log_msg("INFO", "Reusing cached lossless stock boot%s (sha256=%s)",
                  pabld_slot_suffix(g_active_slot), m_stock_sha[0] ? m_stock_sha : "cached");
    return 1;
}

static int setup_shadow_devices(void)
{
    const pabld_config_t *cfg = pabld_cfg();
    detach_stale_loops();

    if (cfg->gpt_holes_config_error) {
        pabld_log_msg("ERROR", "invalid gpt_holes config: %s", cfg->gpt_holes_config_err);
        return -1;
    }

    if (cfg->gpt_hole_count > 0) {
        char lun4_dev[PATH_MAX] = {0};
        uint64_t lun4_sz = 0;
        char lun4_err[256] = {0};
        if (pabld_resolve_lun4_dev(cfg->gpt_holes, cfg->gpt_hole_count,
                                   lun4_dev, sizeof(lun4_dev), &lun4_sz,
                                   lun4_err, sizeof(lun4_err)) != 0) {
            pabld_log_msg("ERROR", "resolve LUN4 failed: %s", lun4_err);
            return -1;
        }
        pthread_mutex_lock(&g_ota_status_lock);
        snprintf(g_lun4_dev, sizeof(g_lun4_dev), "%s", lun4_dev);
        pthread_mutex_unlock(&g_ota_status_lock);
        pabld_log_msg("INFO", "Resolved LUN4 whole-disk device: %s (%llu B, holes=%zu)",
                      lun4_dev, (unsigned long long)lun4_sz, cfg->gpt_hole_count);

        int sde_fd = open(lun4_dev, O_RDONLY | O_CLOEXEC);
        if (sde_fd < 0) {
            pabld_log_msg("ERROR", "open %s failed: %s", lun4_dev, strerror(errno));
            return -1;
        }

        /* 1. Setup RW loops for configured GPT hole partitions */
        for (size_t i = 0; i < cfg->gpt_hole_count && g_loop_count < MAX_SHADOW_LOOPS; i++) {
            const pabl_gpt_hole_def_t *h = &cfg->gpt_holes[i];
            shadow_loop_t *sl = &g_loops[g_loop_count];
            memset(sl, 0, sizeof(*sl));
            snprintf(sl->byname_name, sizeof(sl->byname_name), "%s", h->name);
            snprintf(sl->backing_path, sizeof(sl->backing_path), "%s/hole_%s.img", PABL_WORK_DIR, h->name);
            snprintf(sl->selinux_ctx, sizeof(sl->selinux_ctx), "%s", h->selinux_ctx);
            sl->is_hole = 1;
            sl->hole_index = i;

            int bfd = open(sl->backing_path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
            if (bfd < 0) {
                close(sde_fd);
                pabld_log_msg("ERROR", "create %s failed: %s", sl->backing_path, strerror(errno));
                return -1;
            }
            uint64_t off = h->first_lba * PABL_SECTOR_SIZE;
            uint64_t byte_len = h->num_lbas * PABL_SECTOR_SIZE;
            if (pabld_copy_fd_region(sde_fd, off, bfd, 0, byte_len) != 0) {
                int cerr = errno;
                close(bfd);
                close(sde_fd);
                pabld_log_msg("ERROR",
                              "failed seeding GPT hole %s: copy from %s (off=%llu len=%llu disk_sz=%llu) failed: %s",
                              h->name, lun4_dev, (unsigned long long)off,
                              (unsigned long long)byte_len, (unsigned long long)lun4_sz,
                              (cerr == ENODATA) ? "unexpected EOF" : strerror(cerr));
                return -1;
            }
            if (fsync(bfd) != 0) {
                int ferr = errno;
                close(bfd);
                close(sde_fd);
                pabld_log_msg("ERROR", "failed seeding GPT hole %s: fsync %s failed: %s",
                              h->name, sl->backing_path, strerror(ferr));
                return -1;
            }
            if (pabl_sha256_fd(bfd, 0, byte_len, sl->init_sha256) != 0) {
                int herr = errno;
                close(bfd);
                close(sde_fd);
                pabld_log_msg("ERROR", "failed seeding GPT hole %s: sha256 %s failed: %s",
                              h->name, sl->backing_path, strerror(herr));
                return -1;
            }
            close(bfd);

            if (attach_loop_device(sl->backing_path, 0, sl->selinux_ctx,
                                   &sl->loop_nr, sl->loop_dev, sizeof(sl->loop_dev)) != 0) {
                close(sde_fd);
                return -1;
            }
            pabld_log_msg("INFO", "GPT hole shadow: %s -> %s (LBA %llu..%llu)",
                          sl->byname_name, sl->loop_dev,
                          (unsigned long long)h->first_lba,
                          (unsigned long long)(h->first_lba + h->num_lbas - 1));
            pthread_mutex_lock(&g_ota_status_lock);
            g_loop_count++;
            pthread_mutex_unlock(&g_ota_status_lock);
        }
        close(sde_fd);
    } else {
        pthread_mutex_lock(&g_ota_status_lock);
        snprintf(g_lun4_dev, sizeof(g_lun4_dev), "none");
        pthread_mutex_unlock(&g_ota_status_lock);
        pabld_log_msg("INFO", "No GPT holes configured (device=%s, spec=%s); skipping LUN4 hole shadow loops",
                      cfg->effective_device_key, cfg->gpt_holes_spec);
    }

    /* 2. Setup RO shadow for active slot boot_<active> */
    {
        char boot_part[32];
        snprintf(boot_part, sizeof(boot_part), "boot%s", pabld_slot_suffix(g_active_slot));
        char boot_dev[PATH_MAX];
        if (pabld_resolve_real_part_dev(boot_part, boot_dev, sizeof(boot_dev)) == 0) {
            shadow_loop_t *sl = &g_loops[g_loop_count];
            memset(sl, 0, sizeof(*sl));
            snprintf(sl->byname_name, sizeof(sl->byname_name), "%s", boot_part);
            snprintf(sl->backing_path, sizeof(sl->backing_path), "%s/src_boot.img", PABL_WORK_DIR);
            snprintf(sl->selinux_ctx, sizeof(sl->selinux_ctx), "%s", SELINUX_CTX_BOOT_BLK);

            int phys_fd = open(boot_dev, O_RDONLY | O_CLOEXEC);
            pabl_trailing_boot_meta_t fast_meta;
            char fast_fp_hex[65];
            int have_fast = 0;
            int ok = try_reuse_cached_src_boot(phys_fd, sl->backing_path,
                                               &fast_meta, fast_fp_hex, &have_fast);
            if (!ok) {
                char tmp_path[PATH_MAX];
                snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", sl->backing_path);
                int out_fd = open(tmp_path, O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
                char err[256] = {0};
                if (phys_fd >= 0 && out_fd >= 0) {
                    uint8_t sha[32];
                    if (pabl_reconstruct_stock_boot_fd(phys_fd, out_fd, sha, err, sizeof(err)) == 0) {
                        close(out_fd);
                        out_fd = -1;
                        if (rename(tmp_path, sl->backing_path) == 0) {
                            char hex[65];
                            pabl_sha256_hex(sha, hex);
                            pabld_log_msg("INFO", "Lossless stock %s reconstructed cleanly (sha256=%s)",
                                          boot_part, hex);
                            ok = 1;
                            if (have_fast) {
                                struct stat st;
                                if (stat(sl->backing_path, &st) == 0) {
                                    (void)pabld_write_kv_meta(
                                        PABL_SRC_BOOT_META_PATH,
                                        "slot=%s\nphys_fp=%s\norig_partition_size=%llu\n"
                                        "payload_crc32=0x%08x\ncache_size=%llu\ncache_ino=%llu\n"
                                        "cache_mtime_sec=%lld\ncache_mtime_nsec=%lld\nstock_sha256=%s\n",
                                        pabld_slot_suffix(g_active_slot),
                                        fast_fp_hex,
                                        (unsigned long long)fast_meta.orig_partition_size,
                                        fast_meta.payload_crc32,
                                        (unsigned long long)st.st_size,
                                        (unsigned long long)st.st_ino,
                                        (long long)st.st_mtim.tv_sec,
                                        (long long)st.st_mtim.tv_nsec,
                                        hex);
                                }
                            } else {
                                unlink(PABL_SRC_BOOT_META_PATH);
                            }
                        } else {
                            pabld_log_msg("WARN", "Rename %s -> %s failed: %s",
                                          tmp_path, sl->backing_path, strerror(errno));
                            unlink(tmp_path);
                        }
                    } else {
                        pabld_log_msg("WARN", "Reconstruct %s failed (%s), checking stock fallback",
                                      boot_part, err);
                    }
                }
                if (out_fd >= 0) close(out_fd);
                if (!ok) {
                    unlink(tmp_path);
                    unlink(PABL_SRC_BOOT_META_PATH);
                }
            }
            if (phys_fd >= 0) close(phys_fd);

            if (!ok) {
                char fb[PATH_MAX];
                snprintf(fb, sizeof(fb), "%s/%s/boot.img", PABL_STOCK_DIR, pabld_slot_name(g_active_slot));
                if (access(fb, R_OK) == 0) {
                    snprintf(sl->backing_path, sizeof(sl->backing_path), "%s", fb);
                    ok = 1;
                    pabld_log_msg("INFO", "Using stock fallback %s for %s", fb, boot_part);
                }
            }
            if (ok && g_loop_count < MAX_SHADOW_LOOPS) {
                if (attach_loop_device(sl->backing_path, 1, sl->selinux_ctx,
                                       &sl->loop_nr, sl->loop_dev, sizeof(sl->loop_dev)) == 0) {
                    pabld_log_msg("INFO", "Active boot RO shadow: %s -> %s",
                                  sl->byname_name, sl->loop_dev);
                    pthread_mutex_lock(&g_ota_status_lock);
                    g_loop_count++;
                    pthread_mutex_unlock(&g_ota_status_lock);
                }
            }
        }
    }

    /* 3. Setup RO shadows for pinned partitions on active slot independently per partition */
    for (size_t i = 0; i < cfg->pinned_count && g_loop_count < MAX_SHADOW_LOOPS; i++) {
        const pinned_part_cfg_t *pc = &cfg->pinned[i];
        char clean_reason[128] = {0};
        if (!pabld_is_single_pinned_stock_clean(g_active_slot, pc->part_base,
                                                clean_reason, sizeof(clean_reason))) {
            pabld_log_msg("WARN", "Active slot %s stock %s not CLEAN (%s); skipping RO shadow for %s "
                          "(Full OTA ready; Incremental OTA requires clean baseline)",
                          pabld_slot_suffix(g_active_slot), pc->part_base, clean_reason, pc->part_base);
            continue;
        }
        char part_slot[64];
        snprintf(part_slot, sizeof(part_slot), "%s%s", pc->part_base, pabld_slot_suffix(g_active_slot));
        char stock_path[PATH_MAX];
        snprintf(stock_path, sizeof(stock_path), "%s/%s/%s.img",
                 PABL_STOCK_DIR, pabld_slot_name(g_active_slot), pc->part_base);
        shadow_loop_t *sl = &g_loops[g_loop_count];
        memset(sl, 0, sizeof(*sl));
        snprintf(sl->byname_name, sizeof(sl->byname_name), "%s", part_slot);
        snprintf(sl->backing_path, sizeof(sl->backing_path), "%s", stock_path);
        pabld_resolve_part_selinux_ctx(pc->part_base, g_active_slot,
                                       sl->selinux_ctx, sizeof(sl->selinux_ctx));
        if (attach_loop_device(sl->backing_path, 1, sl->selinux_ctx,
                               &sl->loop_nr, sl->loop_dev, sizeof(sl->loop_dev)) == 0) {
            pabld_log_msg("INFO", "Active pinned RO shadow: %s -> %s (%s, ctx=%s)",
                          sl->byname_name, sl->loop_dev, clean_reason, sl->selinux_ctx);
            pthread_mutex_lock(&g_ota_status_lock);
            g_loop_count++;
            pthread_mutex_unlock(&g_ota_status_lock);
        }
    }

    /* 4. Dispatch shadow_prepare plugins (including built-in ksud_init_boot and user RO shadows) */
    {
        const pabl_plugin_paths_t *pp = pabld_plugin_paths();
        pabl_plugin_exec_ctx_t pctx;
        pabld_build_plugin_exec_ctx(&pctx, PABL_EVT_SHADOW_PREPARE, g_active_slot,
                                    1 - g_active_slot, PABL_SHADOW_PREP_BUDGET_MS);
        pabl_event_result_t ev_res;
        (void)pabl_event_dispatch_sync(pp, &pctx, NULL, &ev_res);

        for (size_t i = 0; i < ev_res.shadow_count && g_loop_count < MAX_SHADOW_LOOPS; i++) {
            const pabl_plugin_shadow_req_t *sr = &ev_res.shadows[i];
            char part_slot[64];
            snprintf(part_slot, sizeof(part_slot), "%s%s",
                     sr->part_base, pabld_slot_suffix(g_active_slot));

            int conflict = 0;
            for (size_t k = 0; k < g_loop_count; k++) {
                if (strcmp(g_loops[k].byname_name, part_slot) == 0) {
                    pabld_log_msg("WARN", "Plugin[%s] shadow %s conflicts with existing loop %s; skipping",
                                  sr->plugin_id, part_slot, g_loops[k].loop_dev);
                    conflict = 1;
                    break;
                }
            }
            if (conflict) continue;

            uint8_t s_sha[32];
            char serr[128] = {0};
            if (access(sr->backing_path, R_OK) != 0 ||
                pabld_verify_optional_sha256_sidecar(sr->backing_path, s_sha, serr, sizeof(serr)) != 0) {
                pabld_log_msg("WARN", "Plugin[%s] shadow %s failed backing check (%s); skipping",
                              sr->plugin_id, part_slot, serr[0] ? serr : strerror(errno));
                continue;
            }

            shadow_loop_t *sl = &g_loops[g_loop_count];
            memset(sl, 0, sizeof(*sl));
            snprintf(sl->byname_name, sizeof(sl->byname_name), "%s", part_slot);
            snprintf(sl->backing_path, sizeof(sl->backing_path), "%s", sr->backing_path);
            if (sr->selinux_ctx[0]) {
                snprintf(sl->selinux_ctx, sizeof(sl->selinux_ctx), "%s", sr->selinux_ctx);
            } else {
                pabld_resolve_part_selinux_ctx(sr->part_base, g_active_slot,
                                               sl->selinux_ctx, sizeof(sl->selinux_ctx));
            }
            if (attach_loop_device(sl->backing_path, 1, sl->selinux_ctx,
                                   &sl->loop_nr, sl->loop_dev, sizeof(sl->loop_dev)) == 0) {
                pabld_log_msg("INFO", "Plugin[%s] RO shadow: %s -> %s (ctx=%s)",
                              sr->plugin_id, sl->byname_name, sl->loop_dev, sl->selinux_ctx);
                pthread_mutex_lock(&g_ota_status_lock);
                g_loop_count++;
                pthread_mutex_unlock(&g_ota_status_lock);
            }
        }
    }

    save_loops_state();
    return 0;
}

size_t pabld_snapshot_byname_symlinks(const char *dir_path, symlink_ent_t *ents, size_t max_ents)
{
    if (!dir_path || !ents || max_ents == 0) return 0;
    DIR *d = opendir(dir_path);
    if (!d) return 0;
    size_t cnt = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && cnt < max_ents) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
        char tgt[PATH_MAX];
        ssize_t n = readlink(full, tgt, sizeof(tgt) - 1);
        if (n > 0) {
            tgt[n] = '\0';
            snprintf(ents[cnt].name, sizeof(ents[cnt].name), "%s", de->d_name);
            snprintf(ents[cnt].target, sizeof(ents[cnt].target), "%s", tgt);
            cnt++;
        }
    }
    closedir(d);
    return cnt;
}

int pabld_inject_ns_mount(const char *dir_path, const symlink_ent_t *ents, size_t ent_cnt)
{
    if (access(dir_path, F_OK) != 0) return 0;
    if (mount("tmpfs", dir_path, "tmpfs", MS_NOSUID | MS_NODEV, "size=2M,mode=0755") != 0) {
        return -1;
    }

    for (size_t i = 0; i < ent_cnt; i++) {
        char link_p[PATH_MAX];
        snprintf(link_p, sizeof(link_p), "%s/%s", dir_path, ents[i].name);
        if (symlink(ents[i].target, link_p) == 0) {
            (void)lsetxattr(link_p, "security.selinux", SELINUX_CTX_LNK, sizeof(SELINUX_CTX_LNK), 0);
        }
    }

    for (size_t i = 0; i < g_loop_count; i++) {
        char link_p[PATH_MAX];
        snprintf(link_p, sizeof(link_p), "%s/%s", dir_path, g_loops[i].byname_name);
        unlink(link_p);
        if (symlink(g_loops[i].loop_dev, link_p) != 0) {
            return -1;
        }
        (void)lsetxattr(link_p, "security.selinux", SELINUX_CTX_LNK, sizeof(SELINUX_CTX_LNK), 0);
    }
    return 0;
}

int pabld_ota_init_on_daemon_start(int active_slot)
{
    g_active_slot = active_slot;
    pthread_mutex_lock(&g_ota_status_lock);
    g_holes_ready = 0;
    g_lun4_dev[0] = '\0';
    pthread_mutex_unlock(&g_ota_status_lock);

    if (setup_shadow_devices() != 0) {
        pabld_log_msg("ERROR", "setup_shadow_devices failed; continuing socket listener for update_engine hook (MIGRATE fail-closed)");
        pabld_record_last_error("shadow loop setup failed");
        pabld_update_module_prop_description(NULL);
        return -1;
    }

    pthread_mutex_lock(&g_ota_status_lock);
    g_holes_ready = 1;
    pthread_mutex_unlock(&g_ota_status_lock);
    pabld_clear_last_error();
    pabld_update_module_prop_description(NULL);
    return 0;
}

void pabld_ota_shutdown_cleanup(void)
{
    pthread_mutex_lock(&g_mig_lock);
    detach_stale_loops();
    pthread_mutex_unlock(&g_mig_lock);
}

static int check_dirty_gpt_holes_locked(char *reason, size_t reason_sz)
{
    const pabld_config_t *cfg = pabld_cfg();
    for (size_t i = 0; i < g_loop_count; i++) {
        shadow_loop_t *sl = &g_loops[i];
        if (!sl->is_hole) continue;
        if (sl->hole_index >= cfg->gpt_hole_count) continue;
        const pabl_gpt_hole_def_t *h = &cfg->gpt_holes[sl->hole_index];
        uint64_t byte_len = h->num_lbas * PABL_SECTOR_SIZE;

        if (sl->loop_dev[0] != '\0') {
            int lfd = open(sl->loop_dev, O_RDONLY | O_CLOEXEC);
            if (lfd >= 0) {
                (void)ioctl(lfd, BLKFLSBUF, 0);
                close(lfd);
            }
        }
        int bfd = open(sl->backing_path, O_RDONLY | O_CLOEXEC);
        if (bfd < 0) {
            if (reason && reason_sz) {
                snprintf(reason, reason_sz, "dirty_gpt_hole:%s", sl->byname_name);
            }
            return 1;
        }
        uint8_t cur_sha[32];
        int hrc = pabl_sha256_fd(bfd, 0, byte_len, cur_sha);
        close(bfd);
        if (hrc != 0 || memcmp(cur_sha, sl->init_sha256, 32) != 0) {
            if (reason && reason_sz) {
                snprintf(reason, reason_sz, "dirty_gpt_hole:%s", sl->byname_name);
            }
            return 1;
        }
    }
    return 0;
}

int pabld_ota_check_busy(char *reason, size_t reason_sz)
{
    if (__atomic_load_n(&g_mig_active, __ATOMIC_ACQUIRE) != 0) {
        if (reason && reason_sz) snprintf(reason, reason_sz, "migrate_in_progress");
        return 1;
    }
    if (pthread_mutex_trylock(&g_mig_lock) != 0) {
        if (reason && reason_sz) snprintf(reason, reason_sz, "daemon_busy");
        return 1;
    }
    int dirty = check_dirty_gpt_holes_locked(reason, reason_sz);
    pthread_mutex_unlock(&g_mig_lock);
    return dirty ? 1 : 0;
}

int pabld_handle_pre_ota(int target_slot, char *err, size_t err_sz)
{
    pthread_mutex_lock(&g_mig_lock);
    __atomic_store_n(&g_mig_active, 1, __ATOMIC_RELEASE);
    pabld_acquire_wakelock(1);
    pabld_reload_policy_fields_from_config();

    if (target_slot != 0 && target_slot != 1) {
        snprintf(err, err_sz, "invalid target_slot %d", target_slot);
        goto fail;
    }
    if (target_slot == g_active_slot) {
        pabld_log_msg("INFO", "setSlotAsUnbootable(%d) matches active slot %s -> passthrough",
                      target_slot, pabld_slot_suffix(g_active_slot));
        pabld_acquire_wakelock(0);
        __atomic_store_n(&g_mig_active, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&g_mig_lock);
        return 0;
    }

    pabld_log_msg("INFO", "=== PRE_OTA %s -> %s started ===",
                  pabld_slot_suffix(g_active_slot), pabld_slot_suffix(target_slot));

    const pabl_plugin_paths_t *pp = pabld_plugin_paths();
    pabl_plugin_exec_ctx_t pctx;
    pabld_build_plugin_exec_ctx(&pctx, PABL_EVT_OTA_PRE_START, g_active_slot, target_slot,
                                PABL_PRE_OTA_BUDGET_MS);
    pabl_event_result_t ev_res;
    if (pabl_event_dispatch_sync(pp, &pctx, NULL, &ev_res) != 0 || ev_res.aborted) {
        snprintf(err, err_sz, "[plugin:%s] %s: %s",
                 ev_res.fail_plugin[0] ? ev_res.fail_plugin : "unknown",
                 ev_res.fail_code[0] ? ev_res.fail_code : "PRE_OTA_ABORT",
                 ev_res.fail_msg[0] ? ev_res.fail_msg : "ota_pre_start hook failed");
        goto fail;
    }

    pabld_log_msg("INFO", "=== PRE_OTA -> %s SUCCEEDED (ran=%d, warn=%d) ===",
                  pabld_slot_suffix(target_slot), ev_res.ran_count, ev_res.warn_count);
    pabld_acquire_wakelock(0);
    __atomic_store_n(&g_mig_active, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_mig_lock);
    return 0;

fail:
    pabld_record_last_error(err);
    pabld_update_module_prop_description(NULL);
    pabld_log_msg("ERROR", "=== PRE_OTA FAILED (fail-closed): %s ===", err);
    pabld_acquire_wakelock(0);
    __atomic_store_n(&g_mig_active, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_mig_lock);
    return -1;
}

/* ---- Standard AOSP libavb VBMeta chain capture & dual-slot misc+0x3000 sync ---- */

typedef struct {
    unsigned    target_slot;
    const char *part_dir;
    const char *stock_root;
    const char *vbmeta_override;
    const char *boot_override;
    const char *recovery_override;
    const char *vbmeta_system_override;
    int         prefer_target_hole_loops;
} noavb_vbh_resolver_ctx_t;

static uint32_t vbh_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t vbh_le64(const uint8_t *p)
{
    return (uint64_t)vbh_le32(p) | ((uint64_t)vbh_le32(p + 4U) << 32);
}

static int pread_exact_local(int fd, void *buf, size_t len, uint64_t off)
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

static int try_extract_vbm_file(const char *path, int look_for_footer,
                                uint8_t *out_vbm, size_t max_vbm, size_t *out_len,
                                uint32_t *out_hdr_os, uint32_t *out_hdr_spl,
                                char *err, size_t err_sz)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        if (err && err_sz) snprintf(err, err_sz, "open %s failed: %s", path, strerror(errno));
        return -1;
    }
    int rc = pabl_avb_extract_vbmeta_from_fd(fd, look_for_footer, out_vbm, max_vbm,
                                             out_len, out_hdr_os, out_hdr_spl, err, err_sz);
    close(fd);
    return rc;
}

/* Dynamically scan unallocated GPT gaps (<= 256 LBAs) on LUN4 for a raw top-level AVB0 image
 * when vbmeta_a was removed from GPT and no explicit gpt_holes entry matched. */
static int scan_lun4_gpt_gaps_for_vbmeta(uint8_t *out_vbm, size_t max_vbm, size_t *out_len,
                                         uint64_t *out_lba, uint32_t *out_nlba,
                                         char *out_src, size_t out_src_sz)
{
    char lun4_dev[PATH_MAX] = {0};
    uint64_t lun4_sz = 0;
    char lerr[128] = {0};
    if (pabld_resolve_lun4_dev(NULL, 0, lun4_dev, sizeof(lun4_dev), &lun4_sz,
                               lerr, sizeof(lerr)) != 0) {
        return -1;
    }
    int fd = open(lun4_dev, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;

    uint8_t ghdr[92];
    if (pread_exact_local(fd, ghdr, sizeof(ghdr), PABL_SECTOR_SIZE) != 0 ||
        memcmp(ghdr, "EFI PART", 8) != 0) {
        close(fd);
        return -1;
    }
    uint64_t first_usable = vbh_le64(ghdr + 40U);
    uint64_t last_usable  = vbh_le64(ghdr + 48U);
    uint64_t ent_lba      = vbh_le64(ghdr + 72U);
    uint32_t num_ent      = vbh_le32(ghdr + 80U);
    uint32_t ent_sz       = vbh_le32(ghdr + 84U);
    if (first_usable > last_usable || num_ent == 0U || num_ent > 1024U ||
        ent_sz < 128U || ent_sz > 4096U) {
        close(fd);
        return -1;
    }
    size_t arr_bytes = (size_t)num_ent * (size_t)ent_sz;
    uint8_t *ents = (uint8_t *)malloc(arr_bytes);
    if (!ents) {
        close(fd);
        return -1;
    }
    if (pread_exact_local(fd, ents, arr_bytes, ent_lba * PABL_SECTOR_SIZE) != 0) {
        free(ents);
        close(fd);
        return -1;
    }

    typedef struct { uint64_t first; uint64_t last; } lba_span_t;
    lba_span_t *spans = (lba_span_t *)malloc(num_ent * sizeof(lba_span_t));
    if (!spans) {
        free(ents);
        close(fd);
        return -1;
    }
    size_t scnt = 0;
    for (uint32_t i = 0; i < num_ent; i++) {
        const uint8_t *e = ents + (size_t)i * ent_sz;
        int zero_type = 1;
        for (int k = 0; k < 16; k++) {
            if (e[k] != 0) { zero_type = 0; break; }
        }
        if (zero_type) continue;
        uint64_t fl = vbh_le64(e + 32U);
        uint64_t ll = vbh_le64(e + 40U);
        if (ll < fl) continue;
        size_t pos = scnt;
        while (pos > 0 && spans[pos - 1].first > fl) {
            spans[pos] = spans[pos - 1];
            pos--;
        }
        spans[pos].first = fl;
        spans[pos].last = ll;
        scnt++;
    }
    free(ents);

    int found = -1;
    uint64_t cursor = first_usable;
    for (size_t i = 0; i <= scnt; i++) {
        uint64_t gap_end = (i < scnt) ? (spans[i].first > 0 ? spans[i].first - 1ULL : 0ULL) : last_usable;
        if (i < scnt && spans[i].first == 0ULL) {
            if (spans[i].last + 1ULL > cursor) cursor = spans[i].last + 1ULL;
            continue;
        }
        if (gap_end >= cursor) {
            uint64_t gap_blks = gap_end - cursor + 1ULL;
            if (gap_blks >= 1ULL && gap_blks <= 256ULL) {
                uint64_t read_bytes = gap_blks * PABL_SECTOR_SIZE;
                if (read_bytes > PABL_AVB_VBMETA_MAX_SIZE) read_bytes = PABL_AVB_VBMETA_MAX_SIZE;
                if (read_bytes <= max_vbm &&
                    (cursor * PABL_SECTOR_SIZE + read_bytes) <= lun4_sz &&
                    pread_exact_local(fd, out_vbm, (size_t)read_bytes,
                                      cursor * PABL_SECTOR_SIZE) == 0) {
                    pabl_avb_vbmeta_hdr_t hdr;
                    if (pabl_avb_parse_vbmeta_header(out_vbm, (size_t)read_bytes, &hdr, NULL, 0) == 0 &&
                        hdr.pk_size > 0ULL &&
                        pabl_avb_verify_vbmeta_hash(out_vbm, hdr.total_size, &hdr)) {
                        *out_len = hdr.total_size;
                        if (out_lba) *out_lba = cursor;
                        if (out_nlba) *out_nlba = (uint32_t)gap_blks;
                        if (out_src && out_src_sz) {
                            snprintf(out_src, out_src_sz, "lun4-gap@%llu",
                                     (unsigned long long)cursor);
                        }
                        found = 0;
                        break;
                    }
                }
            }
        }
        if (i < scnt && spans[i].last + 1ULL > cursor) {
            cursor = spans[i].last + 1ULL;
        }
    }

    free(spans);
    close(fd);
    return found;
}

static int try_read_configured_hole_vbm(const char *full_name, int prefer_loop_backing,
                                        uint8_t *out_vbm, size_t max_vbm, size_t *out_len,
                                        uint64_t *out_lba, uint32_t *out_nlba,
                                        char *out_src, size_t out_src_sz,
                                        char *err, size_t err_sz)
{
    const pabld_config_t *cfg = pabld_cfg();
    if (prefer_loop_backing) {
        for (size_t i = 0; i < g_loop_count; i++) {
            if (g_loops[i].is_hole && strcmp(g_loops[i].byname_name, full_name) == 0) {
                if (try_extract_vbm_file(g_loops[i].backing_path, 0, out_vbm, max_vbm,
                                         out_len, NULL, NULL, err, err_sz) == 0) {
                    if (g_loops[i].hole_index < cfg->gpt_hole_count) {
                        if (out_lba) *out_lba = cfg->gpt_holes[g_loops[i].hole_index].first_lba;
                        if (out_nlba) *out_nlba = (uint32_t)cfg->gpt_holes[g_loops[i].hole_index].num_lbas;
                    }
                    if (out_src && out_src_sz) {
                        snprintf(out_src, out_src_sz, "hole-loop:%s", full_name);
                    }
                    return 0;
                }
            }
        }
    }

    const pabl_gpt_hole_def_t *matched = NULL;
    for (size_t i = 0; i < cfg->gpt_hole_count; i++) {
        if (strcmp(cfg->gpt_holes[i].name, full_name) == 0) {
            matched = &cfg->gpt_holes[i];
            break;
        }
    }
    if (matched) {
        char lun4_dev[PATH_MAX] = {0};
        uint64_t lun4_sz = 0;
        if (pabld_resolve_lun4_dev(cfg->gpt_holes, cfg->gpt_hole_count,
                                   lun4_dev, sizeof(lun4_dev), &lun4_sz, err, err_sz) == 0) {
            uint64_t byte_off = matched->first_lba * PABL_SECTOR_SIZE;
            uint64_t byte_len = matched->num_lbas * PABL_SECTOR_SIZE;
            if (byte_len > PABL_AVB_VBMETA_MAX_SIZE) byte_len = PABL_AVB_VBMETA_MAX_SIZE;
            if (byte_len > max_vbm) byte_len = max_vbm;
            if (byte_off + byte_len <= lun4_sz) {
                int fd = open(lun4_dev, O_RDONLY | O_CLOEXEC);
                if (fd >= 0) {
                    int ok = (pread_exact_local(fd, out_vbm, (size_t)byte_len, byte_off) == 0);
                    close(fd);
                    if (ok) {
                        pabl_avb_vbmeta_hdr_t hdr;
                        if (pabl_avb_parse_vbmeta_header(out_vbm, (size_t)byte_len, &hdr, err, err_sz) == 0) {
                            *out_len = hdr.total_size;
                            if (out_lba) *out_lba = matched->first_lba;
                            if (out_nlba) *out_nlba = (uint32_t)matched->num_lbas;
                            if (out_src && out_src_sz) {
                                snprintf(out_src, out_src_sz, "lun4-hole:%s@%llu",
                                         full_name, (unsigned long long)matched->first_lba);
                            }
                            return 0;
                        }
                    }
                }
            }
        }
        char hole_file[PATH_MAX];
        snprintf(hole_file, sizeof(hole_file), "%s/hole_%s.img", PABL_WORK_DIR, full_name);
        if (try_extract_vbm_file(hole_file, 0, out_vbm, max_vbm, out_len, NULL, NULL, err, err_sz) == 0) {
            if (out_lba) *out_lba = matched->first_lba;
            if (out_nlba) *out_nlba = (uint32_t)matched->num_lbas;
            if (out_src && out_src_sz) snprintf(out_src, out_src_sz, "work-hole:%s", full_name);
            return 0;
        }
    }

    if (strncmp(full_name, "vbmeta", 6) == 0) {
        if (scan_lun4_gpt_gaps_for_vbmeta(out_vbm, max_vbm, out_len,
                                          out_lba, out_nlba, out_src, out_src_sz) == 0) {
            return 0;
        }
    }
    return -1;
}

static int noavb_vbh_slice_reader(void *vctx,
                                  const char *part_name,
                                  const char *slot_suffix,
                                  int is_top_vbmeta,
                                  const uint8_t *expected_pk,
                                  size_t expected_pk_len,
                                  uint8_t *out_vbm,
                                  size_t max_vbm,
                                  size_t *out_vbm_len,
                                  uint32_t *out_boot_hdr_os_ver,
                                  uint32_t *out_boot_hdr_spl,
                                  char *out_source,
                                  size_t out_source_sz,
                                  int *out_used_stock_ovr,
                                  uint64_t *out_hole_first_lba,
                                  uint32_t *out_hole_num_lbas,
                                  char *err,
                                  size_t err_sz)
{
    noavb_vbh_resolver_ctx_t *r = (noavb_vbh_resolver_ctx_t *)vctx;
    int look_for_footer = (strncmp(part_name, "vbmeta", 6) != 0) ? 1 : 0;
    char full_name[64];
    snprintf(full_name, sizeof(full_name), "%s%s", part_name, slot_suffix ? slot_suffix : "");
    if (out_used_stock_ovr) *out_used_stock_ovr = 0;
    if (out_hole_first_lba) *out_hole_first_lba = 0ULL;
    if (out_hole_num_lbas) *out_hole_num_lbas = 0U;

    /* 1. Explicit caller override path (capture-vbh CLI or stage_boot during MIGRATE) */
    const char *explicit_path = NULL;
    if (is_top_vbmeta && r->vbmeta_override && r->vbmeta_override[0]) {
        explicit_path = r->vbmeta_override;
    } else if (strcmp(part_name, "boot") == 0 && r->boot_override && r->boot_override[0]) {
        explicit_path = r->boot_override;
    } else if (strcmp(part_name, "recovery") == 0 && r->recovery_override && r->recovery_override[0]) {
        explicit_path = r->recovery_override;
    } else if (strcmp(part_name, "vbmeta_system") == 0 &&
               r->vbmeta_system_override && r->vbmeta_system_override[0]) {
        explicit_path = r->vbmeta_system_override;
    }
    if (explicit_path) {
        if (try_extract_vbm_file(explicit_path, look_for_footer, out_vbm, max_vbm,
                                 out_vbm_len, out_boot_hdr_os_ver, out_boot_hdr_spl,
                                 err, err_sz) != 0) {
            return -1;
        }
        if (out_source && out_source_sz) {
            snprintf(out_source, out_source_sz, "override:%s", part_name);
        }
        return 0;
    }

    /* 2. Physical partition (or --part-dir fixture directory) */
    char phys_path[PATH_MAX] = {0};
    int have_phys = 0;
    if (r->part_dir && r->part_dir[0]) {
        snprintf(phys_path, sizeof(phys_path), "%s/%s.img", r->part_dir, full_name);
        if (access(phys_path, R_OK) == 0) {
            have_phys = 1;
        } else {
            snprintf(phys_path, sizeof(phys_path), "%s/%s", r->part_dir, full_name);
            if (access(phys_path, R_OK) == 0) {
                have_phys = 1;
            }
        }
    } else {
        if (pabld_resolve_real_part_dev(full_name, phys_path, sizeof(phys_path)) == 0) {
            have_phys = 1;
        }
    }

    int phys_ok = 0;
    size_t phys_len = 0;
    uint32_t phys_os = 0U, phys_spl = 0U;
    char phys_err[256] = {0};
    if (have_phys) {
        if (try_extract_vbm_file(phys_path, look_for_footer, out_vbm, max_vbm,
                                 &phys_len, &phys_os, &phys_spl,
                                 phys_err, sizeof(phys_err)) == 0) {
            phys_ok = 1;
            pabl_avb_vbmeta_hdr_t phdr;
            int hash_ok = (pabl_avb_parse_vbmeta_header(out_vbm, phys_len, &phdr, NULL, 0) == 0 &&
                           pabl_avb_verify_vbmeta_hash(out_vbm, phdr.total_size, &phdr));
            if (hash_ok && pabl_avb_vbmeta_matches_pk(out_vbm, phys_len, expected_pk, expected_pk_len)) {
                *out_vbm_len = phys_len;
                if (out_boot_hdr_os_ver) *out_boot_hdr_os_ver = phys_os;
                if (out_boot_hdr_spl) *out_boot_hdr_spl = phys_spl;
                if (out_source && out_source_sz) {
                    snprintf(out_source, out_source_sz, "%s:%s",
                             (r->part_dir && r->part_dir[0]) ? "file" : "part", full_name);
                }
                return 0;
            }
        }
    }

    /* 3. LUN4 GPT hole / dynamic LUN4 GPT gap (when physical GPT entry is absent, e.g. vbmeta_a) */
    if (!phys_ok && (!r->part_dir || !r->part_dir[0])) {
        if (try_read_configured_hole_vbm(full_name, r->prefer_target_hole_loops,
                                         out_vbm, max_vbm, out_vbm_len,
                                         out_hole_first_lba, out_hole_num_lbas,
                                         out_source, out_source_sz, err, err_sz) == 0) {
            return 0;
        }
    }

    /* 4. Stock archive fallback (e.g. recovery replaced by TWRP, or custom/GKI boot) */
    const char *stock_root = (r->stock_root && r->stock_root[0]) ? r->stock_root : PABL_STOCK_DIR;
    if (r->target_slot <= 1U) {
        char spath[PATH_MAX];
        snprintf(spath, sizeof(spath), "%s/%s/%s.img",
                 stock_root, pabld_slot_name((int)r->target_slot), part_name);
        if (access(spath, R_OK) == 0) {
            uint8_t *tmp = (uint8_t *)malloc(max_vbm);
            if (tmp) {
                size_t slen = 0;
                uint32_t sos = 0U, sspl = 0U;
                char serr[256] = {0};
                if (try_extract_vbm_file(spath, look_for_footer, tmp, max_vbm,
                                         &slen, &sos, &sspl, serr, sizeof(serr)) == 0 &&
                    pabl_avb_vbmeta_matches_pk(tmp, slen, expected_pk, expected_pk_len)) {
                    memcpy(out_vbm, tmp, slen);
                    free(tmp);
                    *out_vbm_len = slen;
                    if (out_boot_hdr_os_ver) *out_boot_hdr_os_ver = sos;
                    if (out_boot_hdr_spl) *out_boot_hdr_spl = sspl;
                    if (out_used_stock_ovr) *out_used_stock_ovr = 1;
                    if (out_source && out_source_sz) {
                        snprintf(out_source, out_source_sz, "stock/%s/%s",
                                 pabld_slot_name((int)r->target_slot), part_name);
                    }
                    return 0;
                }
                free(tmp);
            }
        }
    }

    /* 5. If physical partition had a valid AVB0 (just mismatched key), return it so
     * non-strict compute-vbh can inspect on-disk state while strict sync/capture rejects it. */
    if (phys_ok) {
        *out_vbm_len = phys_len;
        if (out_boot_hdr_os_ver) *out_boot_hdr_os_ver = phys_os;
        if (out_boot_hdr_spl) *out_boot_hdr_spl = phys_spl;
        if (out_source && out_source_sz) {
            snprintf(out_source, out_source_sz, "%s:%s(key-mismatch)",
                     (r->part_dir && r->part_dir[0]) ? "file" : "part", full_name);
        }
        return 0;
    }

    if (err && err_sz && !err[0]) {
        snprintf(err, err_sz, "%s",
                 phys_err[0] ? phys_err : "partition not found in GPT, LUN4 holes, or stock archive");
    }
    return -1;
}

static int noavb_vbh_store_slot_record(const char *misc_override,
                                       const PABL_NO_AVB_VBH_SLOT_RECORD *rec,
                                       int force_write,
                                       char *err, size_t err_sz)
{
    if (!rec || rec->TargetSlot > 1U) {
        if (err && err_sz) snprintf(err, err_sz, "invalid slot record");
        return -1;
    }
    PABL_NO_AVB_VBH_STORE store;
    memset(&store, 0, sizeof(store));
    int prev_state = PABL_NO_AVB_VBH_STATE_EMPTY;
    char rerr[256] = {0};
    (void)pabld_read_misc_vbh_store_path(misc_override, &store, &prev_state, rerr, sizeof(rerr));
    if (prev_state != PABL_NO_AVB_VBH_STATE_VALID) {
        memset(&store, 0, sizeof(store));
    } else if (!force_write) {
        PABL_NO_AVB_VBH_SLOT_RECORD a = store.Slots[rec->TargetSlot];
        PABL_NO_AVB_VBH_SLOT_RECORD b = *rec;
        a.CapturedUnixTime = 0ULL;
        b.CapturedUnixTime = 0ULL;
        if (memcmp(&a, &b, sizeof(a)) == 0) {
            return 0;
        }
    }

    store.Slots[rec->TargetSlot] = *rec;
    store.UpdatedUnixTime = rec->CapturedUnixTime;
    return pabld_write_misc_vbh_store_path(misc_override, &store, err, err_sz);
}

int pabld_sync_noavb_vbh(const char *misc_override, const char *part_dir,
                         const char *stock_root, int slot_mode, int force_write,
                         char *err, size_t err_sz)
{
    pabld_load_config();
    uint64_t now = (uint64_t)time(NULL);
    if (now == 0ULL || now > PABL_NO_AVB_VBH_MAX_UNIX_TIME) {
        now = 1798099200ULL;
    }

    int run_slots[2] = {0, 0};
    if (slot_mode == 0) run_slots[0] = 1;
    else if (slot_mode == 1) run_slots[1] = 1;
    else { run_slots[0] = 1; run_slots[1] = 1; }

    PABL_NO_AVB_VBH_STORE prev;
    memset(&prev, 0, sizeof(prev));
    int prev_state = PABL_NO_AVB_VBH_STATE_EMPTY;
    char rerr[256] = {0};
    (void)pabld_read_misc_vbh_store_path(misc_override, &prev, &prev_state, rerr, sizeof(rerr));

    PABL_NO_AVB_VBH_STORE next;
    memset(&next, 0, sizeof(next));
    if (prev_state == PABL_NO_AVB_VBH_STATE_VALID) {
        next = prev;
    }
    next.UpdatedUnixTime = now;

    int synced_any = 0;
    int changed = (prev_state != PABL_NO_AVB_VBH_STATE_VALID) ? 1 : 0;
    char last_err[256] = {0};

    for (unsigned s = 0; s < 2U; s++) {
        if (!run_slots[s]) continue;
        noavb_vbh_resolver_ctx_t rctx;
        memset(&rctx, 0, sizeof(rctx));
        rctx.target_slot = s;
        rctx.part_dir = part_dir;
        rctx.stock_root = stock_root;
        pabl_noavb_vbh_detail_t detail;
        char serr[256] = {0};
        if (pabl_noavb_vbh_compute_slot(s, now, 1 /* strict OEM chain auth */,
                                        noavb_vbh_slice_reader, &rctx,
                                        &detail, serr, sizeof(serr)) == 0) {
            if (!changed) {
                PABL_NO_AVB_VBH_SLOT_RECORD a = prev.Slots[s];
                PABL_NO_AVB_VBH_SLOT_RECORD b = detail.record;
                a.CapturedUnixTime = 0ULL;
                b.CapturedUnixTime = 0ULL;
                if (memcmp(&a, &b, sizeof(a)) != 0) {
                    changed = 1;
                }
            }
            next.Slots[s] = detail.record;
            synced_any = 1;
        } else {
            snprintf(last_err, sizeof(last_err), "slot%s: %s",
                     pabld_slot_suffix((int)s), serr);
        }
    }

    if (!synced_any) {
        if (err && err_sz) {
            snprintf(err, err_sz, "%s",
                     last_err[0] ? last_err : "failed to compute standard AVB2 VBHash for any slot");
        }
        return -1;
    }

    if (!force_write && !changed) {
        return 0;
    }
    return pabld_write_misc_vbh_store_path(misc_override, &next, err, err_sz);
}

static void capture_noavb_vbh_for_migration(int target_slot, const char *stage_boot)
{
    char cerr[256] = {0};
    if (target_slot != 0 && target_slot != 1) return;

    uint64_t now = (uint64_t)time(NULL);
    if (now == 0ULL || now > PABL_NO_AVB_VBH_MAX_UNIX_TIME) {
        now = 1798099200ULL;
    }

    noavb_vbh_resolver_ctx_t rctx;
    memset(&rctx, 0, sizeof(rctx));
    rctx.target_slot = (unsigned)target_slot;
    rctx.boot_override = stage_boot;
    rctx.prefer_target_hole_loops = 1;

    pabl_noavb_vbh_detail_t detail;
    if (pabl_noavb_vbh_compute_slot((unsigned)target_slot, now, 1 /* strict OEM chain auth */,
                                    noavb_vbh_slice_reader, &rctx,
                                    &detail, cerr, sizeof(cerr)) != 0) {
        goto failed;
    }
    if (noavb_vbh_store_slot_record(NULL, &detail.record, 1 /* force */, cerr, sizeof(cerr)) != 0) {
        goto failed;
    }

    /* Best-effort sync of the current active slot as well if not yet cached */
    if (g_active_slot == 0 || g_active_slot == 1) {
        char aerr[128] = {0};
        (void)pabld_sync_noavb_vbh(NULL, NULL, NULL, g_active_slot, 0, aerr, sizeof(aerr));
    }

    char hex[65];
    pabl_sha256_hex(detail.record.VbhSha256, hex);
    pabld_log_msg("INFO",
                  "NO_AVB VBH: captured AOSP libavb target%s chain slices=%u size=%u alg=%s vbh_sha256=%s os=0x%x spl=0x%x -> misc+0x%llx",
                  pabld_slot_suffix(target_slot), detail.record.SliceCount, detail.record.VbhSize,
                  PablNoAvbAlgHashName(detail.record.AlgorithmType), hex,
                  detail.record.OsVersion, detail.record.SecurityPatch,
                  (unsigned long long)PABL_NO_AVB_VBH_MISC_OFFSET);
    return;

failed:
    pabld_log_msg("WARN",
                  "NO_AVB VBH: target%s stock capture skipped (%s); invalidated target slot record only",
                  pabld_slot_suffix(target_slot), cerr[0] ? cerr : "unknown error");
    (void)pabld_clear_misc_vbh_slot_path(NULL, target_slot);
}

int pabld_cmd_capture_vbh(int argc, char **argv)
{
    const char *slot_arg = "active";
    const char *root_path = NULL;
    const char *boot_path = NULL;
    const char *recovery_path = NULL;
    const char *system_path = NULL;
    const char *misc_override = NULL;
    for (int i = 2; i < argc; i++) {
        const char *opt = argv[i];
        const char **dst = NULL;
        if (strcmp(opt, "--slot") == 0) dst = &slot_arg;
        else if (strcmp(opt, "--vbmeta") == 0) dst = &root_path;
        else if (strcmp(opt, "--boot") == 0) dst = &boot_path;
        else if (strcmp(opt, "--recovery") == 0) dst = &recovery_path;
        else if (strcmp(opt, "--vbmeta-system") == 0) dst = &system_path;
        else if (strcmp(opt, "--misc-file") == 0) dst = &misc_override;
        if (!dst || i + 1 >= argc) {
            fprintf(stderr, "capture-vbh: unknown option or missing value: %s\n", opt);
            return 2;
        }
        *dst = argv[++i];
    }
    if (!root_path || !root_path[0] || !boot_path || !boot_path[0] || !slot_arg || !slot_arg[0]) {
        fprintf(stderr,
                "Usage: %s capture-vbh --slot active|a|b --vbmeta <stock_vbmeta.img> --boot <stock_boot.img> "
                "[--recovery <stock_recovery.img>] [--vbmeta-system <stock_vbmeta_system.img>] [--misc-file <path>]\n"
                "  Pass unmodified images from the new firmware. Omitted chained partitions are resolved from the selected slot or stock/ archive.\n",
                argv[0]);
        return 2;
    }
    pabld_load_config();
    pabld_ensure_plugin_paths_init(argv[0]);
    if (!misc_override) {
        pabld_ensure_dirs();
    }
    int target_slot = -1;
    if (strcasecmp(slot_arg, "active") == 0) {
        target_slot = pabld_detect_active_slot();
    } else if (strcasecmp(slot_arg, "a") == 0 || strcasecmp(slot_arg, "_a") == 0) {
        target_slot = 0;
    } else if (strcasecmp(slot_arg, "b") == 0 || strcasecmp(slot_arg, "_b") == 0) {
        target_slot = 1;
    }
    if (target_slot != 0 && target_slot != 1) {
        fprintf(stderr, "capture-vbh: invalid slot '%s' (use active, a or b)\n", slot_arg);
        return 2;
    }

    uint64_t now = (uint64_t)time(NULL);
    if (now == 0ULL || now > PABL_NO_AVB_VBH_MAX_UNIX_TIME) {
        now = 1798099200ULL;
    }
    noavb_vbh_resolver_ctx_t mctx;
    memset(&mctx, 0, sizeof(mctx));
    mctx.target_slot = (unsigned)target_slot;
    mctx.vbmeta_override = root_path;
    mctx.boot_override = boot_path;
    mctx.recovery_override = recovery_path;
    mctx.vbmeta_system_override = system_path;

    pabl_noavb_vbh_detail_t detail;
    char cerr[256] = {0};
    if (pabl_noavb_vbh_compute_slot((unsigned)target_slot, now, 1 /* strict OEM chain auth */,
                                    noavb_vbh_slice_reader, &mctx, &detail,
                                    cerr, sizeof(cerr)) != 0) {
        fprintf(stderr, "capture-vbh: capture failed: %s; invalidated slot %s record\n",
                cerr[0] ? cerr : "unknown error", pabld_slot_suffix(target_slot));
        (void)pabld_clear_misc_vbh_slot_path(misc_override, target_slot);
        if (!misc_override) pabld_update_module_prop_description(NULL);
        return 1;
    }
    if (noavb_vbh_store_slot_record(misc_override, &detail.record, 1 /* force */,
                                    cerr, sizeof(cerr)) != 0) {
        fprintf(stderr, "capture-vbh: store failed: %s\n", cerr[0] ? cerr : "unknown error");
        (void)pabld_clear_misc_vbh_slot_path(misc_override, target_slot);
        if (!misc_override) pabld_update_module_prop_description(NULL);
        return 1;
    }
    if (!misc_override) {
        pabld_update_module_prop_description(NULL);
    }
    char hex[65] = {0};
    pabl_sha256_hex(detail.record.VbhSha256, hex);
    printf("capture-vbh: captured slot=%s slices=%u size=%u alg=%s os=0x%x spl=0x%x vbmeta_chain_sha256=%s\n",
           pabld_slot_suffix(target_slot), detail.record.SliceCount, detail.record.VbhSize,
           PablNoAvbAlgHashName(detail.record.AlgorithmType),
           detail.record.OsVersion, detail.record.SecurityPatch, hex);
    return 0;
}

static void emit_vbh_detail_json(const char *slot_sfx, const pabl_noavb_vbh_detail_t *d)
{
    char vbh_hex[65], cmd_hex[129], root_hex[65], pk_hex[65];
    pabl_sha256_hex(d->record.VbhSha256, vbh_hex);
    if ((d->record.Flags & PABL_NO_AVB_VBH_FLAG_SHA512) != 0U) {
        pabl_sha512_hex(d->record.CmdlineDigest, cmd_hex);
    } else {
        pabl_sha256_hex(d->record.CmdlineDigest, cmd_hex);
    }
    pabl_sha256_hex(d->record.RootDigest, root_hex);
    pabl_sha256_hex(d->record.OemPkSha256, pk_hex);

    printf("{\"slot\":"); pabld_print_json_escaped(slot_sfx);
    printf(",\"hash_alg\":"); pabld_print_json_escaped(PablNoAvbAlgHashName(d->record.AlgorithmType));
    printf(",\"algorithm_type\":%u", d->record.AlgorithmType);
    printf(",\"total_vbmeta_size\":%u", d->record.VbhSize);
    printf(",\"slice_count\":%u", d->record.SliceCount);
    printf(",\"vbh_sha256\":"); pabld_print_json_escaped(vbh_hex);
    printf(",\"cmdline_digest\":"); pabld_print_json_escaped(cmd_hex);
    printf(",\"root_vbmeta_sha256\":"); pabld_print_json_escaped(root_hex);
    printf(",\"oem_pk_sha256\":"); pabld_print_json_escaped(pk_hex);
    printf(",\"os_version\":%u", d->record.OsVersion);
    printf(",\"security_patch\":%u", d->record.SecurityPatch);
    printf(",\"all_chain_keys_match\":%s", d->all_chain_keys_match ? "true" : "false");
    printf(",\"all_hashes_ok\":%s", d->all_hashes_ok ? "true" : "false");
    printf(",\"hashtree_disabled\":%s",
           ((d->record.Flags & PABL_NO_AVB_VBH_FLAG_HT_DISABLED) != 0U) ? "true" : "false");
    printf(",\"verification_disabled\":%s",
           ((d->record.Flags & PABL_NO_AVB_VBH_FLAG_VER_DISABLED) != 0U) ? "true" : "false");
    printf(",\"used_stock_override\":%s",
           ((d->record.Flags & PABL_NO_AVB_VBH_FLAG_STOCK_OVR) != 0U) ? "true" : "false");
    printf(",\"vbmeta_hole_first_lba\":%llu", (unsigned long long)d->record.VbmetaHoleFirstLba);
    printf(",\"vbmeta_hole_num_lbas\":%u", d->record.VbmetaHoleNumLbas);
    printf(",\"slices\":[");
    for (size_t i = 0; i < d->slice_count; i++) {
        char sh[65];
        pabl_sha256_hex(d->slices[i].sha256, sh);
        if (i > 0) putchar(',');
        printf("{\"name\":"); pabld_print_json_escaped(d->slices[i].part_name);
        printf(",\"source\":"); pabld_print_json_escaped(d->slices[i].source);
        printf(",\"size\":%u", d->slices[i].size);
        printf(",\"pk_matched\":%s", d->slices[i].pk_matched ? "true" : "false");
        printf(",\"hash_ok\":%s", d->slices[i].hash_ok ? "true" : "false");
        printf(",\"used_stock_override\":%s", d->slices[i].used_stock_ovr ? "true" : "false");
        printf(",\"sha256\":"); pabld_print_json_escaped(sh);
        printf("}");
    }
    printf("]}");
}

int pabld_cmd_compute_vbh(int argc, char **argv)
{
    int slot_mode = -1; /* -1=active, 0=_a, 1=_b, 2=both */
    int json_out = 0;
    const char *part_dir = NULL;
    const char *stock_root = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json_out = 1;
        } else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
            const char *sv = argv[++i];
            if (strcasecmp(sv, "active") == 0) slot_mode = -1;
            else if (strcasecmp(sv, "a") == 0 || strcasecmp(sv, "_a") == 0) slot_mode = 0;
            else if (strcasecmp(sv, "b") == 0 || strcasecmp(sv, "_b") == 0) slot_mode = 1;
            else if (strcasecmp(sv, "ab") == 0 || strcasecmp(sv, "both") == 0) slot_mode = 2;
            else {
                fprintf(stderr, "compute-vbh: invalid --slot '%s' (expected active|a|b|ab)\n", sv);
                return 2;
            }
        } else if (strcmp(argv[i], "--part-dir") == 0 && i + 1 < argc) {
            part_dir = argv[++i];
        } else if (strcmp(argv[i], "--stock-dir") == 0 && i + 1 < argc) {
            stock_root = argv[++i];
        } else {
            fprintf(stderr, "compute-vbh: unknown option or missing value: %s\n", argv[i]);
            return 2;
        }
    }

    pabld_load_config();
    if (slot_mode < 0) {
        slot_mode = pabld_detect_active_slot();
        if (slot_mode < 0) slot_mode = 0;
    }
    int slots[2] = { (slot_mode == 0 || slot_mode == 2), (slot_mode == 1 || slot_mode == 2) };
    uint64_t now = (uint64_t)time(NULL);
    if (now == 0ULL || now > PABL_NO_AVB_VBH_MAX_UNIX_TIME) now = 1798099200ULL;

    if (json_out) printf("{\"slots\":[");
    int first = 1, any_ok = 0;
    for (unsigned s = 0; s < 2U; s++) {
        if (!slots[s]) continue;
        noavb_vbh_resolver_ctx_t rctx;
        memset(&rctx, 0, sizeof(rctx));
        rctx.target_slot = s;
        rctx.part_dir = part_dir;
        rctx.stock_root = stock_root;
        pabl_noavb_vbh_detail_t d;
        char err[256] = {0};
        if (pabl_noavb_vbh_compute_slot(s, now, 0 /* non-strict inspection */,
                                        noavb_vbh_slice_reader, &rctx, &d, err, sizeof(err)) != 0) {
            if (!json_out) {
                fprintf(stderr, "compute-vbh slot%s failed: %s\n", pabld_slot_suffix((int)s), err);
            }
            continue;
        }
        any_ok = 1;
        if (json_out) {
            if (!first) putchar(',');
            first = 0;
            emit_vbh_detail_json(pabld_slot_suffix((int)s), &d);
        } else {
            char vbh_hex[65], cmd_hex[129], pk_hex[65];
            pabl_sha256_hex(d.record.VbhSha256, vbh_hex);
            if ((d.record.Flags & PABL_NO_AVB_VBH_FLAG_SHA512) != 0U) {
                pabl_sha512_hex(d.record.CmdlineDigest, cmd_hex);
            } else {
                pabl_sha256_hex(d.record.CmdlineDigest, cmd_hex);
            }
            pabl_sha256_hex(d.record.OemPkSha256, pk_hex);
            printf("Slot %s (AOSP libavb AVB 2.0):\n", pabld_slot_suffix((int)s));
            printf("  hash_alg          : %s (alg=%u)\n",
                   PablNoAvbAlgHashName(d.record.AlgorithmType), d.record.AlgorithmType);
            printf("  total_vbmeta_size : %u (%u slices)\n", d.record.VbhSize, d.record.SliceCount);
            printf("  vbh_sha256 (KM)   : %s\n", vbh_hex);
            printf("  vbmeta.digest     : %s\n", cmd_hex);
            printf("  oem_pk_sha256     : %s\n", pk_hex);
            printf("  os_ver / spl      : 0x%x / 0x%x\n", d.record.OsVersion, d.record.SecurityPatch);
            printf("  chain_auth        : keys_match=%s hashes_ok=%s stock_override=%s\n",
                   d.all_chain_keys_match ? "yes" : "no",
                   d.all_hashes_ok ? "yes" : "no",
                   ((d.record.Flags & PABL_NO_AVB_VBH_FLAG_STOCK_OVR) != 0U) ? "yes" : "no");
            for (size_t k = 0; k < d.slice_count; k++) {
                char sh[65];
                pabl_sha256_hex(d.slices[k].sha256, sh);
                printf("    [%zu] %-16s %6u B  src=%-24s pk=%s hash=%s sha256=%.16s...\n",
                       k, d.slices[k].part_name, d.slices[k].size, d.slices[k].source,
                       d.slices[k].pk_matched ? "OK" : "DIFF",
                       d.slices[k].hash_ok ? "OK" : "ERR", sh);
            }
        }
    }
    if (json_out) printf("]}\n");
    return any_ok ? 0 : 1;
}

int pabld_cmd_sync_vbh(int argc, char **argv)
{
    int slot_mode = 2; /* both slots by default */
    int force = 0;
    int json_out = 0;
    const char *misc_override = NULL;
    const char *part_dir = NULL;
    const char *stock_root = NULL;

    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--force") == 0) {
            force = 1;
        } else if (strcmp(argv[i], "--json") == 0) {
            json_out = 1;
        } else if (strcmp(argv[i], "--slot") == 0 && i + 1 < argc) {
            const char *sv = argv[++i];
            if (strcasecmp(sv, "active") == 0) {
                slot_mode = pabld_detect_active_slot();
                if (slot_mode < 0) slot_mode = 0;
            } else if (strcasecmp(sv, "a") == 0 || strcasecmp(sv, "_a") == 0) slot_mode = 0;
            else if (strcasecmp(sv, "b") == 0 || strcasecmp(sv, "_b") == 0) slot_mode = 1;
            else if (strcasecmp(sv, "ab") == 0 || strcasecmp(sv, "both") == 0) slot_mode = 2;
            else {
                fprintf(stderr, "sync-vbh: invalid --slot '%s' (expected active|a|b|ab)\n", sv);
                return 2;
            }
        } else if (strcmp(argv[i], "--misc-file") == 0 && i + 1 < argc) {
            misc_override = argv[++i];
        } else if (strcmp(argv[i], "--part-dir") == 0 && i + 1 < argc) {
            part_dir = argv[++i];
        } else if (strcmp(argv[i], "--stock-dir") == 0 && i + 1 < argc) {
            stock_root = argv[++i];
        } else {
            fprintf(stderr, "sync-vbh: unknown option or missing value: %s\n", argv[i]);
            return 2;
        }
    }

    if (!misc_override) {
        pabld_ensure_dirs();
    }
    char err[256] = {0};
    if (pabld_sync_noavb_vbh(misc_override, part_dir, stock_root, slot_mode, force,
                             err, sizeof(err)) != 0) {
        fprintf(stderr, "sync-vbh failed: %s\n", err);
        return 1;
    }

    PABL_NO_AVB_VBH_STORE store;
    int st = PABL_NO_AVB_VBH_STATE_EMPTY;
    if (pabld_read_misc_vbh_store_path(misc_override, &store, &st, err, sizeof(err)) != 0 ||
        st != PABL_NO_AVB_VBH_STATE_VALID) {
        fprintf(stderr, "sync-vbh readback failed: %s\n", err);
        return 1;
    }
    if (!misc_override) {
        pabld_update_module_prop_description(NULL);
    }

    if (json_out) {
        printf("{\"ok\":true,\"slots\":{");
        for (int s = 0; s < 2; s++) {
            if (s > 0) putchar(',');
            printf("\"%s\":{", pabld_slot_suffix(s));
            if ((store.Slots[s].Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U) {
                char vh[65];
                pabl_sha256_hex(store.Slots[s].VbhSha256, vh);
                printf("\"valid\":true,\"vbh_sha256\":"); pabld_print_json_escaped(vh);
                printf(",\"total_vbmeta_size\":%u,\"slice_count\":%u,\"chain_ok\":%s,\"stock_override\":%s",
                       store.Slots[s].VbhSize, store.Slots[s].SliceCount,
                       ((store.Slots[s].Flags & PABL_NO_AVB_VBH_FLAG_CHAIN_OK) != 0U) ? "true" : "false",
                       ((store.Slots[s].Flags & PABL_NO_AVB_VBH_FLAG_STOCK_OVR) != 0U) ? "true" : "false");
            } else {
                printf("\"valid\":false");
            }
            printf("}");
        }
        printf("}}\n");
    } else {
        printf("OK: synced misc+0x3000 AOSP libavb VBHash store\n");
        for (int s = 0; s < 2; s++) {
            if ((store.Slots[s].Flags & PABL_NO_AVB_VBH_FLAG_VALID) != 0U) {
                char vh[65];
                pabl_sha256_hex(store.Slots[s].VbhSha256, vh);
                printf("  slot%s: slices=%u size=%u alg=%s vbh_sha256=%s\n",
                       pabld_slot_suffix(s), store.Slots[s].SliceCount, store.Slots[s].VbhSize,
                       PablNoAvbAlgHashName(store.Slots[s].AlgorithmType), vh);
            }
        }
    }
    return 0;
}

int pabld_handle_migrate(int target_slot, char *err, size_t err_sz)
{
    char fail_stage[64] = "core_migrate";
    char fail_plugin[64] = {0};
    char fail_code[48] = "MIGRATE_FAILED";

    pthread_mutex_lock(&g_mig_lock);
    __atomic_store_n(&g_mig_active, 1, __ATOMIC_RELEASE);
    pabld_acquire_wakelock(1);
    pabld_reload_policy_fields_from_config();
    const pabld_config_t *cfg = pabld_cfg();
    const pabl_plugin_paths_t *pp = pabld_plugin_paths();

    if (target_slot != 0 && target_slot != 1) {
        snprintf(err, err_sz, "invalid target_slot %d", target_slot);
        goto fail;
    }
    if (target_slot == g_active_slot) {
        pabld_log_msg("INFO", "setActiveBootSlot(%d) targets current active slot %s -> passthrough (reset/cancel)",
                      target_slot, pabld_slot_suffix(g_active_slot));
        pabld_acquire_wakelock(0);
        __atomic_store_n(&g_mig_active, 0, __ATOMIC_RELEASE);
        pthread_mutex_unlock(&g_mig_lock);
        {
            pabl_plugin_exec_ctx_t rctx;
            pabld_build_plugin_exec_ctx(&rctx, PABL_EVT_OTA_RESET, g_active_slot,
                                        1 - g_active_slot, PABL_ROLLBACK_BUDGET_MS);
            (void)pabl_event_dispatch_async(pp, &rctx);
        }
        return 0;
    }

    pthread_mutex_lock(&g_ota_status_lock);
    int holes_ready = g_holes_ready;
    pthread_mutex_unlock(&g_ota_status_lock);
    if (!holes_ready) {
        snprintf(err, err_sz, "shadow GPT hole loop devices were not initialized");
        goto fail;
    }

    pabld_log_msg("INFO", "=== MIGRATE %s -> %s started ===",
                  pabld_slot_suffix(g_active_slot), pabld_slot_suffix(target_slot));

    /* 1. Pre-flight validate all pinned images */
    uint8_t pinned_shas[MAX_PINNED_PARTS][32];
    char pinned_paths[MAX_PINNED_PARTS][PATH_MAX];
    char target_devs[MAX_PINNED_PARTS][PATH_MAX];
    for (size_t i = 0; i < cfg->pinned_count; i++) {
        const pinned_part_cfg_t *pc = &cfg->pinned[i];
        snprintf(pinned_paths[i], sizeof(pinned_paths[i]), "%s/%s.img", PABL_PINNED_DIR, pc->part_base);
        if (pabld_verify_optional_sha256_sidecar(pinned_paths[i], pinned_shas[i], err, err_sz) != 0) {
            goto fail;
        }
        char part_slot[64];
        snprintf(part_slot, sizeof(part_slot), "%s%s", pc->part_base, pabld_slot_suffix(target_slot));
        if (pabld_resolve_real_part_dev(part_slot, target_devs[i], sizeof(target_devs[i])) != 0) {
            snprintf(err, err_sz, "cannot resolve target partition %s", part_slot);
            goto fail;
        }
        struct stat pst;
        if (stat(pinned_paths[i], &pst) != 0) {
            snprintf(err, err_sz, "cannot stat %s", pinned_paths[i]);
            goto fail;
        }
        int dfd = open(target_devs[i], O_RDONLY | O_CLOEXEC);
        uint64_t dsz = 0;
        if (dfd < 0 || pabld_get_fd_byte_size(dfd, &dsz) != 0 || pst.st_size <= 0 ||
            (uint64_t)pst.st_size > dsz) {
            if (dfd >= 0) close(dfd);
            snprintf(err, err_sz, "pinned %s size (%lld) invalid or exceeds target %s size (%llu)",
                     pinned_paths[i], (long long)pst.st_size, part_slot, (unsigned long long)dsz);
            goto fail;
        }
        close(dfd);
    }

    /* 1b. Dispatch ota_pre_migrate plugins */
    {
        pabl_plugin_exec_ctx_t pctx;
        pabld_build_plugin_exec_ctx(&pctx, PABL_EVT_OTA_PRE_MIGRATE, g_active_slot, target_slot,
                                    PABL_MIGRATE_PLUGIN_BUDGET_MS / 3);
        pabl_event_result_t ev_res;
        if (pabl_event_dispatch_sync(pp, &pctx, NULL, &ev_res) != 0 || ev_res.aborted) {
            snprintf(fail_stage, sizeof(fail_stage), "ota_pre_migrate");
            snprintf(fail_plugin, sizeof(fail_plugin), "%s",
                     ev_res.fail_plugin[0] ? ev_res.fail_plugin : "unknown");
            snprintf(fail_code, sizeof(fail_code), "%s",
                     ev_res.fail_code[0] ? ev_res.fail_code : "PRE_MIGRATE_ABORT");
            snprintf(err, err_sz, "[plugin:%s] %s: %s", fail_plugin, fail_code,
                     ev_res.fail_msg[0] ? ev_res.fail_msg : "ota_pre_migrate hook failed");
            goto fail;
        }
    }

    /* 2. Prepare front PABL-FB buffer and expected OEM pubkey from active slot */
    char act_boot_name[32], tgt_boot_name[32];
    char act_boot_dev[PATH_MAX], tgt_boot_dev[PATH_MAX];
    snprintf(act_boot_name, sizeof(act_boot_name), "boot%s", pabld_slot_suffix(g_active_slot));
    snprintf(tgt_boot_name, sizeof(tgt_boot_name), "boot%s", pabld_slot_suffix(target_slot));
    if (pabld_resolve_real_part_dev(act_boot_name, act_boot_dev, sizeof(act_boot_dev)) != 0 ||
        pabld_resolve_real_part_dev(tgt_boot_name, tgt_boot_dev, sizeof(tgt_boot_dev)) != 0) {
        snprintf(err, err_sz, "cannot resolve boot_a / boot_b block devices");
        goto fail;
    }

    uint8_t expected_pk[32];
    int has_expected_pk = 0;
    uint8_t *front_buf = NULL;
    size_t front_len = 0;

    {
        int afd = open(act_boot_dev, O_RDONLY | O_CLOEXEC);
        if (afd < 0) {
            snprintf(err, err_sz, "cannot open active %s", act_boot_dev);
            goto fail;
        }
        pabl_trailing_boot_meta_t act_meta;
        uint64_t front_end = 0;
        if (pabl_inspect_phys_boot_fd(afd, &act_meta, &front_end, &has_expected_pk,
                                      expected_pk, err, err_sz) != 0) {
            close(afd);
            goto fail;
        }
        if (!cfg->use_pinned_pabl_fb) {
            front_len = (size_t)front_end;
            front_buf = malloc(front_len);
            if (!front_buf) {
                close(afd);
                snprintf(err, err_sz, "oom allocating front PABL-FB");
                goto fail;
            }
            size_t done = 0;
            while (done < front_len) {
                ssize_t n = pread(afd, front_buf + done, front_len - done, (off_t)done);
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) continue;
                    free(front_buf);
                    close(afd);
                    snprintf(err, err_sz, "failed reading front PABL-FB from %s", act_boot_dev);
                    goto fail;
                }
                done += (size_t)n;
            }
        }
        close(afd);
    }

    if (cfg->use_pinned_pabl_fb) {
        char ppath[PATH_MAX];
        snprintf(ppath, sizeof(ppath), "%s/pabl_fb.img", PABL_PINNED_DIR);
        uint8_t p_sha[32];
        if (pabld_verify_optional_sha256_sidecar(ppath, p_sha, err, err_sz) != 0) {
            goto fail;
        }
        int pfd = open(ppath, O_RDONLY | O_CLOEXEC);
        uint64_t psz = 0;
        if (pfd < 0 || pabld_get_fd_byte_size(pfd, &psz) != 0 || psz > PABL_BOOT_META_OFFSET) {
            if (pfd >= 0) close(pfd);
            snprintf(err, err_sz, "invalid pinned pabl_fb.img");
            goto fail;
        }
        front_len = (size_t)psz;
        front_buf = malloc(front_len);
        if (!front_buf || read(pfd, front_buf, front_len) != (ssize_t)front_len) {
            free(front_buf);
            close(pfd);
            snprintf(err, err_sz, "failed reading pinned pabl_fb.img");
            goto fail;
        }
        close(pfd);
    }

    /* 3. Flush modified GPT holes to validated LUN4 whole-disk (if configured) */
    if (cfg->gpt_hole_count > 0) {
        char lun4_dev[PATH_MAX] = {0};
        uint64_t lun4_sz = 0;
        if (pabld_resolve_lun4_dev(cfg->gpt_holes, cfg->gpt_hole_count,
                                   lun4_dev, sizeof(lun4_dev), &lun4_sz,
                                   err, err_sz) != 0) {
            free(front_buf);
            goto fail;
        }
        pthread_mutex_lock(&g_ota_status_lock);
        char initial_lun4[PATH_MAX];
        snprintf(initial_lun4, sizeof(initial_lun4), "%s", g_lun4_dev);
        pthread_mutex_unlock(&g_ota_status_lock);
        if (initial_lun4[0] != '\0' && strcmp(initial_lun4, "none") != 0 &&
            strcmp(lun4_dev, initial_lun4) != 0) {
            free(front_buf);
            snprintf(err, err_sz, "LUN4 device changed unexpectedly (%s -> %s)",
                     initial_lun4, lun4_dev);
            goto fail;
        }

        int sde_had_fro = 0, sde_old_fro = 0, sde_old_blkro = 0;
        pabld_prepare_block_rw(lun4_dev, &sde_had_fro, &sde_old_fro, &sde_old_blkro);
        int sde_fd = open(lun4_dev, O_RDWR | O_CLOEXEC);
        if (sde_fd < 0) {
            pabld_restore_block_ro(lun4_dev, sde_had_fro, sde_old_fro, sde_old_blkro);
            free(front_buf);
            snprintf(err, err_sz, "open %s rw failed: %s", lun4_dev, strerror(errno));
            goto fail;
        }
        for (size_t i = 0; i < g_loop_count; i++) {
            shadow_loop_t *sl = &g_loops[i];
            if (!sl->is_hole) continue;
            if (sl->hole_index >= cfg->gpt_hole_count) continue;
            const pabl_gpt_hole_def_t *h = &cfg->gpt_holes[sl->hole_index];
            uint64_t byte_len = h->num_lbas * PABL_SECTOR_SIZE;

            int lfd = open(sl->loop_dev, O_RDONLY | O_CLOEXEC);
            if (lfd >= 0) {
                (void)ioctl(lfd, BLKFLSBUF, 0);
                close(lfd);
            }
            int bfd = open(sl->backing_path, O_RDONLY | O_CLOEXEC);
            if (bfd < 0) {
                close(sde_fd);
                pabld_restore_block_ro(lun4_dev, sde_had_fro, sde_old_fro, sde_old_blkro);
                free(front_buf);
                snprintf(err, err_sz, "open hole backing %s failed", sl->backing_path);
                goto fail;
            }
            uint8_t cur_sha[32];
            if (pabl_sha256_fd(bfd, 0, byte_len, cur_sha) != 0) {
                close(bfd);
                close(sde_fd);
                pabld_restore_block_ro(lun4_dev, sde_had_fro, sde_old_fro, sde_old_blkro);
                free(front_buf);
                snprintf(err, err_sz, "hash hole %s failed", h->name);
                goto fail;
            }
            if (memcmp(cur_sha, sl->init_sha256, 32) != 0) {
                if (pabld_copy_fd_region(bfd, 0, sde_fd, h->first_lba * PABL_SECTOR_SIZE, byte_len) != 0 ||
                    fsync(sde_fd) != 0) {
                    close(bfd);
                    close(sde_fd);
                    pabld_restore_block_ro(lun4_dev, sde_had_fro, sde_old_fro, sde_old_blkro);
                    free(front_buf);
                    snprintf(err, err_sz, "flush hole %s -> %s LBA %llu failed",
                             h->name, lun4_dev, (unsigned long long)h->first_lba);
                    goto fail;
                }
                (void)ioctl(sde_fd, BLKFLSBUF, 0);
                uint8_t rb_sha[32];
                if (pabl_sha256_fd(sde_fd, h->first_lba * PABL_SECTOR_SIZE, byte_len, rb_sha) != 0 ||
                    memcmp(rb_sha, cur_sha, 32) != 0) {
                    close(bfd);
                    close(sde_fd);
                    pabld_restore_block_ro(lun4_dev, sde_had_fro, sde_old_fro, sde_old_blkro);
                    free(front_buf);
                    snprintf(err, err_sz, "readback verify failed on GPT hole %s", h->name);
                    goto fail;
                }
                memcpy(sl->init_sha256, cur_sha, 32);
                pabld_log_msg("INFO", "Flushed & verified modified GPT hole %s -> %s LBA %llu",
                              h->name, lun4_dev, (unsigned long long)h->first_lba);
            }
            close(bfd);
        }
        close(sde_fd);
        pabld_restore_block_ro(lun4_dev, sde_had_fro, sde_old_fro, sde_old_blkro);
    } else {
        pabld_log_msg("INFO", "No GPT holes configured; skipping LUN4 hole flush");
    }

    /* 4. Archive pure stock target pinned partitions (abl, xbl) before overwriting */
    for (size_t i = 0; i < cfg->pinned_count; i++) {
        char bak_path[PATH_MAX];
        snprintf(bak_path, sizeof(bak_path), "%s/%s/%s.img",
                 PABL_STOCK_DIR, pabld_slot_name(target_slot), cfg->pinned[i].part_base);
        if (pabld_atomic_backup_partition(target_devs[i], bak_path, err, err_sz) != 0) {
            free(front_buf);
            goto fail;
        }
        pabld_log_msg("INFO", "Archived stock %s%s -> %s",
                      cfg->pinned[i].part_base, pabld_slot_suffix(target_slot), bak_path);
    }
    pabld_write_baseline_meta(target_slot, "CLEAN", "ota_auto_archive", "ota_pending");

    /* 5. Migrate PABL-FB + lossless TrailingBoot to target boot_<target> via staging file */
    {
        char stage_boot[PATH_MAX];
        snprintf(stage_boot, sizeof(stage_boot), "%s/stage_stock_boot.img", PABL_WORK_DIR);
        if (pabld_atomic_backup_partition(tgt_boot_dev, stage_boot, err, err_sz) != 0) {
            free(front_buf);
            goto fail;
        }
        capture_noavb_vbh_for_migration(target_slot, stage_boot);

        int boot_had_fro = 0, boot_old_fro = 0, boot_old_blkro = 0;
        pabld_prepare_block_rw(tgt_boot_dev, &boot_had_fro, &boot_old_fro, &boot_old_blkro);

        int sfd = open(stage_boot, O_RDONLY | O_CLOEXEC);
        int tfd = open(tgt_boot_dev, O_RDWR | O_CLOEXEC);
        uint8_t recon_sha[32];
        int rc = -1;
        if (sfd >= 0 && tfd >= 0) {
            rc = pabl_pack_lossless_trailing_boot(
                front_buf, front_len, sfd, tfd,
                (cfg->check_oem_pubkey && has_expected_pk) ? expected_pk : NULL,
                recon_sha, err, err_sz);
        } else {
            snprintf(err, err_sz, "open stage/target boot failed: %s", strerror(errno));
        }
        if (tfd >= 0) close(tfd);
        pabld_restore_block_ro(tgt_boot_dev, boot_had_fro, boot_old_fro, boot_old_blkro);
        if (sfd >= 0) close(sfd);
        unlink(stage_boot);
        {
            char sidecar[PATH_MAX];
            snprintf(sidecar, sizeof(sidecar), "%s.sha256", stage_boot);
            unlink(sidecar);
        }
        free(front_buf);
        front_buf = NULL;

        if (rc != 0) {
            goto fail;
        }
        char hex[65];
        pabl_sha256_hex(recon_sha, hex);
        pabld_log_msg("INFO", "Migrated PABL-FB + lossless TrailingBoot to %s (verified stock sha256=%s)",
                      tgt_boot_name, hex);
    }

    /* 6. Backfill pinned NO_AVB abl & xbl into target slot */
    for (size_t i = 0; i < cfg->pinned_count; i++) {
        if (pabld_write_file_to_block_verified(pinned_paths[i], target_devs[i],
                                               pinned_shas[i], err, err_sz) != 0) {
            goto fail;
        }
        pabld_log_msg("INFO", "Backfilled pinned %s -> %s (%s) & verified sha256",
                      pinned_paths[i], target_devs[i], cfg->pinned[i].part_base);
    }

    /* 6b. Dispatch ota_post_migrate plugins */
    {
        pabl_plugin_exec_ctx_t pctx;
        pabld_build_plugin_exec_ctx(&pctx, PABL_EVT_OTA_POST_MIGRATE, g_active_slot, target_slot,
                                    PABL_MIGRATE_PLUGIN_BUDGET_MS);
        pabl_event_result_t ev_res;
        if (pabl_event_dispatch_sync(pp, &pctx, NULL, &ev_res) != 0 || ev_res.aborted) {
            snprintf(fail_stage, sizeof(fail_stage), "ota_post_migrate");
            snprintf(fail_plugin, sizeof(fail_plugin), "%s",
                     ev_res.fail_plugin[0] ? ev_res.fail_plugin : "unknown");
            snprintf(fail_code, sizeof(fail_code), "%s",
                     ev_res.fail_code[0] ? ev_res.fail_code : "POST_MIGRATE_ABORT");
            snprintf(err, err_sz, "[plugin:%s] %s: %s", fail_plugin, fail_code,
                     ev_res.fail_msg[0] ? ev_res.fail_msg : "ota_post_migrate hook failed");
            goto fail;
        }
    }

    /* 7. Record migration completion */
    {
        int mfd = open(PABL_LAST_MIG_FILE, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (mfd >= 0) {
            dprintf(mfd, "from=%s\nto=%s\ntime=%lld\nstatus=OK\n",
                    pabld_slot_suffix(g_active_slot), pabld_slot_suffix(target_slot),
                    (long long)time(NULL));
            fsync(mfd);
            close(mfd);
        }
    }

    pabld_clear_last_error();
    pabld_update_module_prop_description(pabld_slot_suffix(target_slot));
    pabld_log_msg("INFO", "=== MIGRATE -> %s SUCCEEDED ===", pabld_slot_suffix(target_slot));
    pabld_acquire_wakelock(0);
    __atomic_store_n(&g_mig_active, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_mig_lock);
    return 0;

fail:
    pabld_record_last_error(err);
    pabld_update_module_prop_description(NULL);
    pabld_log_msg("ERROR", "=== MIGRATE FAILED (fail-closed): %s ===", err);
    {
        pabl_plugin_exec_ctx_t fctx;
        pabld_build_plugin_exec_ctx(&fctx, PABL_EVT_OTA_MIGRATE_FAILED, g_active_slot, target_slot,
                                    PABL_ROLLBACK_BUDGET_MS);
        snprintf(fctx.fail_stage, sizeof(fctx.fail_stage), "%s", fail_stage);
        snprintf(fctx.fail_plugin, sizeof(fctx.fail_plugin), "%s", fail_plugin);
        snprintf(fctx.fail_code, sizeof(fctx.fail_code), "%s", fail_code);
        pabl_plugin_sanitize_line(err, fctx.fail_msg, sizeof(fctx.fail_msg));
        (void)pabl_event_dispatch_sync(pp, &fctx, NULL, NULL);
    }
    pabld_acquire_wakelock(0);
    __atomic_store_n(&g_mig_active, 0, __ATOMIC_RELEASE);
    pthread_mutex_unlock(&g_mig_lock);
    return -1;
}

int pabld_handle_reload(size_t *out_loops, int *out_reinject_needed, char *err, size_t err_sz)
{
    if (out_reinject_needed) *out_reinject_needed = 0;
    pthread_mutex_lock(&g_mig_lock);
    pabld_ensure_dirs();
    pabld_load_config();
    if (g_active_slot < 0) {
        g_active_slot = pabld_detect_active_slot();
    }
    if (g_active_slot < 0) {
        if (err && err_sz) snprintf(err, err_sz, "cannot detect active boot slot");
        pthread_mutex_unlock(&g_mig_lock);
        return -1;
    }
    (void)pabld_capture_pinned_from_active(0, 1);

    pthread_mutex_lock(&g_ota_status_lock);
    g_holes_ready = 0;
    g_lun4_dev[0] = '\0';
    pthread_mutex_unlock(&g_ota_status_lock);

    if (setup_shadow_devices() != 0) {
        pabld_record_last_error("shadow loop setup failed");
        pabld_update_module_prop_description(NULL);
        if (err && err_sz) snprintf(err, err_sz, "setup_shadow_devices failed");
        pthread_mutex_unlock(&g_mig_lock);
        return -1;
    }

    size_t loops = g_loop_count;
    pthread_mutex_lock(&g_ota_status_lock);
    g_holes_ready = 1;
    pthread_mutex_unlock(&g_ota_status_lock);
    if (out_reinject_needed) *out_reinject_needed = 1;

    pabld_clear_last_error();
    pabld_update_module_prop_description(NULL);
    pabld_log_msg("INFO", "RELOAD succeeded (active_slot=%s, pinned=%zu, loops=%zu)",
                  pabld_slot_suffix(g_active_slot), pabld_cfg()->pinned_count, loops);
    if (out_loops) *out_loops = loops;
    pthread_mutex_unlock(&g_mig_lock);
    {
        const pabl_plugin_paths_t *pp = pabld_plugin_paths();
        pabl_plugin_exec_ctx_t rctx;
        pabld_build_plugin_exec_ctx(&rctx, PABL_EVT_CONFIG_RELOAD, g_active_slot,
                                    1 - g_active_slot, 15000);
        (void)pabl_event_dispatch_async(pp, &rctx);
    }
    return 0;
}
