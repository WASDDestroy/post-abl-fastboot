/* Read-only stock AVB chain capture for the NO_AVB dynamic VBH record.
 * No GPT or partition writes happen here; inputs are ordinary read-only fds. */
#define PABL_HOST_BUILD 1
#include "common.h"
#include "noavb_vbh_capture.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define VBH_MAX_BLOB (8U * 1024U * 1024U)

typedef struct {
    char name[64];
    uint8_t *blob;
    uint32_t size;
    uint8_t sha[32];
} vbh_slice_t;

static void set_vbh_err(char *err, size_t err_sz, const char *fmt, ...)
{
    if (!err || err_sz == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, err_sz, fmt, ap);
    va_end(ap);
}

static int pread_exact(int fd, void *buf, size_t len, uint64_t off)
{
    uint8_t *p = (uint8_t *)buf;
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, p + done, len - done, (off_t)(off + done));
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        if (n == 0) { errno = EIO; return -1; }
        done += (size_t)n;
    }
    return 0;
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t be64(const uint8_t *p)
{
    return ((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4);
}

static void sha_buf(const uint8_t *buf, size_t len, uint8_t out[32])
{
    pabl_sha256_ctx_t ctx;
    pabl_sha256_init(&ctx);
    pabl_sha256_update(&ctx, buf, len);
    pabl_sha256_final(&ctx, out);
}

static int get_file_size(int fd, uint64_t *out)
{
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0) return -1;
    *out = (uint64_t)st.st_size;
    return 0;
}

static int read_avb_at(int fd, uint64_t off, uint8_t **out, uint32_t *out_len,
                       char *err, size_t err_sz, const char *what)
{
    uint8_t hdr[256];
    uint64_t auth, aux, total;
    uint8_t *buf;
    if (pread_exact(fd, hdr, sizeof(hdr), off) != 0) {
        set_vbh_err(err, err_sz, "%s: read AVB header failed: %s", what, strerror(errno));
        return -1;
    }
    if (memcmp(hdr, "AVB0", 4) != 0) {
        set_vbh_err(err, err_sz, "%s: AVB0 magic not found", what);
        return -1;
    }
    auth = be64(hdr + 12);
    aux = be64(hdr + 20);
    if (auth > VBH_MAX_BLOB || aux > VBH_MAX_BLOB || 256ULL + auth + aux > VBH_MAX_BLOB) {
        set_vbh_err(err, err_sz, "%s: implausible AVB size", what);
        return -1;
    }
    total = 256ULL + auth + aux;
    buf = (uint8_t *)malloc((size_t)total);
    if (!buf) {
        set_vbh_err(err, err_sz, "%s: out of memory", what);
        return -1;
    }
    if (pread_exact(fd, buf, (size_t)total, off) != 0) {
        int e = errno;
        free(buf);
        set_vbh_err(err, err_sz, "%s: read %llu AVB bytes failed: %s", what,
                    (unsigned long long)total, strerror(e));
        return -1;
    }
    *out = buf;
    *out_len = (uint32_t)total;
    return 0;
}

static int read_boot_embedded_avb(int boot_fd, uint8_t **out, uint32_t *out_len,
                                  char *err, size_t err_sz)
{
    uint64_t file_size = 0;
    uint8_t footer[64];
    uint64_t vb_off, vb_size;
    if (get_file_size(boot_fd, &file_size) != 0 || file_size < 4096) {
        set_vbh_err(err, err_sz, "boot: invalid file size");
        return -1;
    }
    if (pread_exact(boot_fd, footer, sizeof(footer), file_size - sizeof(footer)) != 0 ||
        memcmp(footer, "AVBf", 4) != 0) {
        set_vbh_err(err, err_sz, "boot: AVBf footer not found");
        return -1;
    }
    vb_off = be64(footer + 20);
    vb_size = be64(footer + 28);
    if (vb_off > file_size || vb_size == 0 || vb_size > VBH_MAX_BLOB ||
        vb_off > file_size - vb_size) {
        set_vbh_err(err, err_sz, "boot: invalid embedded VBMeta range");
        return -1;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)vb_size);
    if (!buf) {
        set_vbh_err(err, err_sz, "boot: out of memory");
        return -1;
    }
    if (pread_exact(boot_fd, buf, (size_t)vb_size, vb_off) != 0 ||
        vb_size < 256 || memcmp(buf, "AVB0", 4) != 0) {
        int e = errno;
        free(buf);
        set_vbh_err(err, err_sz, "boot: embedded AVB read failed: %s", strerror(e));
        return -1;
    }
    if (256ULL + be64(buf + 12) + be64(buf + 20) != vb_size) {
        set_vbh_err(err, err_sz, "boot: footer/vbmeta size mismatch");
        free(buf);
        return -1;
    }
    *out = buf;
    *out_len = (uint32_t)vb_size;
    return 0;
}

static int valid_slice_name(const uint8_t *p, size_t n)
{
    if (n == 0 || n >= 32) return 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t c = p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return 0;
    }
    return 1;
}

static int property_lookup(const uint8_t *vbm, uint32_t vbm_len,
                           const char *key, const uint8_t **value, size_t *value_len)
{
    uint64_t auth, aux, d_off, d_size, pos;
    const uint8_t *desc;
    size_t key_len = strlen(key);
    if (vbm_len < 256 || memcmp(vbm, "AVB0", 4) != 0) return 0;
    auth = be64(vbm + 12);
    aux = be64(vbm + 20);
    if (256ULL + auth + aux > vbm_len) return 0;
    d_off = be64(vbm + 96);
    d_size = be64(vbm + 104);
    if (d_off > aux || d_size > aux - d_off) return 0;
    desc = vbm + 256 + auth + d_off;
    pos = 0;
    while (pos + 16 <= d_size) {
        uint64_t tag = be64(desc + pos);
        uint64_t follow = be64(desc + pos + 8);
        if (follow > d_size - pos - 16) return 0;
        const uint8_t *body = desc + pos + 16;
        if (tag == 0) {
            uint64_t kl, vl;
            if (follow < 18) return 0;
            kl = be64(body);
            vl = be64(body + 8);
            if (kl > follow - 16 || vl > follow - 16 - kl) return 0;
            const uint8_t *kp = body + 16;
            const uint8_t *vp = kp + kl + 1;
            if (vp > body + follow || vl > (uint64_t)(body + follow - vp)) return 0;
            if (kl == key_len && memcmp(kp, key, key_len) == 0) {
                *value = vp;
                *value_len = (size_t)vl;
                return 1;
            }
        }
        pos += 16 + follow;
    }
    return 0;
}

static int parse_boot_os_spl(const uint8_t *vbm, uint32_t len,
                             uint32_t *out_os, uint32_t *out_spl,
                             char *err, size_t err_sz)
{
    const uint8_t *v = NULL;
    size_t vl = 0;
    uint32_t major = 0, minor = 0, sub = 0, sep = 0;
    if (!property_lookup(vbm, len, "com.android.build.boot.os_version", &v, &vl) ||
        vl == 0 || vl > 16) {
        set_vbh_err(err, err_sz, "boot AVB: os_version property missing");
        return -1;
    }
    for (size_t i = 0; i < vl; i++) {
        if (v[i] == '.') { if (++sep > 2) goto bad_os; }
        else if (v[i] < '0' || v[i] > '9') goto bad_os;
        else if (sep == 0) major = major * 10 + (uint32_t)(v[i] - '0');
        else if (sep == 1) minor = minor * 10 + (uint32_t)(v[i] - '0');
        else sub = sub * 10 + (uint32_t)(v[i] - '0');
    }
    if (major == 0 || major >= 128 || minor >= 128 || sub >= 128) goto bad_os;
    *out_os = (major << 14) | (minor << 7) | sub;

    if (!property_lookup(vbm, len, "com.android.build.boot.security_patch", &v, &vl) ||
        vl != 10 || v[4] != '-' || v[7] != '-') {
        set_vbh_err(err, err_sz, "boot AVB: security_patch property missing/invalid");
        return -1;
    }
    uint32_t year = 0, month = 0, day = 0;
    for (int i = 0; i < 10; i++) {
        if (i == 4 || i == 7) continue;
        if (v[i] < '0' || v[i] > '9') {
            set_vbh_err(err, err_sz, "boot AVB: invalid security_patch digits");
            return -1;
        }
        if (i < 4) year = year * 10 + (uint32_t)(v[i] - '0');
        else if (i < 7) month = month * 10 + (uint32_t)(v[i] - '0');
        else day = day * 10 + (uint32_t)(v[i] - '0');
    }
    if (year < 2000 || year > 2127 || month == 0 || month > 12 || day == 0 || day > 31) {
        set_vbh_err(err, err_sz, "boot AVB: invalid security_patch date");
        return -1;
    }
    *out_spl = (day << 11) | ((year - 2000) << 4) | month;
    return 0;
bad_os:
    set_vbh_err(err, err_sz, "boot AVB: invalid os_version");
    return -1;
}

int pabl_noavb_vbh_capture(int root_fd, int boot_fd, unsigned target_slot,
                           uint64_t captured_unix,
                           pabl_noavb_open_part_fn open_part, void *ctx,
                           PABL_NO_AVB_VBH_RECORD *out,
                           char *err, size_t err_sz)
{
    vbh_slice_t slices[PABL_NO_AVB_VBH_MAX_SLICES];
    size_t count = 0;
    uint8_t *root = NULL, *boot = NULL;
    uint32_t root_len = 0, boot_len = 0;
    uint64_t auth, aux, d_off, d_size, pos;
    const uint8_t *desc;
    pabl_sha256_ctx_t all;
    uint64_t total = 0;
    int have_boot = 0, rc = -1;
    uint32_t os_version = 0, security_patch = 0;

    memset(slices, 0, sizeof(slices));
    if (!out || root_fd < 0 || boot_fd < 0 || target_slot > 1 || captured_unix == 0) {
        set_vbh_err(err, err_sz, "capture: invalid argument");
        return -1;
    }
    memset(out, 0, sizeof(*out));
    if (read_avb_at(root_fd, 0, &root, &root_len, err, err_sz, "root vbmeta") != 0) goto done;
    if (read_boot_embedded_avb(boot_fd, &boot, &boot_len, err, err_sz) != 0) goto done;
    if (parse_boot_os_spl(boot, boot_len, &os_version, &security_patch, err, err_sz) != 0) goto done;
    auth = be64(root + 12);
    aux = be64(root + 20);
    d_off = be64(root + 96);
    d_size = be64(root + 104);
    if (d_off > aux || d_size > aux - d_off) {
        set_vbh_err(err, err_sz, "root vbmeta: bad descriptor range");
        goto done;
    }
    snprintf(slices[count].name, sizeof(slices[count].name), "vbmeta");
    slices[count].blob = root;
    slices[count].size = root_len;
    sha_buf(root, root_len, slices[count].sha);
    root = NULL;
    count++;
    desc = (const uint8_t *)slices[0].blob + 256 + auth + d_off;
    pos = 0;
    while (pos + 16 <= d_size) {
        uint64_t tag = be64(desc + pos);
        uint64_t follow = be64(desc + pos + 8);
        const uint8_t *body;
        if (follow > d_size - pos - 16) {
            set_vbh_err(err, err_sz, "root vbmeta: descriptor overflow");
            goto done;
        }
        body = desc + pos + 16;
        if (tag == 4) {
            uint64_t nl, pkl;
            char name[64];
            if (follow < 76) {
                set_vbh_err(err, err_sz, "root vbmeta: short chain descriptor");
                goto done;
            }
            nl = be32(body + 4);
            pkl = be32(body + 8);
            if (nl == 0 || nl >= sizeof(name) || pkl == 0 ||
                76 + nl > follow || pkl > follow - 76 - nl ||
                !valid_slice_name(body + 76, (size_t)nl)) {
                set_vbh_err(err, err_sz, "root vbmeta: invalid chain descriptor");
                goto done;
            }
            if (count >= PABL_NO_AVB_VBH_MAX_SLICES) {
                set_vbh_err(err, err_sz, "root vbmeta: too many chain slices");
                goto done;
            }
            memcpy(name, body + 76, (size_t)nl);
            name[nl] = '\0';
            vbh_slice_t *s = &slices[count];
            snprintf(s->name, sizeof(s->name), "%s", name);
            if (strcmp(name, "boot") == 0) {
                s->blob = boot;
                s->size = boot_len;
                boot = NULL;
                have_boot = 1;
            } else {
                char path[PATH_MAX];
                int fd = -1;
                if (!open_part) {
                    set_vbh_err(err, err_sz, "chain %s: no partition resolver", name);
                    goto done;
                }
                if (open_part(ctx, name, path, sizeof(path)) != 0) {
                    set_vbh_err(err, err_sz, "chain %s: stock partition not found", name);
                    goto done;
                }
                fd = open(path, O_RDONLY | O_CLOEXEC);
                if (fd < 0) {
                    set_vbh_err(err, err_sz, "chain %s: open %s failed: %s", name, path, strerror(errno));
                    goto done;
                }
                int rr = read_avb_at(fd, 0, &s->blob, &s->size, err, err_sz, name);
                close(fd);
                if (rr != 0) goto done;
            }
            sha_buf(s->blob, s->size, s->sha);
            count++;
        }
        pos += 16 + follow;
    }
    if (count < 2 || !have_boot) {
        set_vbh_err(err, err_sz, "root vbmeta: required chain slices missing");
        goto done;
    }
    pabl_sha256_init(&all);
    for (size_t i = 0; i < count; i++) {
        if (slices[i].size == 0 || total + slices[i].size > 0xffffffffULL) {
            set_vbh_err(err, err_sz, "chain size overflow");
            goto done;
        }
        pabl_sha256_update(&all, slices[i].blob, slices[i].size);
        total += slices[i].size;
    }
    out->Magic = PABL_NO_AVB_VBH_RECORD_MAGIC;
    out->Version = PABL_NO_AVB_VBH_RECORD_VERSION;
    out->Flags = PABL_NO_AVB_VBH_FLAG_VALID;
    out->TargetSlot = (uint8_t)target_slot;
    out->OsVersion = os_version;
    out->SecurityPatch = security_patch;
    out->SliceCount = (uint32_t)count;
    out->VbhSize = (uint32_t)total;
    out->CapturedUnixTime = captured_unix;
    pabl_sha256_final(&all, out->VbhDigest);
    memcpy(out->RootDigest, slices[0].sha, 32);
    for (size_t i = 0; i < count; i++) {
        out->SliceSizes[i] = slices[i].size;
        snprintf(out->SliceNames[i], sizeof(out->SliceNames[i]), "%s", slices[i].name);
    }
    PablNoAvbVbhSealRecord(out);
    {
        const char *why = PablNoAvbVbhValidateRecord(out);
        if (why) {
            set_vbh_err(err, err_sz, "captured record invalid: %s", why);
            goto done;
        }
    }
    rc = 0;
done:
    for (size_t i = 0; i < count; i++) free(slices[i].blob);
    free(root);
    free(boot);
    if (rc != 0) memset(out, 0, sizeof(*out));
    return rc;
}
