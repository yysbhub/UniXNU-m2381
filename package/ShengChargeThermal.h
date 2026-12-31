/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Charging thermal controller for the sheng board (SM8550), aligned with official Xiaomi sheng
 * thermal profiles (thermal-normal.conf, thermal-chg-only.conf, thermal-tgame.conf,
 * thermald-devices.conf):
 *   1. [VIRTUAL-SENSOR]: weighted skin temperature from battery + PM8550/PM8550B NTC thermistors
 *      with 10 C single-sample glitch rejection and fail-safe fallback to ADSP battery temperature.
 *   2. [MONITOR-BAT]: 12-step hysteresis map -> ADSP BATT_CHG_CTRL_LIM (prop 10, level 0..15).
 *   3. [SIC-BAT] / [CHG-ONLY-SIC-BAT] / [TGAME-SIC-BAT]: incremental PID controller -> ADSP
 *      BATT_CONSTANT_CURRENT (prop 12, 300..22000 mA in uA).
 *   4. Pack JEITA & USB-C NTC safety backstops + disconnect reset (level = 0, FCC = 22 A).
 *
 * Pure freestanding C11/C++17 header: integer-only arithmetic, zero heap allocations, all constant
 * tables placed in __DATA_CONST,__const for kernel builds. */
#ifndef SHENG_CHARGE_THERMAL_H
#define SHENG_CHARGE_THERMAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__APPLE__) && defined(KERNEL)
#define SHENG_CT_RO_CONST __attribute__((section("__DATA_CONST,__const")))
#else
#define SHENG_CT_RO_CONST
#endif

enum {
    SHENG_CT_TEMP_NONE           = (int32_t)(-2147483647 - 1),
    SHENG_CT_POLL_MS             = 2000u,
    SHENG_CT_FCC_DEFAULT_UA      = 22000000u,
    SHENG_CT_FCC_MIN_UA          = 300000u,
    SHENG_CT_FCC_QUANT_UA        = 100000u, /* 100 mA quantization step */
    SHENG_CT_FCC_DEADBAND_UA     = 200000u, /* 200 mA deadband to prevent GLINK chatter */
    SHENG_CT_GLITCH_DELTA_MC     = 10001,   /* reject >= 10.001 C jump up to 2 consecutive ticks */
    SHENG_CT_GLITCH_MAX_SKIPS    = 2u,
    SHENG_CT_TGAME_GPU_ENTER_PM  = 450u,
    SHENG_CT_TGAME_GPU_EXIT_PM   = 250u,
    SHENG_CT_TGAME_DWELL_MS      = 30000u,
    SHENG_CT_MONITOR_LEVELS      = 12u,
    SHENG_CT_SIC_NORMAL_LEVELS   = 9u,
    SHENG_CT_SIC_CHGONLY_LEVELS  = 9u,
    SHENG_CT_SIC_TGAME_LEVELS    = 10u,
    SHENG_CT_MAX_THERMAL_LEVEL   = 15u
};

enum {
    SHENG_CT_PROFILE_NORMAL   = 0u, /* screen ON, normal use (thermal-normal.conf) */
    SHENG_CT_PROFILE_CHG_ONLY = 1u, /* screen OFF, charging only (thermal-chg-only.conf) */
    SHENG_CT_PROFILE_TGAME    = 2u  /* screen ON + sustained 3D workload (thermal-tgame.conf) */
};

enum {
    SHENG_CT_POLICY_STOCK    = 0u, /* official Android Xiaomi thermal tables (default for legacy tests) */
    SHENG_CT_POLICY_BALANCED = 1u, /* macOS desktop balanced fast charge: 45-65 W screen-on, 120 W screen-off */
    SHENG_CT_POLICY_PD3      = 2u, /* standard USB PD 3.0 balanced: <= 12 A (~45-50 W) */
    SHENG_CT_POLICY_QUIET    = 3u  /* quiet low-heat slow charge: <= 3 A (~12-15 W) */
};

enum {
    SHENG_CT_BALANCED_LEVELS = 4u,
    SHENG_CT_BALANCED_BASE_MA = 15000u,
    SHENG_CT_PD3_MAX_UA = 12000000u,
    SHENG_CT_QUIET_MAX_UA = 3000000u
};

typedef struct {
    int32_t trig_mc;
    int32_t clr_mc;
    uint16_t target; /* screen_on ? target / 100 : target % 100 */
} ShengCtMonitorStep;

typedef struct {
    int32_t trig_mc;
    int32_t clr_mc;
    int32_t target_mc;
    int32_t ks;
    int32_t ki;
    int32_t kc;
    uint32_t max_ma;
    uint32_t min_ma;
} ShengCtSicStep;

typedef struct {
    int32_t battery_mc;    /* SHENG_CT_TEMP_NONE if unavailable */
    int32_t quiet_mc;
    int32_t cpu_mc;
    int32_t wifi_mc;
    int32_t charger0_mc;
    int32_t usb_mc;        /* SHENG_CT_TEMP_NONE if unavailable */
    uint8_t board_valid;   /* 1 when quiet/cpu/wifi/charger0 are all valid */
    uint8_t usb_valid;     /* 1 when usb_mc is valid */
    uint8_t external;      /* 1 when external power is connected */
    uint8_t panel_off;     /* 1 when display panel is off */
    uint32_t gpu_busy_pm;  /* 0..1000 GPU busy per-mille */
    uint32_t dt_ms;        /* elapsed ms since previous step */
    uint32_t max_level;    /* ADSP BATT_CHG_CTRL_LIM_MAX (clamped to <= 15) */
    uint8_t policy;        /* SHENG_CT_POLICY_* (0=stock default) */
} ShengCtInput;

typedef struct {
    uint8_t active;             /* 1 while actively controlling charging */
    uint8_t profile;            /* SHENG_CT_PROFILE_* */
    uint8_t has_virtual;
    uint8_t sensor_fallback;    /* 1 when virtual fell back to battery_mc */
    uint8_t glitch_streak;
    uint8_t sic_hist_valid;
    uint8_t jeita_tier;         /* 0..3 pack JEITA backstop tier */
    uint8_t usb_hot;            /* 1 when USB NTC backstop active */
    int32_t virtual_mc;
    int32_t hist_mc[3];         /* [0] = T_k, [1] = T_{k-1}, [2] = T_{k-2} */
    uint16_t monitor_flags;
    uint16_t sic_flags;
    uint32_t game_enter_ms;
    uint32_t game_exit_ms;
    uint32_t sic_fcc_ua;        /* internal continuous PID output in uA */
    uint32_t applied_fcc_ua;    /* last quantized FCC sent to ADSP */
    uint8_t applied_level;      /* last thermal level sent to ADSP */
    uint8_t need_reset_send;    /* 1 after disconnect until reset (0, 22A) is emitted */
    uint8_t policy;             /* active SHENG_CT_POLICY_* */
    uint8_t bat_tier;           /* 0..2 soft battery temp step-down (42.0/43.5 C) */
    uint16_t bal_flags;         /* hysteresis flags for kShengCtBalancedScreenOn */
} ShengChargeThermal;

typedef struct {
    int32_t virtual_mc;         /* SHENG_CT_TEMP_NONE if no temperature available */
    uint8_t profile;
    uint8_t sensor_fallback;
    uint8_t jeita_tier;
    uint8_t usb_hot;
    uint8_t thermal_level;      /* 0..15 for BATT_CHG_CTRL_LIM (prop 10) */
    uint32_t fcc_ua;            /* 300000..22000000 for BATT_CONSTANT_CURRENT (prop 12) */
    uint8_t write_due;          /* 1 if ADSP properties should be updated */
    uint8_t policy;             /* active SHENG_CT_POLICY_* */
} ShengCtOutput;

/* macOS desktop balanced screen-on virtual skin temp table (45-65 W below 40 C, smooth step-down). */
static const ShengCtMonitorStep kShengCtBalancedScreenOn[SHENG_CT_BALANCED_LEVELS] SHENG_CT_RO_CONST = {
    { 40000, 38500, 12000u }, /* level 0, 12 A (~45-50 W) */
    { 42000, 40500,  9000u }, /* level 0,  9 A (~35 W) */
    { 44000, 42500,  5000u }, /* level 10, 5 A (~20 W) */
    { 45500, 44000,  2000u }, /* level 13, 2 A (~8 W) */
};
static const uint8_t kShengCtBalancedLevels[SHENG_CT_BALANCED_LEVELS] SHENG_CT_RO_CONST = { 0u, 0u, 10u, 13u };

/* Official sheng [MONITOR-BAT] table (thermal-normal.conf / thermal-chg-only.conf). */
static const ShengCtMonitorStep kShengCtMonitorBat[SHENG_CT_MONITOR_LEVELS] SHENG_CT_RO_CONST = {
    { 33000, 31000,  300u },
    { 34000, 33000,  700u },
    { 35000, 34000,  700u },
    { 37000, 35000,  800u },
    { 38500, 37000,  900u },
    { 39000, 38500, 1000u },
    { 39500, 39300, 1000u },
    { 41000, 40000, 1100u },
    { 42000, 41000, 1300u },
    { 43000, 42000, 1400u },
    { 44500, 43000, 1400u },
    { 45000, 44500, 1500u },
};

/* Official sheng [SIC-BAT] table (thermal-normal.conf, 9 tiers). */
static const ShengCtSicStep kShengCtSicNormal[SHENG_CT_SIC_NORMAL_LEVELS] SHENG_CT_RO_CONST = {
    { 15000, 14000,     0,        0,      0, 0, 22000u, 22000u },
    { 33500, 29000, 34700,        0,      0, 0, 22000u, 22000u },
    { 35500, 34500, 36000, 10650000, 670000, 0, 22000u,  7300u },
    { 38500, 37500, 39200, 10650000, 670000, 0, 20000u,  7100u },
    { 39500, 39000, 40000, 10650000, 670000, 0, 18000u,  5000u },
    { 40500, 39700, 43000, 10650000, 670000, 0, 10000u,  4000u },
    { 44000, 43500, 44000, 10650000, 670000, 0,  1000u,  1000u },
    { 45000, 44500, 45000, 10650000, 670000, 0,   500u,   500u },
    { 45500, 45000, 45500, 10650000, 670000, 0,   300u,   300u },
};

/* Official sheng [CHG-ONLY-SIC-BAT] table (thermal-chg-only.conf, 9 tiers). */
static const ShengCtSicStep kShengCtSicChgOnly[SHENG_CT_SIC_CHGONLY_LEVELS] SHENG_CT_RO_CONST = {
    { 15000, 14000,     0,        0,      0, 0, 22000u, 22000u },
    { 33500, 29000, 34500,        0,      0, 0, 18000u, 18000u },
    { 35500, 34500, 37100, 10650000, 670000, 0, 16000u,  7300u },
    { 38500, 37500, 39200, 10650000, 670000, 0, 12000u,  7100u },
    { 39500, 39000, 40000, 10650000, 670000, 0,  6900u,  3500u },
    { 40500, 39700, 42800, 10650000, 670000, 0,  3600u,  3600u },
    { 44000, 43500, 44000, 10650000, 670000, 0,  1000u,  1000u },
    { 45000, 44500, 45000, 10650000, 670000, 0,   500u,   500u },
    { 45500, 45000, 45500, 10650000, 670000, 0,   300u,   300u },
};

/* Official sheng [TGAME-SIC-BAT] table (thermal-tgame.conf, 10 tiers). */
static const ShengCtSicStep kShengCtSicTgame[SHENG_CT_SIC_TGAME_LEVELS] SHENG_CT_RO_CONST = {
    { 15000, 14000,     0,        0,      0, 0, 22000u, 22000u },
    { 28000, 25000,     0,        0,      0, 0, 22000u, 22000u },
    { 30000, 29000,     0,        0,      0, 0, 22000u, 22000u },
    { 34000, 32500, 35500,        0,      0, 0, 22000u, 22000u },
    { 36000, 35000, 37500, 10650000, 670000, 0, 22000u, 18000u },
    { 38000, 37500, 39000, 10650000, 670000, 0, 18000u,  1000u },
    { 41000, 40000, 42500, 10650000, 670000, 0,  4000u,  2500u },
    { 45500, 44500, 45500, 10650000, 670000, 0,  2800u,  2000u },
    { 46500, 46000, 46500, 10650000, 670000, 0,  2000u,  1000u },
    { 47000, 46700, 47000,  6650000, 670000, 0,   500u,   500u },
};

static inline void sheng_ct_init(ShengChargeThermal *st)
{
    if (!st) return;
    for (unsigned i = 0; i < sizeof(*st); ++i) ((uint8_t *)st)[i] = 0u;
    st->virtual_mc = SHENG_CT_TEMP_NONE;
    st->sic_fcc_ua = SHENG_CT_FCC_DEFAULT_UA;
    st->applied_fcc_ua = SHENG_CT_FCC_DEFAULT_UA;
}

/* Official [VIRTUAL-SENSOR] formula:
 *   virtual_mc = (373*battery + 1000*quiet + 66*charger0 - 716*wifi + 248*cpu) / 1000 + 865.
 * Falls back to battery_mc when board ADC thermistors are unavailable. */
static inline int32_t sheng_ct_virtual_raw_mc(const ShengCtInput *in, uint8_t *fallback_out)
{
    if (!in || in->battery_mc == SHENG_CT_TEMP_NONE) {
        if (fallback_out) *fallback_out = 1u;
        return SHENG_CT_TEMP_NONE;
    }
    if (!in->board_valid) {
        if (fallback_out) *fallback_out = 1u;
        return in->battery_mc;
    }
    if (fallback_out) *fallback_out = 0u;
    const int64_t weighted =
        373ll  * (int64_t)in->battery_mc  +
        1000ll * (int64_t)in->quiet_mc    +
        66ll   * (int64_t)in->charger0_mc -
        716ll  * (int64_t)in->wifi_mc     +
        248ll  * (int64_t)in->cpu_mc;
    return (int32_t)(weighted / 1000ll + 865ll);
}

static inline uint8_t sheng_ct_select_profile(ShengChargeThermal *st, const ShengCtInput *in)
{
    const uint32_t dt = in->dt_ms > 60000u ? 60000u : in->dt_ms;
    if (in->panel_off) {
        st->game_enter_ms = 0u;
        st->game_exit_ms = 0u;
        return SHENG_CT_PROFILE_CHG_ONLY;
    }
    if (st->profile == SHENG_CT_PROFILE_TGAME) {
        if (in->gpu_busy_pm < SHENG_CT_TGAME_GPU_EXIT_PM) {
            st->game_exit_ms += dt;
            if (st->game_exit_ms >= SHENG_CT_TGAME_DWELL_MS) {
                st->game_enter_ms = 0u;
                st->game_exit_ms = 0u;
                return SHENG_CT_PROFILE_NORMAL;
            }
        } else {
            st->game_exit_ms = 0u;
        }
        return SHENG_CT_PROFILE_TGAME;
    }
    if (in->gpu_busy_pm >= SHENG_CT_TGAME_GPU_ENTER_PM) {
        st->game_enter_ms += dt;
        st->game_exit_ms = 0u;
        if (st->game_enter_ms >= SHENG_CT_TGAME_DWELL_MS) {
            st->game_enter_ms = 0u;
            return SHENG_CT_PROFILE_TGAME;
        }
    } else {
        st->game_enter_ms = 0u;
    }
    return SHENG_CT_PROFILE_NORMAL;
}

/* Update per-step hysteresis bitmask (high-to-low) and return highest active index, or -1 if none. */
static inline int sheng_ct_hyst_monitor(uint16_t *flags, int32_t temp_mc)
{
    uint16_t f = *flags;
    for (int i = (int)SHENG_CT_MONITOR_LEVELS - 1; i >= 0; --i) {
        if (temp_mc >= kShengCtMonitorBat[i].trig_mc)
            f |= (uint16_t)(1u << (unsigned)i);
        else if (temp_mc <= kShengCtMonitorBat[i].clr_mc)
            f &= (uint16_t)~(1u << (unsigned)i);
    }
    *flags = f;
    for (int i = (int)SHENG_CT_MONITOR_LEVELS - 1; i >= 0; --i) {
        if (f & (uint16_t)(1u << (unsigned)i)) return i;
    }
    return -1;
}

static inline int sheng_ct_hyst_sic(uint16_t *flags, const ShengCtSicStep *table, unsigned count, int32_t temp_mc)
{
    uint16_t f = *flags;
    for (int i = (int)count - 1; i >= 0; --i) {
        if (temp_mc >= table[i].trig_mc)
            f |= (uint16_t)(1u << (unsigned)i);
        else if (temp_mc <= table[i].clr_mc)
            f &= (uint16_t)~(1u << (unsigned)i);
    }
    *flags = f;
    for (int i = (int)count - 1; i >= 0; --i) {
        if (f & (uint16_t)(1u << (unsigned)i)) return i;
    }
    return -1;
}

static inline int sheng_ct_hyst_steps(uint16_t *flags, const ShengCtMonitorStep *table, unsigned count, int32_t temp_mc)
{
    uint16_t f = *flags;
    for (int i = (int)count - 1; i >= 0; --i) {
        if (temp_mc >= table[i].trig_mc)
            f |= (uint16_t)(1u << (unsigned)i);
        else if (temp_mc <= table[i].clr_mc)
            f &= (uint16_t)~(1u << (unsigned)i);
    }
    *flags = f;
    for (int i = (int)count - 1; i >= 0; --i) {
        if (f & (uint16_t)(1u << (unsigned)i)) return i;
    }
    return -1;
}

/* Soft battery temp step-down for non-stock policies (42.0/43.5 C with 1.5 C hysteresis). */
static inline uint8_t sheng_ct_update_bat_tier(uint8_t cur_tier, int32_t battery_mc)
{
    static const int32_t kTrig[2] SHENG_CT_RO_CONST = { 42000, 43500 };
    static const int32_t kClr[2]  SHENG_CT_RO_CONST = { 40500, 42000 };
    if (battery_mc == SHENG_CT_TEMP_NONE) return 0u;
    uint8_t tier = 0u;
    for (unsigned i = 0; i < 2u; ++i) {
        const int32_t thr = (cur_tier > i) ? kClr[i] : kTrig[i];
        if (battery_mc < thr) break;
        tier = (uint8_t)(i + 1u);
    }
    return tier;
}

/* Pack JEITA backstop on raw battery_mc (45/46/47 C with 1.5 C hysteresis). */
static inline uint8_t sheng_ct_update_jeita(uint8_t cur_tier, int32_t battery_mc)
{
    static const int32_t kTrig[3] SHENG_CT_RO_CONST = { 45000, 46000, 47000 };
    static const int32_t kClr[3]  SHENG_CT_RO_CONST = { 43500, 44500, 45500 };
    if (battery_mc == SHENG_CT_TEMP_NONE) return 0u;
    uint8_t tier = 0u;
    for (unsigned i = 0; i < 3u; ++i) {
        const int32_t thr = (cur_tier > i) ? kClr[i] : kTrig[i];
        if (battery_mc < thr) break;
        tier = (uint8_t)(i + 1u);
    }
    return tier;
}

static inline uint32_t sheng_ct_quantize_fcc(uint32_t ua, uint32_t min_ua, uint32_t max_ua)
{
    if (ua <= min_ua) return min_ua;
    if (ua >= max_ua) return max_ua;
    uint32_t q = ((ua + SHENG_CT_FCC_QUANT_UA / 2u) / SHENG_CT_FCC_QUANT_UA) * SHENG_CT_FCC_QUANT_UA;
    if (q < min_ua) q = min_ua;
    if (q > max_ua) q = max_ua;
    return q;
}

/* Advance charging thermal controller by one tick (2 s while externally powered). */
static inline void sheng_ct_step(ShengChargeThermal *st, const ShengCtInput *in, ShengCtOutput *out)
{
    if (!st || !in || !out) return;
    out->virtual_mc = SHENG_CT_TEMP_NONE;
    out->profile = st->profile;
    out->sensor_fallback = st->sensor_fallback;
    out->jeita_tier = 0u;
    out->usb_hot = 0u;
    out->thermal_level = 0u;
    out->fcc_ua = SHENG_CT_FCC_DEFAULT_UA;
    out->write_due = 0u;

    /* Disconnect: reset internal state and release ADSP back to level=0, FCC=22 A once. */
    if (!in->external) {
        const int had_control = st->active || st->need_reset_send ||
                                st->applied_level != 0u || st->applied_fcc_ua != SHENG_CT_FCC_DEFAULT_UA;
        sheng_ct_init(st);
        if (had_control) {
            out->thermal_level = 0u;
            out->fcc_ua = SHENG_CT_FCC_DEFAULT_UA;
            out->write_due = 1u;
        }
        return;
    }

    /* Update [VIRTUAL-SENSOR] with 10 C glitch filter. */
    uint8_t fallback = 0u;
    const int32_t raw_virtual = sheng_ct_virtual_raw_mc(in, &fallback);
    if (raw_virtual == SHENG_CT_TEMP_NONE) return;
    if (st->has_virtual) {
        int32_t diff = raw_virtual - st->virtual_mc;
        if (diff < 0) diff = -diff;
        if (diff >= SHENG_CT_GLITCH_DELTA_MC && st->glitch_streak < SHENG_CT_GLITCH_MAX_SKIPS) {
            st->glitch_streak++;
        } else {
            st->virtual_mc = raw_virtual;
            st->sensor_fallback = fallback;
            st->glitch_streak = 0u;
        }
    } else {
        st->virtual_mc = raw_virtual;
        st->sensor_fallback = fallback;
        st->has_virtual = 1u;
        st->glitch_streak = 0u;
    }

    /* Policy/profile transition: reset hysteresis/history cleanly. */
    const uint8_t next_policy = (in->policy <= (uint8_t)SHENG_CT_POLICY_QUIET) ? in->policy : (uint8_t)SHENG_CT_POLICY_BALANCED;
    const int policy_changed = st->active && (next_policy != st->policy);
    if (!st->active || policy_changed) {
        st->policy = next_policy;
        st->bal_flags = 0u;
        st->monitor_flags = 0u;
        st->sic_flags = 0u;
        st->sic_hist_valid = 0u;
        st->bat_tier = 0u;
    }
    const uint8_t next_profile = sheng_ct_select_profile(st, in);
    if (!st->active || next_profile != st->profile) {
        st->profile = next_profile;
        st->sic_flags = 0u;
        st->sic_hist_valid = 0u;
        st->active = 1u;
    }

    uint32_t max_lvl = (in->max_level >= 1u && in->max_level <= SHENG_CT_MAX_THERMAL_LEVEL)
                       ? in->max_level : (uint32_t)SHENG_CT_MAX_THERMAL_LEVEL;
    uint32_t level = 0u;
    uint32_t min_ua = SHENG_CT_FCC_DEFAULT_UA;
    uint32_t max_ua = SHENG_CT_FCC_DEFAULT_UA;
    int force_bound = policy_changed;

    if (st->policy == SHENG_CT_POLICY_STOCK) {
        const int mon_idx = sheng_ct_hyst_monitor(&st->monitor_flags, st->virtual_mc);
        if (mon_idx >= 0 && st->profile == SHENG_CT_PROFILE_NORMAL) {
            level = (uint32_t)(kShengCtMonitorBat[mon_idx].target / 100u);
        }
        const ShengCtSicStep *sic_table = kShengCtSicNormal;
        unsigned sic_count = SHENG_CT_SIC_NORMAL_LEVELS;
        if (st->profile == SHENG_CT_PROFILE_CHG_ONLY) {
            sic_table = kShengCtSicChgOnly;
            sic_count = SHENG_CT_SIC_CHGONLY_LEVELS;
        } else if (st->profile == SHENG_CT_PROFILE_TGAME) {
            sic_table = kShengCtSicTgame;
            sic_count = SHENG_CT_SIC_TGAME_LEVELS;
        }
        if (!st->sic_hist_valid) {
            st->hist_mc[0] = st->hist_mc[1] = st->hist_mc[2] = st->virtual_mc;
            st->sic_hist_valid = 1u;
        } else {
            st->hist_mc[2] = st->hist_mc[1];
            st->hist_mc[1] = st->hist_mc[0];
            st->hist_mc[0] = st->virtual_mc;
        }
        const int sic_idx = sheng_ct_hyst_sic(&st->sic_flags, sic_table, sic_count, st->virtual_mc);
        if (sic_idx < 0) {
            st->sic_fcc_ua = SHENG_CT_FCC_DEFAULT_UA;
        } else {
            const ShengCtSicStep *step = &sic_table[sic_idx];
            min_ua = step->min_ma * 1000u;
            max_ua = step->max_ma * 1000u;
            if (step->ks == 0 && step->ki == 0 && step->kc == 0) {
                int64_t next = (int64_t)st->sic_fcc_ua;
                if (next < (int64_t)min_ua) next = (int64_t)min_ua;
                if (next > (int64_t)max_ua) next = (int64_t)max_ua;
                st->sic_fcc_ua = (uint32_t)next;
            } else {
                const int64_t ek   = (int64_t)step->target_mc - (int64_t)st->hist_mc[0];
                const int64_t ek_1 = (int64_t)step->target_mc - (int64_t)st->hist_mc[1];
                const int64_t ek_2 = (int64_t)step->target_mc - (int64_t)st->hist_mc[2];
                const int64_t delta = ((ek - ek_1) * (int64_t)step->ks +
                                       ek * (int64_t)step->ki +
                                       (ek - 2ll * ek_1 + ek_2) * (int64_t)step->kc) / 1000ll;
                int64_t next = (int64_t)st->sic_fcc_ua + delta;
                if (next < (int64_t)min_ua) next = (int64_t)min_ua;
                if (next > (int64_t)max_ua) next = (int64_t)max_ua;
                st->sic_fcc_ua = (uint32_t)next;
            }
        }
    } else {
        uint32_t eff_target = SHENG_CT_FCC_DEFAULT_UA;
        if (!in->panel_off) {
            const int bidx = sheng_ct_hyst_steps(&st->bal_flags, kShengCtBalancedScreenOn,
                                                 SHENG_CT_BALANCED_LEVELS, st->virtual_mc);
            if (bidx < 0) {
                eff_target = SHENG_CT_BALANCED_BASE_MA * 1000u;
                level = 0u;
            } else {
                eff_target = (uint32_t)kShengCtBalancedScreenOn[bidx].target * 1000u;
                level = (uint32_t)kShengCtBalancedLevels[bidx];
            }
            min_ua = max_ua = eff_target;
        } else {
            if (!st->sic_hist_valid) {
                st->hist_mc[0] = st->hist_mc[1] = st->hist_mc[2] = st->virtual_mc;
                st->sic_hist_valid = 1u;
            } else {
                st->hist_mc[2] = st->hist_mc[1];
                st->hist_mc[1] = st->hist_mc[0];
                st->hist_mc[0] = st->virtual_mc;
            }
            const int sic_idx = sheng_ct_hyst_sic(&st->sic_flags, kShengCtSicChgOnly,
                                                  SHENG_CT_SIC_CHGONLY_LEVELS, st->virtual_mc);
            if (sic_idx < 0) {
                eff_target = SHENG_CT_FCC_DEFAULT_UA;
            } else {
                const ShengCtSicStep *step = &kShengCtSicChgOnly[sic_idx];
                min_ua = step->min_ma * 1000u;
                max_ua = step->max_ma * 1000u;
                if (step->ks == 0 && step->ki == 0 && step->kc == 0) {
                    int64_t next = (int64_t)st->sic_fcc_ua;
                    if (next < (int64_t)min_ua) next = (int64_t)min_ua;
                    if (next > (int64_t)max_ua) next = (int64_t)max_ua;
                    eff_target = (uint32_t)next;
                } else {
                    const int64_t ek   = (int64_t)step->target_mc - (int64_t)st->hist_mc[0];
                    const int64_t ek_1 = (int64_t)step->target_mc - (int64_t)st->hist_mc[1];
                    const int64_t ek_2 = (int64_t)step->target_mc - (int64_t)st->hist_mc[2];
                    const int64_t delta = ((ek - ek_1) * (int64_t)step->ks +
                                           ek * (int64_t)step->ki +
                                           (ek - 2ll * ek_1 + ek_2) * (int64_t)step->kc) / 1000ll;
                    int64_t next = (int64_t)st->sic_fcc_ua + delta;
                    if (next < (int64_t)min_ua) next = (int64_t)min_ua;
                    if (next > (int64_t)max_ua) next = (int64_t)max_ua;
                    eff_target = (uint32_t)next;
                }
            }
            level = 0u;
        }
        st->bat_tier = sheng_ct_update_bat_tier(st->bat_tier, in->battery_mc);
        if (st->bat_tier >= 2u && eff_target > 3000000u) {
            eff_target = 3000000u; force_bound = 1;
        } else if (st->bat_tier == 1u && eff_target > 6000000u) {
            eff_target = 6000000u; force_bound = 1;
        }
        if (st->policy == SHENG_CT_POLICY_PD3 && eff_target > SHENG_CT_PD3_MAX_UA) {
            eff_target = SHENG_CT_PD3_MAX_UA; force_bound = 1;
        } else if (st->policy == SHENG_CT_POLICY_QUIET) {
            if (eff_target > SHENG_CT_QUIET_MAX_UA) { eff_target = SHENG_CT_QUIET_MAX_UA; force_bound = 1; }
            if (!in->panel_off && level < 10u) level = 10u;
        }
        st->sic_fcc_ua = eff_target;
    }

    st->jeita_tier = sheng_ct_update_jeita(st->jeita_tier, in->battery_mc);
    if (in->usb_valid) {
        if (in->usb_mc >= 60000) st->usb_hot = 1u;
        else if (in->usb_mc <= 55000) st->usb_hot = 0u;
    } else {
        st->usb_hot = 0u;
    }

    uint32_t eff_fcc = st->sic_fcc_ua;
    const int jeita_lvl = (st->policy != SHENG_CT_POLICY_STOCK) || (st->profile == SHENG_CT_PROFILE_NORMAL);
    if (st->jeita_tier >= 3u) {
        if (eff_fcc > 300000u) eff_fcc = 300000u;
        if (jeita_lvl && level < 15u) level = 15u;
    } else if (st->jeita_tier == 2u) {
        if (eff_fcc > 500000u) eff_fcc = 500000u;
        if (jeita_lvl && level < 15u) level = 15u;
    } else if (st->jeita_tier == 1u) {
        if (eff_fcc > 1000000u) eff_fcc = 1000000u;
        if (jeita_lvl && level < 14u) level = 14u;
    }
    if (st->usb_hot && eff_fcc > 1000000u) eff_fcc = 1000000u;

    if (level > max_lvl) level = max_lvl;
    if (eff_fcc < SHENG_CT_FCC_MIN_UA) eff_fcc = SHENG_CT_FCC_MIN_UA;
    if (eff_fcc > SHENG_CT_FCC_DEFAULT_UA) eff_fcc = SHENG_CT_FCC_DEFAULT_UA;

    const uint32_t q_fcc = sheng_ct_quantize_fcc(eff_fcc, SHENG_CT_FCC_MIN_UA, SHENG_CT_FCC_DEFAULT_UA);
    const uint32_t fcc_diff = q_fcc >= st->applied_fcc_ua ? (q_fcc - st->applied_fcc_ua) : (st->applied_fcc_ua - q_fcc);
    const int at_bound = (force_bound || q_fcc == min_ua || q_fcc == max_ua ||
                          q_fcc == SHENG_CT_FCC_DEFAULT_UA || q_fcc == SHENG_CT_FCC_MIN_UA ||
                          st->jeita_tier != 0u || st->usb_hot != 0u);
    const int fcc_changed = (fcc_diff >= SHENG_CT_FCC_DEADBAND_UA) || (at_bound && q_fcc != st->applied_fcc_ua);
    const int lvl_changed = (uint8_t)level != st->applied_level;

    if (fcc_changed) st->applied_fcc_ua = q_fcc;
    if (lvl_changed) st->applied_level = (uint8_t)level;
    st->need_reset_send = 1u;

    out->virtual_mc = st->virtual_mc;
    out->profile = st->profile;
    out->policy = st->policy;
    out->sensor_fallback = st->sensor_fallback;
    out->jeita_tier = st->jeita_tier;
    out->usb_hot = st->usb_hot;
    out->thermal_level = st->applied_level;
    out->fcc_ua = st->applied_fcc_ua;
    out->write_due = (fcc_changed || lvl_changed || policy_changed) ? 1u : 0u;
}

#ifdef __cplusplus
}
#endif
#endif
