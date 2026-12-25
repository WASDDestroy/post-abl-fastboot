#ifndef PABL_NOAVB_VBH_CAPTURE_H
#define PABL_NOAVB_VBH_CAPTURE_H

/* This capture module is userspace code (pabld and host tests). */
#ifndef PABL_HOST_BUILD
#define PABL_HOST_BUILD 1
#endif

#include <Library/NoAvbStockVbhRecord.h>

/* Resolve a stock AVB chain partition (without _a/_b suffix) to a path. */
typedef int (*pabl_noavb_open_part_fn)(void *ctx, const char *name,
                                       char *out_path, size_t out_size);

int pabl_noavb_vbh_capture(int root_fd, int boot_fd, unsigned target_slot,
                           uint64_t captured_unix,
                           pabl_noavb_open_part_fn open_part, void *ctx,
                           PABL_NO_AVB_VBH_RECORD *out,
                           char *err, size_t err_sz);
#endif
