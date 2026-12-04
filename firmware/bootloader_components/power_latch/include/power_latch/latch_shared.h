// Power latch: data shared by the bootloader hook (bootloader_components/power_latch) and the app (components/power).
//
// The hook decides in the second-stage bootloader whether to set PWR_HOLD, using the reset reason, the trigger, USB
// power and the "shutting down" flag (firmware-plan.md section 9). The flag and the hook's record live in the custom
// part of ESP-IDF's bootloader-reserved RTC FAST memory (CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC): a fixed address that
// both the bootloader and the app use, that is not part of the heap, and that keeps its contents over every reset
// except a loss of power.
//
// C, so the bootloader can include it. Word accesses only.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"
#include "soc/reset_reasons.h"

#if !CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC
#error "power latch: CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC=y is required (config/power.defaults)"
#endif
#if CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_IN_CRC
#error "power latch: CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_IN_CRC must be off: the app writes the flag without a CRC update"
#endif

#ifdef __cplusplus
extern "C" {
#endif

// The flag is set only when both words hold these values. Random RTC memory after power-up reads as "clear".
#define NERF_LATCH_FLAG_SET 0x5D0FF1A6u
// Record magic; the low byte is the record version.
#define NERF_LATCH_REC_MAGIC 0x4E4C5201u

// ESP-IDF's reset-reason hint (esp_system/port/soc/esp32s3/reset_reason.c): kept in RTC_CNTL_STORE6_REG, as
// hint | hint << 16 | 0x80000000. The bootloader has no esp_system.h; the app checks these values match.
#define NERF_LATCH_HINT_BIT 0x80000000u
#define NERF_LATCH_HINT_MASK 0x7FFFu
#define NERF_LATCH_HINT_BROWNOUT 9u  // ESP_RST_BROWNOUT

// Which row of the reset-reason table applied (firmware-plan.md section 9).
typedef enum {
    NERF_LATCH_RULE_NONE = 0,
    NERF_LATCH_RULE_POWER_ON = 1,       // power-on, RESET button, or an unknown reason: hold if trigger or USB
    NERF_LATCH_RULE_NORMAL_RESET = 2,   // software restart, panic, watchdog: always hold
    NERF_LATCH_RULE_BROWNOUT = 3,       // brownout or power glitch: hold only if USB
    NERF_LATCH_RULE_SHUTTING_DOWN = 4,  // any reset while the flag is set: hold only if USB
} nerf_latch_rule_t;

typedef enum {
    NERF_LATCH_RELEASE = 0,  // PWR_HOLD low
    NERF_LATCH_HOLD = 1,     // PWR_HOLD high
} nerf_latch_decision_t;

// What the hook saw (bits of nerf_latch_rtc_t.info, bits 24..31).
#define NERF_LATCH_SEEN_TRIGGER 0x01u   // TRIG_SENSE read as pressed
#define NERF_LATCH_SEEN_USB 0x02u       // USB_PGOOD read as present
#define NERF_LATCH_SEEN_FLAG 0x04u      // "shutting down" flag was set
#define NERF_LATCH_SEEN_HINT_BO 0x08u   // IDF's reset hint said brownout
#define NERF_LATCH_SEEN_RTC_LOST 0x10u  // RTC memory was not valid (power was lost): flag treated as clear
#define NERF_LATCH_SEEN_DEVKIT 0x20u    // built for the dev kit (internal pull-ups on the inputs)

// The custom RTC area. 32 bytes; CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE must be at least this.
typedef struct {
    uint32_t flag;      // NERF_LATCH_FLAG_SET while shutting down
    uint32_t flag_inv;  // ~NERF_LATCH_FLAG_SET while shutting down
    // Written by the hook on every boot:
    uint32_t rec_magic;     // NERF_LATCH_REC_MAGIC
    uint32_t info;          // hw reset reason | rule << 8 | decision << 16 | seen << 24
    uint32_t rtc_ticks_lo;  // RTC slow-clock count when PWR_HOLD was driven (counts from power-on)
    uint32_t rtc_ticks_hi;
    uint32_t boot_count;    // hook runs since the RTC memory was last lost
    uint32_t rec_check;     // nerf_latch_rec_check() of the four words above it
} nerf_latch_rtc_t;

#ifdef __cplusplus
static_assert(sizeof(nerf_latch_rtc_t) == 32, "latch RTC record size");
static_assert(sizeof(nerf_latch_rtc_t) <= CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE, "raise BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE");
#else
_Static_assert(sizeof(nerf_latch_rtc_t) == 32, "latch RTC record size");
_Static_assert(sizeof(nerf_latch_rtc_t) <= CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE,
               "raise BOOTLOADER_CUSTOM_RESERVE_RTC_SIZE");
#endif

static inline uint32_t nerf_latch_rec_check(const volatile nerf_latch_rtc_t* r) {
    uint32_t h = 0x811C9DC5u;
    const uint32_t w[5] = {r->info, r->rtc_ticks_lo, r->rtc_ticks_hi, r->boot_count, r->rec_magic};
    for (int i = 0; i < 5; ++i) h = (h ^ w[i]) * 0x01000193u;
    return h;
}

static inline bool nerf_latch_rec_valid(const volatile nerf_latch_rtc_t* r) {
    return r->rec_magic == NERF_LATCH_REC_MAGIC && r->rec_check == nerf_latch_rec_check(r);
}

static inline bool nerf_latch_flag_is_set(const volatile nerf_latch_rtc_t* r) {
    return r->flag == NERF_LATCH_FLAG_SET && r->flag_inv == ~NERF_LATCH_FLAG_SET;
}

static inline void nerf_latch_flag_write(volatile nerf_latch_rtc_t* r, bool set) {
    // A reset between the two writes leaves a half-written pair, which reads as "clear" either way.
    if (set) {
        r->flag = NERF_LATCH_FLAG_SET;
        r->flag_inv = ~NERF_LATCH_FLAG_SET;
    } else {
        r->flag_inv = 0;
        r->flag = 0;
    }
}

// The table's row for a hardware reset reason, before the flag is considered.
static inline nerf_latch_rule_t nerf_latch_rule_for_reset(uint32_t hw_reason, bool brownout_hint) {
    switch (hw_reason) {
        case RESET_REASON_CHIP_POWER_ON:  // also chip-level brownout and super watchdog: same code on the S3
            return NERF_LATCH_RULE_POWER_ON;
        case RESET_REASON_CORE_SW:
        case RESET_REASON_CPU0_SW:
            // A brownout handled by an interrupt ends in a software reset with a hint (not used on the S3 by
            // default, but cheap to honour).
            return brownout_hint ? NERF_LATCH_RULE_BROWNOUT : NERF_LATCH_RULE_NORMAL_RESET;
        case RESET_REASON_CORE_DEEP_SLEEP:
        case RESET_REASON_CORE_MWDT0:
        case RESET_REASON_CORE_MWDT1:
        case RESET_REASON_CORE_RTC_WDT:
        case RESET_REASON_CPU0_MWDT0:
        case RESET_REASON_CPU0_RTC_WDT:
        case RESET_REASON_SYS_RTC_WDT:
        case RESET_REASON_CPU0_MWDT1:
        case RESET_REASON_SYS_SUPER_WDT:
        case RESET_REASON_CORE_EFUSE_CRC:
        case RESET_REASON_CORE_USB_UART:
        case RESET_REASON_CORE_USB_JTAG:
            return NERF_LATCH_RULE_NORMAL_RESET;
        case RESET_REASON_SYS_BROWN_OUT:
        case RESET_REASON_CORE_PWR_GLITCH:
        case RESET_REASON_SYS_CLK_GLITCH:
            return NERF_LATCH_RULE_BROWNOUT;
        default:
            return NERF_LATCH_RULE_POWER_ON;  // unknown: the cautious row
    }
}

// The table's row, with the "shutting down" flag applied.
//
// The flag overrides the reset reason except for power-on and RESET, which keep their own row (trigger or USB).
// Reason: RTC memory can outlive a turn-off (3V3 decays slowly and VSYS sits near 1.35 V for seconds,
// rev-a/STATUS.md), so the flag may still be set when the user presses the trigger to turn the board on again; the
// plan's strict row ("hold only if USB") would then refuse to turn on. A power-on reset during a turn-off does not
// hold either way, because the turn-off waits for the trigger to be released. The flag exists for the resets that
// would otherwise always hold: software restart, panic and watchdog.
static inline nerf_latch_rule_t nerf_latch_rule(uint32_t hw_reason, bool brownout_hint, bool flag) {
    nerf_latch_rule_t rule = nerf_latch_rule_for_reset(hw_reason, brownout_hint);
    return (flag && rule != NERF_LATCH_RULE_POWER_ON) ? NERF_LATCH_RULE_SHUTTING_DOWN : rule;
}

// The reset-reason table (firmware-plan.md section 9).
static inline nerf_latch_decision_t nerf_latch_decide(nerf_latch_rule_t rule, bool trigger, bool usb) {
    switch (rule) {
        case NERF_LATCH_RULE_NORMAL_RESET: return NERF_LATCH_HOLD;
        case NERF_LATCH_RULE_BROWNOUT:
        case NERF_LATCH_RULE_SHUTTING_DOWN: return usb ? NERF_LATCH_HOLD : NERF_LATCH_RELEASE;
        case NERF_LATCH_RULE_POWER_ON:
        default: return (trigger || usb) ? NERF_LATCH_HOLD : NERF_LATCH_RELEASE;
    }
}

static inline uint32_t nerf_latch_info_pack(uint32_t hw_reason, nerf_latch_rule_t rule, nerf_latch_decision_t d,
                                            uint32_t seen) {
    return (hw_reason & 0xFFu) | ((uint32_t)rule & 0xFFu) << 8 | ((uint32_t)d & 0xFFu) << 16 | (seen & 0xFFu) << 24;
}

#ifdef __cplusplus
}
#endif
