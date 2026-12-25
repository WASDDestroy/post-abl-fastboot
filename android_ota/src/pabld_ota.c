#define _GNU_SOURCE
#include "pabld_ota.h"
#include "noavb_vbh_capture.h"
#include "pabld_baseline.h"
#include "pabld_config.h"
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

/* ---- NO_AVB dynamic stock VBMeta chain capture (read-only inputs) ---- */
#define NOAVB_VBH_FILE PABL_WORK_DIR "/noavb_vbh.bin"
#define NOAVB_VBH_RECORD_BLOCK_SIZE 4096U

typedef struct {
    unsigned target_slot;
} noavb_vbh_open_ctx_t;

static int noavb_vbh_has_hole(void)
{
    const pabld_config_t *cfg = pabld_cfg();
    for (size_t i = 0; i < cfg->gpt_hole_count; i++) {
        if (strcmp(cfg->gpt_holes[i].name, "vbmeta_a") == 0 ||
            strcmp(cfg->gpt_holes[i].name, "vbmeta_b") == 0) return 1;
    }
    return 0;
}

static int noavb_vbh_open_target_stock(void *vctx, const char *base,
                                       char *out_path, size_t out_sz)
{
    noavb_vbh_open_ctx_t *c = (noavb_vbh_open_ctx_t *)vctx;
    const char *suffix = pabld_slot_suffix((int)c->target_slot);
    char part[64];
    if (strlen(base) + strlen(suffix) >= sizeof(part)) return -1;
    snprintf(part, sizeof(part), "%s%s", base, suffix);
    /* The pre-migration GPT hole image is an untouched physical stock copy. */
    for (size_t i = 0; i < g_loop_count; i++) {
        if (g_loops[i].is_hole && strcmp(g_loops[i].byname_name, part) == 0) {
            if (strlen(g_loops[i].backing_path) >= out_sz) return -1;
            snprintf(out_path, out_sz, "%s", g_loops[i].backing_path);
            return 0;
        }
    }
    /* Non-hole chain members come from the real target slot, never patched loops. */
    return pabld_resolve_real_part_dev(part, out_path, out_sz);
}

static int noavb_vbh_write_all(int fd, const void *buf, size_t len, uint64_t off)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pwrite(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) { errno = EIO; return -1; }
        done += (size_t)n;
    }
    return 0;
}

static int noavb_vbh_read_exact(int fd, void *buf, size_t len, uint64_t off)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        if (n == 0) { errno = EIO; return -1; }
        done += (size_t)n;
    }
    return 0;
}

static int noavb_vbh_clear_files(void)
{
    static const char *const paths[] = {
        NOAVB_VBH_FILE,
        NOAVB_VBH_FILE ".tmp",
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        if (unlink(paths[i]) != 0 && errno != ENOENT) return -1;
    }
    return 0;
}

static void noavb_vbh_clear_all(void)
{
    (void)noavb_vbh_clear_files();
    char misc_path[PATH_MAX];
    if (pabld_resolve_real_part_dev("misc", misc_path, sizeof(misc_path)) == 0) {
        struct stat st;
        int is_blk = (stat(misc_path, &st) == 0 && S_ISBLK(st.st_mode));
        int had_fro = 0, old_fro = 0, old_blkro = 0;
        if (is_blk) pabld_prepare_block_rw(misc_path, &had_fro, &old_fro, &old_blkro);
        int fd = open(misc_path, O_RDWR | O_CLOEXEC);
        if (fd >= 0) {
            uint8_t zero[NOAVB_VBH_RECORD_BLOCK_SIZE];
            memset(zero, 0, sizeof(zero));
            uint64_t fsz = 0;
            if (pabld_get_fd_byte_size(fd, &fsz) == 0 &&
                fsz >= PABL_NO_AVB_VBH_MISC_OFFSET + sizeof(zero) &&
                noavb_vbh_write_all(fd, zero, sizeof(zero), PABL_NO_AVB_VBH_MISC_OFFSET) == 0) {
                (void)fsync(fd);
            }
            close(fd);
        }
        if (is_blk) pabld_restore_block_ro(misc_path, had_fro, old_fro, old_blkro);
    }
}

static int noavb_vbh_store(const PABL_NO_AVB_VBH_RECORD *rec, char *err, size_t err_sz)
{
    uint8_t block[NOAVB_VBH_RECORD_BLOCK_SIZE];
    memset(block, 0, sizeof(block));
    if (sizeof(*rec) > sizeof(block)) {
        snprintf(err, err_sz, "VBH record larger than storage block");
        return -1;
    }
    memcpy(block, rec, sizeof(*rec));
    const char *tmp = NOAVB_VBH_FILE ".tmp";
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        snprintf(err, err_sz, "open %s failed: %s", tmp, strerror(errno));
        return -1;
    }
    int ok = noavb_vbh_write_all(fd, block, sizeof(block), 0) == 0 && fsync(fd) == 0;
    int saved = errno;
    close(fd);
    if (!ok) {
        snprintf(err, err_sz, "write/fsync %s failed: %s", tmp, strerror(saved));
        return -1;
    }
    if (rename(tmp, NOAVB_VBH_FILE) != 0) {
        snprintf(err, err_sz, "rename %s failed: %s", NOAVB_VBH_FILE, strerror(errno));
        return -1;
    }

    char misc_path[PATH_MAX];
    if (pabld_resolve_real_part_dev("misc", misc_path, sizeof(misc_path)) != 0) {
        snprintf(err, err_sz, "cannot resolve misc partition");
        return -1;
    }
    struct stat st;
    int is_blk = (stat(misc_path, &st) == 0 && S_ISBLK(st.st_mode));
    int had_fro = 0, old_fro = 0, old_blkro = 0;
    if (is_blk) pabld_prepare_block_rw(misc_path, &had_fro, &old_fro, &old_blkro);
    fd = open(misc_path, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        snprintf(err, err_sz, "open %s R/W failed: %s", misc_path, strerror(errno));
        if (is_blk) pabld_restore_block_ro(misc_path, had_fro, old_fro, old_blkro);
        return -1;
    }
    uint64_t fsz = 0;
    if (pabld_get_fd_byte_size(fd, &fsz) != 0 ||
        fsz < PABL_NO_AVB_VBH_MISC_OFFSET + sizeof(block)) {
        snprintf(err, err_sz, "%s too small for misc+0x%llx",
                 misc_path, (unsigned long long)PABL_NO_AVB_VBH_MISC_OFFSET);
        close(fd);
        if (is_blk) pabld_restore_block_ro(misc_path, had_fro, old_fro, old_blkro);
        return -1;
    }
    ok = noavb_vbh_write_all(fd, block, sizeof(block), PABL_NO_AVB_VBH_MISC_OFFSET) == 0 && fsync(fd) == 0;
    saved = errno;
    uint8_t rb[NOAVB_VBH_RECORD_BLOCK_SIZE];
    if (ok) {
        ok = noavb_vbh_read_exact(fd, rb, sizeof(rb), PABL_NO_AVB_VBH_MISC_OFFSET) == 0 &&
             memcmp(rb, block, sizeof(block)) == 0;
        if (!ok) saved = EIO;
    }
    close(fd);
    if (is_blk) pabld_restore_block_ro(misc_path, had_fro, old_fro, old_blkro);
    if (!ok) {
        snprintf(err, err_sz, "misc+0x%llx write/readback verify failed: %s",
                 (unsigned long long)PABL_NO_AVB_VBH_MISC_OFFSET, strerror(saved));
        return -1;
    }
    return 0;
}

static void capture_noavb_vbh_for_migration(int target_slot, const char *stage_boot)
{
    char cerr[256] = {0};
    if (target_slot != 0 && target_slot != 1) return;
    if (!noavb_vbh_has_hole()) {
        pabld_log_msg("INFO", "NO_AVB VBH: no vbmeta GPT hole configured; static baseline only");
        return;
    }
    char root_name[32];
    char root_path[PATH_MAX] = {0};
    snprintf(root_name, sizeof(root_name), "vbmeta%s", pabld_slot_suffix(target_slot));
    noavb_vbh_open_ctx_t octx = { .target_slot = (unsigned)target_slot };
    if (noavb_vbh_open_target_stock(&octx, "vbmeta", root_path, sizeof(root_path)) != 0) {
        snprintf(cerr, sizeof(cerr), "target stock %s not found", root_name);
        goto failed;
    }
    int root_fd = open(root_path, O_RDONLY | O_CLOEXEC);
    int boot_fd = open(stage_boot, O_RDONLY | O_CLOEXEC);
    if (root_fd < 0 || boot_fd < 0) {
        snprintf(cerr, sizeof(cerr), "open root/boot stock failed: %s", strerror(errno));
        if (root_fd >= 0) close(root_fd);
        if (boot_fd >= 0) close(boot_fd);
        goto failed;
    }
    PABL_NO_AVB_VBH_RECORD rec;
    uint64_t now = (uint64_t)time(NULL);
    int crc = pabl_noavb_vbh_capture(root_fd, boot_fd, (unsigned)target_slot, now,
                                     noavb_vbh_open_target_stock, &octx, &rec, cerr, sizeof(cerr));
    close(root_fd);
    close(boot_fd);
    if (crc != 0) goto failed;
    if (noavb_vbh_store(&rec, cerr, sizeof(cerr)) != 0) goto failed;
    char hex[65];
    pabl_sha256_hex(rec.VbhDigest, hex);
    pabld_log_msg("INFO", "NO_AVB VBH: captured stock target%s chain slices=%u size=%u sha256=%s os=0x%x spl=0x%x -> misc+0x%llx",
                  pabld_slot_suffix(target_slot), rec.SliceCount, rec.VbhSize, hex,
                  rec.OsVersion, rec.SecurityPatch,
                  (unsigned long long)PABL_NO_AVB_VBH_MISC_OFFSET);
    return;
failed:
    pabld_log_msg("WARN", "NO_AVB VBH: stock capture skipped (%s); record invalidated, next boot keeps live or version-matched fallback",
                  cerr[0] ? cerr : "unknown error");
    noavb_vbh_clear_all();
}

typedef struct {
    unsigned    target_slot;
    const char *vbmeta_path;
    const char *recovery_path;
    const char *vbmeta_system_path;
} noavb_vbh_manual_ctx_t;

static int noavb_vbh_manual_resolver(void *vctx, const char *base,
                                     char *out, size_t out_sz)
{
    const noavb_vbh_manual_ctx_t *m = (const noavb_vbh_manual_ctx_t *)vctx;
    const char *explicit_path = NULL;
    if (strcmp(base, "vbmeta") == 0) explicit_path = m->vbmeta_path;
    else if (strcmp(base, "recovery") == 0) explicit_path = m->recovery_path;
    else if (strcmp(base, "vbmeta_system") == 0) explicit_path = m->vbmeta_system_path;
    if (explicit_path && explicit_path[0]) {
        int n = snprintf(out, out_sz, "%s", explicit_path);
        return (n > 0 && (size_t)n < out_sz) ? 0 : -1;
    }
    noavb_vbh_open_ctx_t fallback = { .target_slot = m->target_slot };
    return noavb_vbh_open_target_stock(&fallback, base, out, out_sz);
}

int pabld_cmd_capture_vbh(int argc, char **argv)
{
    const char *slot_arg = "active";
    const char *root_path = NULL;
    const char *boot_path = NULL;
    const char *recovery_path = NULL;
    const char *system_path = NULL;
    for (int i = 2; i < argc; i++) {
        const char *opt = argv[i];
        const char **dst = NULL;
        if (strcmp(opt, "--slot") == 0) dst = &slot_arg;
        else if (strcmp(opt, "--vbmeta") == 0) dst = &root_path;
        else if (strcmp(opt, "--boot") == 0) dst = &boot_path;
        else if (strcmp(opt, "--recovery") == 0) dst = &recovery_path;
        else if (strcmp(opt, "--vbmeta-system") == 0) dst = &system_path;
        if (!dst || i + 1 >= argc) {
            fprintf(stderr, "capture-vbh: unknown option or missing value: %s\n", opt);
            return 2;
        }
        *dst = argv[++i];
    }
    if (!root_path || !root_path[0] || !boot_path || !boot_path[0] || !slot_arg || !slot_arg[0]) {
        fprintf(stderr,
                "Usage: %s capture-vbh --slot active|a|b --vbmeta <stock_vbmeta.img> --boot <stock_boot.img> "
                "[--recovery <stock_recovery.img>] [--vbmeta-system <stock_vbmeta_system.img>]\n"
                "  Pass unmodified images from the new firmware. Omitted recovery/vbmeta-system are read from the selected physical slot.\n",
                argv[0]);
        return 2;
    }
    pabld_load_config();
    pabld_ensure_plugin_paths_init(argv[0]);
    pabld_ensure_dirs();
    int target_slot = -1;
    if (strcasecmp(slot_arg, "active") == 0) {
        target_slot = pabld_detect_active_slot();
    } else if (strcasecmp(slot_arg, "a") == 0) {
        target_slot = 0;
    } else if (strcasecmp(slot_arg, "b") == 0) {
        target_slot = 1;
    }
    if (target_slot != 0 && target_slot != 1) {
        fprintf(stderr, "capture-vbh: invalid slot '%s' (use active, a or b)\n", slot_arg);
        return 2;
    }
    if (!noavb_vbh_has_hole()) {
        fprintf(stderr, "capture-vbh: device has no configured NO_AVB vbmeta GPT hole; refusing to store an unused record\n");
        return 1;
    }
    int root_fd = open(root_path, O_RDONLY | O_CLOEXEC);
    if (root_fd < 0) {
        fprintf(stderr, "capture-vbh: open --vbmeta %s failed: %s; invalidated existing record\n",
                root_path, strerror(errno));
        noavb_vbh_clear_all();
        return 1;
    }
    int boot_fd = open(boot_path, O_RDONLY | O_CLOEXEC);
    if (boot_fd < 0) {
        fprintf(stderr, "capture-vbh: open --boot %s failed: %s; invalidated existing record\n",
                boot_path, strerror(errno));
        close(root_fd);
        noavb_vbh_clear_all();
        return 1;
    }
    noavb_vbh_manual_ctx_t mctx = {
        .target_slot = (unsigned)target_slot,
        .vbmeta_path = root_path,
        .recovery_path = recovery_path,
        .vbmeta_system_path = system_path,
    };
    PABL_NO_AVB_VBH_RECORD rec;
    char cerr[256] = {0};
    uint64_t now = (uint64_t)time(NULL);
    int crc = pabl_noavb_vbh_capture(root_fd, boot_fd, (unsigned)target_slot, now,
                                     noavb_vbh_manual_resolver, &mctx, &rec, cerr, sizeof(cerr));
    close(root_fd);
    close(boot_fd);
    if (crc != 0) {
        fprintf(stderr, "capture-vbh: capture failed: %s; invalidated existing record\n",
                cerr[0] ? cerr : "unknown error");
        noavb_vbh_clear_all();
        return 1;
    }
    if (noavb_vbh_store(&rec, cerr, sizeof(cerr)) != 0) {
        fprintf(stderr, "capture-vbh: store failed: %s\n", cerr[0] ? cerr : "unknown error");
        noavb_vbh_clear_all();
        return 1;
    }
    char hex[65] = {0};
    pabl_sha256_hex(rec.VbhDigest, hex);
    printf("capture-vbh: captured slot=%s slices=%u size=%u os=0x%x spl=0x%x vbmeta_chain_sha256=%s\n",
           pabld_slot_suffix(target_slot), rec.SliceCount, rec.VbhSize,
           rec.OsVersion, rec.SecurityPatch, hex);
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
