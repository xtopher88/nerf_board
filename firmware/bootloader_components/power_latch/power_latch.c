// Bootloader hook: set PWR_HOLD within milliseconds of power-on (firmware-plan.md section 9, rev-a/STATUS.md
// "For the firmware").
//
// Runs in bootloader_before_init(): before the bootloader's own start-up, so before BSS is cleared. Only the stack,
// registers, ROM functions and the reserved RTC area are used here. No logging: start-up stays quiet.
//
// The decision is written to the reserved RTC area (latch_shared.h) so the app can report it (pwr.boot).

#include <stdbool.h>
#include <stdint.h>

#include "board/board.h"
#include "bootloader_common.h"
#include "esp_image_format.h"
#include "esp_rom_gpio.h"
#include "esp_rom_sys.h"
#include "hal/gpio_ll.h"
#include "power_latch/latch_shared.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
#include "soc/io_mux_reg.h"
#include "soc/rtc.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"

// Samples of each input, and the gap between them: rides over contact bounce on the trigger.
#define LATCH_SAMPLES 5
#define LATCH_SAMPLE_GAP_US 100
// Time for an internal pull-up to charge a floating input (dev kit only).
#define LATCH_PULLUP_SETTLE_US 50

// Tells the linker to keep this file (see bootloader_start.c and the custom_bootloader example).
void bootloader_hooks_include(void) {}

static void input_pin(uint32_t pin) {
    gpio_ll_func_sel(&GPIO, pin, PIN_FUNC_GPIO);
    gpio_ll_output_disable(&GPIO, pin);
    gpio_ll_input_enable(&GPIO, pin);
    gpio_ll_pulldown_dis(&GPIO, pin);
#if NERF_IS_DEVKIT
    gpio_ll_pullup_en(&GPIO, pin);  // the dev kit has no external pull-ups
#endif
}

// True if most samples read the active level.
static bool sample_active(uint32_t pin, int active_level) {
    int hits = 0;
    for (int i = 0; i < LATCH_SAMPLES; ++i) {
        if (i) esp_rom_delay_us(LATCH_SAMPLE_GAP_US);
        if (gpio_ll_get_level(&GPIO, pin) == active_level) ++hits;
    }
    return hits * 2 > LATCH_SAMPLES;
}

static void drive_pwr_hold(bool high) {
    const uint32_t pin = NERF_PIN_PWR_HOLD;
    // Output register first, then enable, then route the pad to it: no glitch to the other level. GPIO47 is
    // SPICLK_P_DIFF after reset (IO MUX function 0); PIN_FUNC_GPIO (1) makes it a GPIO.
    gpio_ll_set_level(&GPIO, pin, high ? 1 : 0);
    gpio_ll_output_enable(&GPIO, pin);
    gpio_ll_od_disable(&GPIO, pin);
    gpio_ll_input_enable(&GPIO, pin);  // so the app can read the pad back
    gpio_ll_pulldown_dis(&GPIO, pin);
    gpio_ll_pullup_dis(&GPIO, pin);
    esp_rom_gpio_connect_out_signal(pin, SIG_GPIO_OUT_IDX, false, false);
    gpio_ll_func_sel(&GPIO, pin, PIN_FUNC_GPIO);
    // Pad hold: latches the pad so later start-up code, and a core reset (watchdog), cannot change it. Kept on
    // while holding; the app releases it only to turn off. Released here when not holding.
    if (high) {
        gpio_ll_hold_en(&GPIO, pin);
    } else {
        gpio_ll_hold_dis(&GPIO, pin);
    }
}

static bool brownout_hint(void) {
    const uint32_t v = REG_READ(RTC_CNTL_STORE6_REG);
    const uint32_t lo = v & NERF_LATCH_HINT_MASK, hi = (v >> 16) & NERF_LATCH_HINT_MASK;
    return (v & NERF_LATCH_HINT_BIT) && lo == hi && lo == NERF_LATCH_HINT_BROWNOUT;
}

void bootloader_before_init(void) {
    const uint32_t hw_reason = (uint32_t)esp_rom_get_reset_reason(0);

    input_pin(NERF_PIN_TRIG_SENSE);
    input_pin(NERF_PIN_USB_PGOOD);
#if NERF_IS_DEVKIT
    esp_rom_delay_us(LATCH_PULLUP_SETTLE_US);
#endif

    rtc_retain_mem_t* mem = bootloader_common_get_rtc_retain_mem();
    volatile nerf_latch_rtc_t* rtc = (volatile nerf_latch_rtc_t*)(void*)mem->custom;

    uint32_t seen = 0;
    // IDF's CRC over its own part of the area says whether RTC memory survived. If not (power was lost), the
    // area is random: start it afresh and make its CRC valid now, so the bootloader keeps our record later
    // (bootloader_utility.c clears the whole area, ours included, when the CRC is wrong).
    //
    // The reboot counter must be counted (true), as IDF does itself: IDF's CRC starts from UINT32_MAX, so over
    // 12 zero bytes it comes out as exactly 0xFFFFFFFF, which IDF treats as "not valid". With false, the area was
    // never valid after a power-on, and the bootloader wiped the record (found on the rev B board, 2026-12-10).
    // The counter then reads one more than the number of boots since power-on; nothing here uses it.
    const bool rtc_ok = bootloader_common_get_rtc_retain_mem_partition() != NULL;
    if (!rtc_ok) {
        bootloader_common_reset_rtc_retain_mem();
        bootloader_common_update_rtc_retain_mem(NULL, true);
        seen |= NERF_LATCH_SEEN_RTC_LOST;
    }

    const bool flag = rtc_ok && nerf_latch_flag_is_set(rtc);
    const bool hint = brownout_hint();
    const bool trigger = sample_active(NERF_PIN_TRIG_SENSE, NERF_TRIG_PRESSED_LEVEL);
    const bool usb = sample_active(NERF_PIN_USB_PGOOD, NERF_USB_PRESENT_LEVEL);

    const nerf_latch_rule_t rule = nerf_latch_rule(hw_reason, hint, flag);
    const nerf_latch_decision_t decision = nerf_latch_decide(rule, trigger, usb);

    drive_pwr_hold(decision == NERF_LATCH_HOLD);
    const uint64_t ticks = rtc_time_get();

    if (trigger) seen |= NERF_LATCH_SEEN_TRIGGER;
    if (usb) seen |= NERF_LATCH_SEEN_USB;
    if (flag) seen |= NERF_LATCH_SEEN_FLAG;
    if (hint) seen |= NERF_LATCH_SEEN_HINT_BO;
#if NERF_IS_DEVKIT
    seen |= NERF_LATCH_SEEN_DEVKIT;
#endif

    const uint32_t count = nerf_latch_rec_valid(rtc) ? rtc->boot_count + 1 : 1;
    rtc->rec_magic = NERF_LATCH_REC_MAGIC;
    rtc->info = nerf_latch_info_pack(hw_reason, rule, decision, seen);
    rtc->rtc_ticks_lo = (uint32_t)ticks;
    rtc->rtc_ticks_hi = (uint32_t)(ticks >> 32);
    rtc->boot_count = count;
    rtc->rec_check = nerf_latch_rec_check(rtc);
    if (!rtc_ok) nerf_latch_flag_write(rtc, false);
}
