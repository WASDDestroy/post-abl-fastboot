#define _GNU_SOURCE
#include "common.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    const char *tmp_path = "/tmp/pabl_test_misc_hint.bin";
    uint8_t orig[65536];
    for (size_t i = 0; i < sizeof(orig); i++) {
        orig[i] = (uint8_t)((i * 37U + 13U) & 0xFFU);
    }
    /* Plant sentinel signatures at 0x0000 (BCB), 0x1000 (PABL cfg), 0x8000 (VAB) */
    memcpy(orig + 0x0000, "bootonce-bootloader", 19);
    memcpy(orig + 0x1000, "PABL_SENTINEL_1000", 18);
    memcpy(orig + 0x8000, "VAB_SENTINEL_8000", 17);

    int fd = open(tmp_path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    assert(fd >= 0);
    assert(write(fd, orig, sizeof(orig)) == (ssize_t)sizeof(orig));
    fsync(fd);

    char err[256] = {0};
    pabl_update_hint_t out;
    int state = -99;

    /* 1. Uninitialized region (magic != PABU) -> EMPTY */
    assert(pabl_read_update_hint_fd(fd, &out, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_EMPTY);

    /* 2. Write hint and verify round-trip */
    pabl_update_hint_t in;
    memset(&in, 0, sizeof(in));
    in.flags = PABL_UPD_FLAG_ENABLED | PABL_UPD_FLAG_MODULE_UPD;
    in.latest_pabl_ver_code = 123U;
    in.dismissed_ver_code = 0U;
    in.latest_mod_ver_code = 124U;
    in.checked_unix_time = 1797350400U;
    snprintf(in.latest_pabl_ver_name, sizeof(in.latest_pabl_ver_name), "v0.4.0-rc1");
    snprintf(in.latest_mod_ver_name, sizeof(in.latest_mod_ver_name), "v0.4.0");
    assert(pabl_write_update_hint_fd(fd, &in, err, sizeof(err)) == 0);

    assert(pabl_read_update_hint_fd(fd, &out, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_VALID);
    assert(out.magic == PABL_UPD_MISC_MAGIC);
    assert(out.struct_version == PABL_UPD_MISC_VERSION);
    assert(out.flags == in.flags);
    assert(out.latest_pabl_ver_code == 123U);
    assert(out.dismissed_ver_code == 0U);
    assert(out.latest_mod_ver_code == 124U);
    assert(out.checked_unix_time == 1797350400U);
    assert(strcmp(out.latest_pabl_ver_name, "v0.4.0-rc1") == 0);
    assert(strcmp(out.latest_mod_ver_name, "v0.4.0") == 0);

    /* 3. Update dismiss field */
    in.dismissed_ver_code = 123U;
    assert(pabl_write_update_hint_fd(fd, &in, err, sizeof(err)) == 0);
    assert(pabl_read_update_hint_fd(fd, &out, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_VALID);
    assert(out.dismissed_ver_code == 123U);

    /* 4. Reject invalid version name */
    pabl_update_hint_t bad = in;
    snprintf(bad.latest_pabl_ver_name, sizeof(bad.latest_pabl_ver_name), "v0.4.0\"bad");
    assert(pabl_write_update_hint_fd(fd, &bad, err, sizeof(err)) != 0);

    /* 5. Verify bytes outside [0x2000 .. 0x207F] are completely untouched */
    uint8_t cur[65536];
    assert(pread(fd, cur, sizeof(cur), 0) == (ssize_t)sizeof(cur));
    assert(memcmp(cur, orig, PABL_UPD_MISC_OFFSET) == 0);
    assert(memcmp(cur + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  orig + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  sizeof(orig) - (PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t))) == 0);

    /* 6. Corrupt one byte inside hint -> CORRUPT */
    uint8_t byte_flip = cur[PABL_UPD_MISC_OFFSET + 12] ^ 0x01U;
    assert(pwrite(fd, &byte_flip, 1, PABL_UPD_MISC_OFFSET + 12) == 1);
    assert(pabl_read_update_hint_fd(fd, &out, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_CORRUPT);

    /* 7. Clear hint -> EMPTY and outside bytes still untouched */
    assert(pabl_clear_update_hint_fd(fd, err, sizeof(err)) == 0);
    assert(pabl_read_update_hint_fd(fd, &out, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_EMPTY);
    assert(pread(fd, cur, sizeof(cur), 0) == (ssize_t)sizeof(cur));
    assert(memcmp(cur, orig, PABL_UPD_MISC_OFFSET) == 0);
    assert(memcmp(cur + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  orig + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  sizeof(orig) - (PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t))) == 0);

    /* 8. RTC anchor uninitialized -> EMPTY */
    pabl_rtc_anchor_t rtc_out;
    int rtc_state = -99;
    assert(pabl_read_rtc_anchor_fd(fd, &rtc_out, &rtc_state, err, sizeof(err)) == 0);
    assert(rtc_state == PABL_RTC_STATE_EMPTY);

    /* 9. Write RTC anchor alongside update hint and verify coexistence */
    assert(pabl_write_update_hint_fd(fd, &in, err, sizeof(err)) == 0);

    pabl_rtc_anchor_t rtc_in;
    memset(&rtc_in, 0, sizeof(rtc_in));
    rtc_in.flags = PABL_RTC_FLAG_VALID;
    rtc_in.anchor_rtc_raw = 123456789U;
    rtc_in.tz_offset_sec = 28800;
    rtc_in.anchor_utc_sec = 1797358897LL;
    assert(pabl_write_rtc_anchor_fd(fd, &rtc_in, err, sizeof(err)) == 0);

    assert(pabl_read_rtc_anchor_fd(fd, &rtc_out, &rtc_state, err, sizeof(err)) == 0);
    assert(rtc_state == PABL_RTC_STATE_VALID);
    assert(rtc_out.magic == PABL_RTC_MISC_MAGIC);
    assert(rtc_out.struct_version == PABL_RTC_MISC_VERSION);
    assert(rtc_out.flags == PABL_RTC_FLAG_VALID);
    assert(rtc_out.anchor_rtc_raw == 123456789U);
    assert(rtc_out.tz_offset_sec == 28800);
    assert(rtc_out.anchor_utc_sec == 1797358897LL);

    /* Update hint at 0x2000 must still be valid and clearing it must keep RTC anchor at 0x2100 */
    assert(pabl_read_update_hint_fd(fd, &out, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_VALID);
    assert(pabl_clear_update_hint_fd(fd, err, sizeof(err)) == 0);
    assert(pabl_read_rtc_anchor_fd(fd, &rtc_out, &rtc_state, err, sizeof(err)) == 0);
    assert(rtc_state == PABL_RTC_STATE_VALID);
    assert(rtc_out.anchor_utc_sec == 1797358897LL);

    /* 10. Reject invalid RTC anchor inputs */
    pabl_rtc_anchor_t bad_rtc = rtc_in;
    bad_rtc.anchor_rtc_raw = 0U;
    assert(pabl_write_rtc_anchor_fd(fd, &bad_rtc, err, sizeof(err)) != 0);
    bad_rtc = rtc_in;
    bad_rtc.anchor_utc_sec = 1000LL;
    assert(pabl_write_rtc_anchor_fd(fd, &bad_rtc, err, sizeof(err)) != 0);
    bad_rtc = rtc_in;
    bad_rtc.tz_offset_sec = 99999;
    assert(pabl_write_rtc_anchor_fd(fd, &bad_rtc, err, sizeof(err)) != 0);

    /* 11. Corrupt one byte inside RTC anchor -> CORRUPT */
    assert(pread(fd, cur, sizeof(cur), 0) == (ssize_t)sizeof(cur));
    uint8_t rtc_flip = cur[PABL_RTC_MISC_OFFSET + 8] ^ 0x01U;
    assert(pwrite(fd, &rtc_flip, 1, PABL_RTC_MISC_OFFSET + 8) == 1);
    assert(pabl_read_rtc_anchor_fd(fd, &rtc_out, &rtc_state, err, sizeof(err)) == 0);
    assert(rtc_state == PABL_RTC_STATE_CORRUPT);

    /* 12. Clear RTC anchor -> EMPTY, update hint intact, outside [0x2000..0x213F] untouched */
    assert(pabl_write_update_hint_fd(fd, &in, err, sizeof(err)) == 0);
    assert(pabl_write_rtc_anchor_fd(fd, &rtc_in, err, sizeof(err)) == 0);
    assert(pabl_clear_rtc_anchor_fd(fd, err, sizeof(err)) == 0);
    assert(pabl_read_rtc_anchor_fd(fd, &rtc_out, &rtc_state, err, sizeof(err)) == 0);
    assert(rtc_state == PABL_RTC_STATE_EMPTY);
    assert(pabl_read_update_hint_fd(fd, &out, &state, err, sizeof(err)) == 0);
    assert(state == PABL_HINT_STATE_VALID);
    assert(pabl_clear_update_hint_fd(fd, err, sizeof(err)) == 0);

    assert(pread(fd, cur, sizeof(cur), 0) == (ssize_t)sizeof(cur));
    assert(memcmp(cur, orig, PABL_UPD_MISC_OFFSET) == 0);
    assert(memcmp(cur + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  orig + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  PABL_RTC_MISC_OFFSET - (PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t))) == 0);
    assert(memcmp(cur + PABL_RTC_MISC_OFFSET + sizeof(pabl_rtc_anchor_t),
                  orig + PABL_RTC_MISC_OFFSET + sizeof(pabl_rtc_anchor_t),
                  sizeof(orig) - (PABL_RTC_MISC_OFFSET + sizeof(pabl_rtc_anchor_t))) == 0);

    /* 13. misc+0x1000 sentinel ("PABL_SENTINEL_1000") -> CORRUPT (unknown version),
     * fails closed on arm, and zeroed block -> EMPTY. */
    pabl_misc_cfg_t cfg_out;
    int cfg_state = -99;
    assert(pabl_read_misc_cfg_fd(fd, &cfg_out, &cfg_state, err, sizeof(err)) == 0);
    assert(cfg_state == PABL_CFG_STATE_CORRUPT);
    assert(pabl_arm_oneshot_pabl_fd(fd, &cfg_out, err, sizeof(err)) != 0);

    uint8_t zero_cfg[sizeof(pabl_misc_cfg_t)];
    memset(zero_cfg, 0, sizeof(zero_cfg));
    assert(pwrite(fd, zero_cfg, sizeof(zero_cfg), PABL_CFG_MISC_OFFSET) == (ssize_t)sizeof(zero_cfg));
    fsync(fd);
    assert(pabl_read_misc_cfg_fd(fd, &cfg_out, &cfg_state, err, sizeof(err)) == 0);
    assert(cfg_state == PABL_CFG_STATE_EMPTY);

    /* 14. Arm one-shot on empty misc+0x1000 -> writes defaults with one_shot_action=1 */
    assert(pabl_arm_oneshot_pabl_fd(fd, &cfg_out, err, sizeof(err)) == 0);
    assert(cfg_out.magic == PABL_CFG_MISC_MAGIC);
    assert(cfg_out.version == PABL_CFG_MISC_VERSION);
    assert(cfg_out.primary_boot_esp == PABL_PRIMARY_BOOT_FASTBOOT);
    assert(cfg_out.one_shot_action == PABL_ONESHOT_FASTBOOT_MENU);
    assert(cfg_out.disable_screen_log == 0U);
    assert(cfg_out.record_early_klog == 0U);
    assert(pabl_read_misc_cfg_fd(fd, &cfg_out, &cfg_state, err, sizeof(err)) == 0);
    assert(cfg_state == PABL_CFG_STATE_VALID);
    assert(cfg_out.one_shot_action == PABL_ONESHOT_FASTBOOT_MENU);

    /* 15. Preserve existing primary_boot_esp, screen/klog flags, and reserved bytes */
    assert(pabl_write_update_hint_fd(fd, &in, err, sizeof(err)) == 0);
    assert(pabl_write_rtc_anchor_fd(fd, &rtc_in, err, sizeof(err)) == 0);

    pabl_misc_cfg_t cfg_custom;
    memset(&cfg_custom, 0, sizeof(cfg_custom));
    cfg_custom.magic = PABL_CFG_MISC_MAGIC;
    cfg_custom.version = PABL_CFG_MISC_VERSION;
    cfg_custom.primary_boot_esp = PABL_PRIMARY_BOOT_ANDROID;
    cfg_custom.one_shot_action = PABL_ONESHOT_NONE;
    cfg_custom.disable_screen_log = 1U;
    cfg_custom.record_early_klog = 1U;
    for (size_t i = 0; i < sizeof(cfg_custom.reserved); i++) {
        cfg_custom.reserved[i] = (uint8_t)(0xA0U + i);
    }
    cfg_custom.crc32 = pabl_crc32_update(0U, &cfg_custom, offsetof(pabl_misc_cfg_t, crc32));
    assert(pwrite(fd, &cfg_custom, sizeof(cfg_custom), PABL_CFG_MISC_OFFSET) == (ssize_t)sizeof(cfg_custom));
    fsync(fd);

    assert(pabl_arm_oneshot_pabl_fd(fd, &cfg_out, err, sizeof(err)) == 0);
    assert(cfg_out.primary_boot_esp == PABL_PRIMARY_BOOT_ANDROID);
    assert(cfg_out.one_shot_action == PABL_ONESHOT_FASTBOOT_MENU);
    assert(cfg_out.disable_screen_log == 1U);
    assert(cfg_out.record_early_klog == 1U);
    assert(memcmp(cfg_out.reserved, cfg_custom.reserved, sizeof(cfg_custom.reserved)) == 0);
    assert(strcmp(pabl_primary_boot_name(cfg_out.primary_boot_esp), "Android (Trailing Boot)") == 0);
    assert(strcmp(pabl_primary_boot_name(PABL_PRIMARY_BOOT_ESP), "UEFI ESP") == 0);

    /* 16. Corrupt byte inside misc+0x1000 -> CORRUPT, then arming recovers to defaults */
    assert(pread(fd, cur, sizeof(cur), 0) == (ssize_t)sizeof(cur));
    uint8_t cfg_flip = cur[PABL_CFG_MISC_OFFSET + 8] ^ 0x01U;
    assert(pwrite(fd, &cfg_flip, 1, PABL_CFG_MISC_OFFSET + 8) == 1);
    assert(pabl_read_misc_cfg_fd(fd, &cfg_out, &cfg_state, err, sizeof(err)) == 0);
    assert(cfg_state == PABL_CFG_STATE_CORRUPT);
    assert(pabl_arm_oneshot_pabl_fd(fd, &cfg_out, err, sizeof(err)) == 0);
    assert(cfg_out.primary_boot_esp == PABL_PRIMARY_BOOT_FASTBOOT);
    assert(cfg_out.one_shot_action == PABL_ONESHOT_FASTBOOT_MENU);
    assert(cfg_out.disable_screen_log == 0U);
    assert(cfg_out.record_early_klog == 0U);

    /* 17. Unsupported version -> fail closed without modifying misc */
    pabl_misc_cfg_t cfg_v2 = cfg_custom;
    cfg_v2.version = 2U;
    assert(pwrite(fd, &cfg_v2, sizeof(cfg_v2), PABL_CFG_MISC_OFFSET) == (ssize_t)sizeof(cfg_v2));
    fsync(fd);
    assert(pabl_read_misc_cfg_fd(fd, &cfg_out, &cfg_state, err, sizeof(err)) == 0);
    assert(cfg_state == PABL_CFG_STATE_CORRUPT);
    assert(pabl_arm_oneshot_pabl_fd(fd, &cfg_out, err, sizeof(err)) != 0);
    assert(pread(fd, cur, sizeof(cur), 0) == (ssize_t)sizeof(cur));
    assert(memcmp(cur + PABL_CFG_MISC_OFFSET, &cfg_v2, sizeof(cfg_v2)) == 0);

    /* 18. Verify bytes outside [0x1000..0x101F] and [0x2000..0x213F] remain untouched */
    assert(pabl_clear_update_hint_fd(fd, err, sizeof(err)) == 0);
    assert(pabl_clear_rtc_anchor_fd(fd, err, sizeof(err)) == 0);
    assert(pread(fd, cur, sizeof(cur), 0) == (ssize_t)sizeof(cur));
    assert(memcmp(cur, orig, PABL_CFG_MISC_OFFSET) == 0);
    assert(memcmp(cur + PABL_CFG_MISC_OFFSET + sizeof(pabl_misc_cfg_t),
                  orig + PABL_CFG_MISC_OFFSET + sizeof(pabl_misc_cfg_t),
                  PABL_UPD_MISC_OFFSET - (PABL_CFG_MISC_OFFSET + sizeof(pabl_misc_cfg_t))) == 0);
    assert(memcmp(cur + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  orig + PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t),
                  PABL_RTC_MISC_OFFSET - (PABL_UPD_MISC_OFFSET + sizeof(pabl_update_hint_t))) == 0);
    assert(memcmp(cur + PABL_RTC_MISC_OFFSET + sizeof(pabl_rtc_anchor_t),
                  orig + PABL_RTC_MISC_OFFSET + sizeof(pabl_rtc_anchor_t),
                  sizeof(orig) - (PABL_RTC_MISC_OFFSET + sizeof(pabl_rtc_anchor_t))) == 0);

    /* 19. Strict 'pabl'-only property reboot interception matcher */
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,pabl") == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,pabl,userrequested") == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1pabl") == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1pabl,userrequested") == 1);

    assert(pabl_prop_requests_pabl_reboot(NULL, "reboot,pabl") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", NULL) == 0);
    assert(pabl_prop_requests_pabl_reboot("", "") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,pabl-fb") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,pabl2") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,pab") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,PABL") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,esp") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,android") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,bootloader") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,recovery") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,fastboot") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,edl") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "shutdown,pabl") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", "reboot,recovery,pabl") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "0pabl") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1pabl-fb") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1pabl2") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1esp") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1android") == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.shutdown.requested", "1recovery") == 0);
    assert(pabl_prop_requests_pabl_reboot("init.svc.vold", "stopping") == 0);
    assert(pabl_prop_requests_pabl_reboot("init.svc.vold", "reboot,pabl") == 0);

    /* 20. /dev/kmsg 'init: Received sys.powerctl=...' parser and shutdown command check */
    char kmsg_val[64];
    assert(pabl_extract_kmsg_powerctl(
               "14,10820,337734248,-,caller=T240;init: Received sys.powerctl='reboot,pabl' from pid: 2491 (/apex/com.android.adbd/bin/adbd)\n",
               kmsg_val, sizeof(kmsg_val)) == 1);
    assert(strcmp(kmsg_val, "reboot,pabl") == 0);
    assert(pabl_powerctl_is_shutdown_cmd(kmsg_val) == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", kmsg_val) == 1);

    assert(pabl_extract_kmsg_powerctl(
               "14,10821,337734300,-,caller=T240;init: Received sys.powerctl='reboot,pabl,userrequested' from pid: 1000 (system_server)\n SUBSYSTEM=misc\n",
               kmsg_val, sizeof(kmsg_val)) == 1);
    assert(strcmp(kmsg_val, "reboot,pabl,userrequested") == 0);
    assert(pabl_powerctl_is_shutdown_cmd(kmsg_val) == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", kmsg_val) == 1);

    assert(pabl_extract_kmsg_powerctl(
               "14,10822,337734400,-,caller=T240;init: Received sys.powerctl='reboot' from pid: 2491 (adbd)\n",
               kmsg_val, sizeof(kmsg_val)) == 1);
    assert(strcmp(kmsg_val, "reboot") == 0);
    assert(pabl_powerctl_is_shutdown_cmd(kmsg_val) == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", kmsg_val) == 0);

    assert(pabl_extract_kmsg_powerctl(
               "14,10823,337734500,-,caller=T240;init: Received sys.powerctl='shutdown,userrequested' from pid: 1000\n",
               kmsg_val, sizeof(kmsg_val)) == 1);
    assert(strcmp(kmsg_val, "shutdown,userrequested") == 0);
    assert(pabl_powerctl_is_shutdown_cmd(kmsg_val) == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", kmsg_val) == 0);

    assert(pabl_extract_kmsg_powerctl(
               "14,10824,337734600,-,caller=T240;init: Received sys.powerctl='1' from pid: 999\n",
               kmsg_val, sizeof(kmsg_val)) == 1);
    assert(strcmp(kmsg_val, "1") == 0);
    assert(pabl_powerctl_is_shutdown_cmd(kmsg_val) == 0);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", kmsg_val) == 0);

    assert(pabl_extract_kmsg_powerctl(
               "14,10825,337734700,-,caller=T240;init: Received sys.powerctl='reboot,pabl-fb' from pid: 2491\n",
               kmsg_val, sizeof(kmsg_val)) == 1);
    assert(strcmp(kmsg_val, "reboot,pabl-fb") == 0);
    assert(pabl_powerctl_is_shutdown_cmd(kmsg_val) == 1);
    assert(pabl_prop_requests_pabl_reboot("sys.powerctl", kmsg_val) == 0);

    assert(pabl_extract_kmsg_powerctl(NULL, kmsg_val, sizeof(kmsg_val)) == 0);
    assert(pabl_extract_kmsg_powerctl("14,1,2,-;init: Received sys.powerctl='reboot,pabl' from pid: 1\n", NULL, 16) == 0);
    assert(pabl_extract_kmsg_powerctl("14,1,2,-;init: Received sys.powerctl='reboot,pabl' from pid: 1\n", kmsg_val, 0) == 0);
    assert(pabl_extract_kmsg_powerctl("14,1,2,-;init: Received sys.powerctl='reboot,pabl' from pid: 1\n", kmsg_val, 5) == 0);
    assert(pabl_extract_kmsg_powerctl("no_semicolon_here", kmsg_val, sizeof(kmsg_val)) == 0);
    assert(pabl_extract_kmsg_powerctl("14,1,2,-;foo init: Received sys.powerctl='reboot,pabl' from pid: 1\n", kmsg_val, sizeof(kmsg_val)) == 0);
    assert(pabl_extract_kmsg_powerctl("14,1,2,-;init: Received sys.powerctl='reboot,pabl' missing suffix\n", kmsg_val, sizeof(kmsg_val)) == 0);
    assert(pabl_extract_kmsg_powerctl("14,1,2,-;init: Received sys.powerctl='' from pid: 1\n", kmsg_val, sizeof(kmsg_val)) == 0);
    assert(pabl_extract_kmsg_powerctl("14,1,2,-;init: Received sys.powerctl='reboot,pabl\r' from pid: 1\n", kmsg_val, sizeof(kmsg_val)) == 0);

    assert(pabl_powerctl_is_shutdown_cmd("reboot") == 1);
    assert(pabl_powerctl_is_shutdown_cmd("reboot,pabl") == 1);
    assert(pabl_powerctl_is_shutdown_cmd("shutdown") == 1);
    assert(pabl_powerctl_is_shutdown_cmd("shutdown,thermal") == 1);
    assert(pabl_powerctl_is_shutdown_cmd(NULL) == 0);
    assert(pabl_powerctl_is_shutdown_cmd("") == 0);
    assert(pabl_powerctl_is_shutdown_cmd("1") == 0);
    assert(pabl_powerctl_is_shutdown_cmd("reboot2") == 0);
    assert(pabl_powerctl_is_shutdown_cmd("shutdown2") == 0);
    assert(pabl_powerctl_is_shutdown_cmd("pabl") == 0);

    /* 21. Boot version stamp (PABV at misc+0x2200) + coexistence with PABU (0x2000) & PABR (0x2100) */
    {
        pabl_update_hint_t uh;
        memset(&uh, 0, sizeof(uh));
        uh.flags = PABL_UPD_FLAG_ENABLED;
        uh.latest_pabl_ver_code = 250U;
        snprintf(uh.latest_pabl_ver_name, sizeof(uh.latest_pabl_ver_name), "v2.5.0");
        assert(pabl_write_update_hint_fd(fd, &uh, err, sizeof(err)) == 0);

        pabl_rtc_anchor_t ra;
        memset(&ra, 0, sizeof(ra));
        ra.flags = PABL_RTC_FLAG_VALID;
        ra.anchor_rtc_raw = 123456U;
        ra.tz_offset_sec = 28800;
        ra.anchor_utc_sec = 1766678400LL;
        assert(pabl_write_rtc_anchor_fd(fd, &ra, err, sizeof(err)) == 0);

        pabl_boot_ver_stamp_t vs_out;
        int vs_state = -99;
        assert(pabl_read_boot_ver_stamp_fd(fd, &vs_out, &vs_state, err, sizeof(err)) == 0);
        assert(vs_state == PABL_VER_STATE_EMPTY);

        pabl_boot_ver_stamp_t vs_in;
        memset(&vs_in, 0, sizeof(vs_in));
        vs_in.ver_code = 198U;
        vs_in.boot_slot = 1U;
        snprintf(vs_in.ver_name, sizeof(vs_in.ver_name), "v2.2.0\nignored");
        assert(pabl_write_boot_ver_stamp_fd(fd, &vs_in, err, sizeof(err)) == 0);

        assert(pabl_read_boot_ver_stamp_fd(fd, &vs_out, &vs_state, err, sizeof(err)) == 0);
        assert(vs_state == PABL_VER_STATE_VALID);
        assert(vs_out.ver_code == 198U);
        assert(vs_out.boot_slot == 1U);
        assert(strcmp(vs_out.ver_name, "v2.2.0") == 0);

        /* Verify PABU (0x2000) and PABR (0x2100) remained untouched */
        pabl_update_hint_t uh_chk;
        int uh_st = 0;
        assert(pabl_read_update_hint_fd(fd, &uh_chk, &uh_st, err, sizeof(err)) == 0);
        assert(uh_st == PABL_HINT_STATE_VALID && uh_chk.latest_pabl_ver_code == 250U);

        pabl_rtc_anchor_t ra_chk;
        int ra_st = 0;
        assert(pabl_read_rtc_anchor_fd(fd, &ra_chk, &ra_st, err, sizeof(err)) == 0);
        assert(ra_st == PABL_RTC_STATE_VALID && ra_chk.anchor_rtc_raw == 123456U);

        /* Corrupt CRC at misc+0x2200 -> PABL_VER_STATE_CORRUPT */
        uint8_t flip = 0xFFU;
        assert(pwrite(fd, &flip, 1, (off_t)(PABL_VER_MISC_OFFSET + 8ULL)) == 1);
        assert(pabl_read_boot_ver_stamp_fd(fd, &vs_out, &vs_state, err, sizeof(err)) == 0);
        assert(vs_state == PABL_VER_STATE_CORRUPT);
    }

    close(fd);
    unlink(tmp_path);
    printf("test_misc_hint: ALL PASSED\n");
    return 0;
}
