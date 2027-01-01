// SPDX-License-Identifier: BSD-2-Clause-Patent
// Weak hidden absence defaults for optional SM8550/sheng peripherals and XNU hooks
// not yet enabled on Meizu 20 Classic (m2381). Any real component compiled later
// overrides its symbol automatically without duplicate-symbol conflicts.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define W __attribute__((weak, visibility("hidden")))

/* Optional ArmCpu / XNU scheduler & idle hooks */
W int (*arm64_platform_idle_enter_hook)(void *, int, uint64_t, uint64_t) = 0;
W void (*arm64_platform_idle_resume_hook)(void *) = 0;
W void (*arm64_platform_sleep_hook)(int) = 0;
W uint32_t sheng_cpu_idle_mach = 0;
W volatile uint32_t sheng_idle_disallowed = 0;
W volatile uint64_t sheng_idle_enter = 0;
W volatile uint64_t sheng_idle_sigp_cleared = 0;
W volatile uint64_t sheng_idle_sigp_refused = 0;
W int sheng_edge_prime_cpu = -1;
W volatile uint32_t sheng_sched_low_power = 0;
W uint32_t sheng_sched_cpu_running_role(int cpuid) { (void)cpuid; return 0; }
W bool sheng_sched_has_active_gpu_render(void) { return false; }
W void sheng_sched_note_gpu_client_thread(void) {}

/* Optional latency / trace XNU hooks */
W bool (*sheng_pmu_fixup)(void *) = 0;
W void (*sheng_sb_wait_hook)(unsigned, uint64_t, unsigned, int, uint32_t) = 0;
W uint64_t sheng_sb_wait_tid = 0;
W void (*sheng_unnest_hook)(uint64_t, uint64_t) = 0;
W void (*sheng_user_exit_hook)(int, int, uint32_t, uint64_t, const char *, const char *) = 0;
W void (*sheng_user_fault_hook)(int, const int64_t *, unsigned) = 0;

/* Optional pmap / SMMU / Adreno helper hooks */
W unsigned int native_pmap_user_mappings(uint32_t ppnum, void **a, uint64_t *b, char *c) {
    (void)ppnum; (void)a; (void)b; (void)c; return 0;
}
W bool sm8550_apps_smmu_lock(void) { return false; }
W void sm8550_apps_smmu_unlock(void) {}

/* Optional DPU9 UBWC / vblank / external display / standby / panel power */
W bool native_dpu_ubwc_ready(void) { return false; }
W bool native_dpu_query_ubwc_surface(uint64_t a, uint32_t *b, uint32_t *c, uint32_t *d, uint32_t *e) {
    (void)a; (void)b; (void)c; (void)d; (void)e; return false;
}
W bool native_dpu_retain_ubwc_companion(uint64_t a, void **b, uint32_t *c, uint32_t *d) {
    (void)a; (void)b; (void)c; (void)d; return false;
}
W bool native_dpu_ubwc_companion_matches(uint64_t a, const void *b, bool c) {
    (void)a; (void)b; (void)c; return false;
}
W void native_dpu_set_scanout_slot(unsigned slot, uint64_t phys) { (void)slot; (void)phys; }
W void sheng_dpu_vblank_arm(void) {}
W volatile uint64_t sheng_dpu_vblank_last_abs = 0;
W int sheng_dpu_vblank_register(void (*cb)(void *), void *ctx) { (void)cb; (void)ctx; return -1; }
W void *sheng_external_display_allocate(void) { return 0; }
W volatile uint32_t native_external_display_active = 0;
W int sheng_display_standby_control(int set, int val) { (void)set; (void)val; return -1; }
W bool sheng_display_standby_mmio_ready(void) { return true; }
W void sheng_display_standby_notify(int state) { (void)state; }
W void sheng_display_standby_wait_awake(void) {}
W int sheng_panel_power_control(int set, int val) { (void)set; (void)val; return -1; }

/* Optional USB-C / UCSI / DP AltMode */
W bool sheng_dp_altmode_is_acked(void) { return false; }
W void sheng_dp_altmode_note_sent(void) {}
W void sheng_dp_altmode_receive(const void *p, uint32_t n) { (void)p; (void)n; }
W void sheng_dp_altmode_reset_link(void) {}
W void sheng_dp_altmode_start(void) {}
W int sheng_dp_control(int set, int val) { (void)set; (void)val; return -1; }
W bool sheng_dp_is_active(void) { return false; }

/* Optional peripherals: buttons, ALS, FastRPC, TFTP, backlight, keyboard, LED, Wi-Fi, touch charger */
W void sheng_als_attach(void) {}
W volatile uint32_t sheng_als_enabled = 0;
W void sheng_backlight_policy_refresh(void) {}
W void sheng_fastrpc_start(void) {}
W void sheng_tftp_attach(void) {}
W void sheng_kb_backlight_apply(uint32_t lvl) { (void)lvl; }
W void sheng_led_refresh(void) {}
W void sheng_touch_charger_changed(int on) { (void)on; }
W void sheng_wifi_awdl_panel_power(int on) { (void)on; }

/* C++ init symbol weak stub for optional ShengExternalDisplay */
__asm__(
    ".text\n.p2align 2\n"
    ".weak_definition __GLOBAL__sub_I_ShengExternalDisplay.cpp\n"
    ".private_extern __GLOBAL__sub_I_ShengExternalDisplay.cpp\n"
    "__GLOBAL__sub_I_ShengExternalDisplay.cpp:\n"
    "  ret\n"
);

/* Optional sleep/quiesce hooks for peripherals not yet built on m2381 (referenced weak_import by ShengSleep/ButtonProbe) */
W void sheng_wifi_awdl_sleep_quiesce(void) {}
W void sheng_wifi_sleep_radio(int sleeping) { (void)sleeping; }
W void sheng_display_standby_sleep_quiesce(void) {}
W void sheng_display_standby_wake_async(void) {}
W void sheng_backlight_reconcile_wake(uint32_t wake_gen) { (void)wake_gen; }
W void sheng_keyboard_blank_changed(void) {}
W void sheng_dp_sleep_quiesce(void) {}
W void sheng_dp_sleep_wake(void) {}
W void sheng_led_probe(void) {}
W volatile uint32_t native_backlight_bl_en[6] = {0};
W volatile int32_t native_keyboard_stats[17] = {0};
