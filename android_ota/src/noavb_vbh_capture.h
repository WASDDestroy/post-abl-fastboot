#ifndef PABL_NOAVB_VBH_CAPTURE_H
#define PABL_NOAVB_VBH_CAPTURE_H

/* This capture module is userspace code (pabld and host tests). */
#ifndef PABL_HOST_BUILD
#define PABL_HOST_BUILD 1
#endif

#include <Library/NoAvbStockVbhRecord.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PABL_AVB_VBMETA_HEADER_SIZE 256U
#define PABL_AVB_VBMETA_MAX_SIZE    65536U

typedef struct {
    uint32_t req_major;
    uint32_t req_minor;
    uint64_t auth_size;
    uint64_t aux_size;
    uint32_t algorithm_type;
    uint64_t hash_offset;
    uint64_t hash_size;
    uint64_t sig_offset;
    uint64_t sig_size;
    uint64_t pk_offset;
    uint64_t pk_size;
    uint64_t pkm_offset;
    uint64_t pkm_size;
    uint64_t desc_offset;
    uint64_t desc_size;
    uint64_t rollback_index;
    uint32_t flags;
    uint32_t rollback_index_location;
    size_t   total_size;
} pabl_avb_vbmeta_hdr_t;

typedef struct {
    char     part_name[48];
    char     source[64];
    uint32_t size;
    uint8_t  algorithm_type;
    int      pk_matched;
    int      hash_ok;
    int      used_stock_ovr;
    uint8_t  sha256[32];
} pabl_noavb_slice_info_t;

typedef struct {
    PABL_NO_AVB_VBH_SLOT_RECORD record;
    size_t                      slice_count;
    pabl_noavb_slice_info_t     slices[PABL_NO_AVB_VBH_MAX_SLICES];
    int                         all_chain_keys_match;
    int                         all_hashes_ok;
} pabl_noavb_vbh_detail_t;

/* Callback to read an AVB0 slice for (part_name, slot_suffix).
 * - When is_top_vbmeta != 0, part_name is "vbmeta" and expected_pk is NULL.
 * - For chained partitions, expected_pk/expected_pk_len come from the top-level
 *   AvbChainPartitionDescriptor so the resolver can prefer a clean stock archive
 *   when the live physical partition was replaced (e.g. TWRP recovery or GKI boot).
 */
typedef int (*pabl_noavb_read_slice_fn)(void *ctx,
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
                                        size_t err_sz);

int pabl_avb_parse_vbmeta_header(const uint8_t *buf, size_t len,
                                 pabl_avb_vbmeta_hdr_t *out_hdr,
                                 char *err, size_t err_sz);

int pabl_avb_verify_vbmeta_hash(const uint8_t *buf, size_t len,
                                const pabl_avb_vbmeta_hdr_t *hdr);

int pabl_avb_vbmeta_matches_pk(const uint8_t *buf, size_t len,
                               const uint8_t *expected_pk, size_t expected_pk_len);

int pabl_avb_extract_vbmeta_from_fd(int fd, int look_for_footer,
                                    uint8_t *out_buf, size_t max_buf,
                                    size_t *out_len,
                                    uint32_t *out_boot_hdr_os_ver,
                                    uint32_t *out_boot_hdr_spl,
                                    char *err, size_t err_sz);

int pabl_noavb_vbh_compute_slot(unsigned target_slot,
                                uint64_t captured_unix,
                                int require_strict_chain_auth,
                                pabl_noavb_read_slice_fn reader,
                                void *reader_ctx,
                                pabl_noavb_vbh_detail_t *out_detail,
                                char *err, size_t err_sz);

/* Convenience wrapper given explicit top-level vbmeta fd + boot fd + base-name path resolver.
 * Resolves chained partitions per standard AOSP libavb rules (footer lookup for non-vbmeta*
 * partitions, offset 0 for vbmeta* partitions, block device BLKGETSIZE64 & TrailingBoot aware).
 */
typedef int (*pabl_noavb_open_part_fn)(void *ctx, const char *part_name,
                                       const char *slot_suffix,
                                       char *out_path, size_t out_size);

int pabl_noavb_vbh_capture(int root_fd, int boot_fd, unsigned target_slot,
                           uint64_t captured_unix,
                           pabl_noavb_open_part_fn open_part, void *ctx,
                           PABL_NO_AVB_VBH_SLOT_RECORD *out,
                           char *err, size_t err_sz);

#ifdef __cplusplus
}
#endif

#endif /* PABL_NOAVB_VBH_CAPTURE_H */
