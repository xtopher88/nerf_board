# leds

Drives the LED chain on the LED connector. It handles the LEDs' 5 V (`LED_EN`), the clocked types over SPI, the one-wire
types over RMT, and the current estimate and limit.

**Runs on the revision B board.** The board's features were checked with it in December 2026 with 4-wire APA102-type
LEDs (SPI). **3-wire WS2812B LEDs (RMT) were first run on the board on 2026-12-17: 10 LEDs lit with the right colours.
Their timings have not been measured on a scope.** `led.selfcheck` is the only command with a fixed answer, and it needs no LEDs.

## How it works

- Code draws pixels into a frame. A render task runs at 100 Hz and sends the frame when it changes, and again once
  a second in case a frame was garbled.
- The task turns the 5 V on when the frame is not black. It turns it off after the frame has been black for 3 s
  (`CONFIG_NERF_LEDS_AUTO_OFF_MS`).
- **To turn on:** clock and data are already low. `LED_EN` goes high, then a 20 ms wait (`CONFIG_NERF_LEDS_EN_SETTLE_MS`),
  then the driver starts and the first frame goes out.
- **To turn off:** a black frame goes out. Clock and data are taken back as GPIO outputs and driven low, with the pull-downs
  on. Only then does `LED_EN` go low. `leds::off()` does this and returns when it is done. It is meant for the power
  manager's shutdown hook.
- The SPI driver or RMT channels run only while the 5 V is on. Changing the type, count, order or clock turns the LEDs
  off first. The next frame turns them on again with the new settings.
- **While the flash is written** (`flash_pause`), no frames are sent and the 5 V is neither turned on nor off. The LEDs
  hold the last frame. `off()` still runs in full.
- At start-up the type and count come from Kconfig (`NERF_LED_TYPE`, `NERF_LED_COUNT`; the default is 4-wire APA102),
  and the LEDs are off. Then config.json sets them (below).

## Choosing the type: config.json

The `leds` block of config.json (at the top of the board's drive) picks the chip, the count and the colour order.
The board reads it at start-up and whenever the file changes:

```json
"leds": { "type": "3-wire", "count": 10, "order": "GRB" }
```

- `type` is `"3-wire"` (data only: WS2812B), `"4-wire"` (clock and data: APA102), or a part number from the table
  below, such as `"ws2811"` or `"sk9822"`. Case is ignored, and `"3 wire"` and `"3wire"` work too. `custom` cannot be
  chosen here, since config.json cannot set its timings. Left out, the build's type is used (4-wire APA102).
- `order` is left out for the chip's usual order (the table). Set it if Red lights another colour.
- `count` sets the number of LEDs on chain 1.
- A type or order the board does not know is reported (`eng.status`, the web page) and left out.
- `main/player.cpp` sends them to the driver only when they change. A console `led.type` lasts until config.json is
  read again.

## Supported types

| Name (`led.type`, config.json `type`) | Wires | Driver | Default order | Notes |
|---|---|---|---|---|
| `apa102` (`apa102c`, `4-wire`) | clock and data | SPI2 | BGR | 5-bit brightness field is PWM |
| `sk9822` | clock and data | SPI2 | BGR | Adds a 32-bit reset frame before the end frame. Its brightness field sets the current |
| `hd107s` | clock and data | SPI2 | BGR | Same frame as APA102 |
| `ws2812b` (`ws2812`, `3-wire`) | data | RMT | GRB | T0H/T0L/T1H/T1L 400/850/800/450 ns |
| `ws2813` | data | RMT | GRB | 300/800/750/350 ns |
| `ws2811` | data | RMT | RGB | 5 V pixels, 800 kHz mode: 250/1000/600/650 ns |
| `sk6812` | data | RMT | GRB | 300/900/600/600 ns |
| `sk6812_rgbw` (`sk6812w`) | data | RMT | GRBW | 4 bytes per LED |
| `custom` | data | RMT | GRB | Timings from `leds::set_custom_timing()`. A 4-letter order makes it RGBW |

- Every one-wire frame ends with a 300 us low gap (the latch).
- Clocked frames are: 4 zero bytes, then 4 bytes per LED (`0xE0 | brightness`, then the colours), then the SK9822
  reset frame, then max(4, (n + 15) / 16) zero bytes. The end frame is zeros, so LEDs past the set count stay dark.
- The colour order can be any order of R, G and B, plus W for RGBW. On RGB types, W is added to R, G and B.
- With a one-wire type, a **second chain** can run on `LED_CLK` (`led.chain2`). Its LEDs come after chain 1's in the
  pixel numbers. A clocked type uses both wires, so it turns chain 2 off.
- Up to 300 LEDs per chain. SPI clock from 100 kHz to 20 MHz. The default is 4 MHz (`CONFIG_NERF_LEDS_SPI_HZ`).

## Current estimate and limit

There is no current sensor, so the current is worked out from the colours sent:

    mA = LEDs x idle + sum over every channel of (value / 255) x ma_per_channel x (field / 31)

- `value` is after the global brightness (`led.bright`).
- `field` is the clocked types' 5-bit brightness field. It counts as 31 for one-wire types.
- The defaults are `ma_per_channel` = 20 mA and idle = 1 mA per LED (`led.model` changes them).
- Both chains share the 5 V, so the limit covers both.

**Ceiling.** The ceiling is the lower of the board's value and the configured value (`led.max`, later config.json):

- The board's value is 150 mA while USB is present, and 400 mA on battery (`board.h`).
- The configured value can lower the ceiling but never raise it.
- Until the power module calls `leds::set_usb_present(false)`, USB is assumed present, so the stricter 150 mA applies.

**Limit.** If a frame's estimate is over the ceiling, the whole frame is scaled down by one factor. The colours keep
their balance and no LED is clipped on its own.

- The scale drops at once, so a frame never goes over the ceiling.
- It rises back over 0.5 s, so a frame that hovers at the limit does not flicker.
- If the LEDs' idle current alone is over the ceiling, the frame is black.

`led.ma` shows the estimate sent, the estimate wanted before the limit, the scale and the ceiling. The status shows them
too.

## Commands

| Command | What it does |
|---|---|
| `led.on` | Turn the 5 V on and keep it on, even while black. Use it to measure the rail and the idle current |
| `led.off` | Turn off in order. Also stops effects |
| `led.fill <r> <g> <b> [w]` | Set every LED |
| `led.set <i> <r> <g> <b> [w]` | Set one LED (numbered from 0) |
| `led.bright <0-255> [0-31]` | Global brightness, and the brightness field for clocked types |
| `led.test [step_ms]` | **Needs a person.** All red, green, blue and white at 32/255, 1 s each. Then each LED in turn. Ends with an `ask:` line |
| `led.rainbow [period_s]` | Rainbow, one turn every 5 s |
| `led.chase [r g b] [lap_s]` | One LED with a tail runs along the chain |
| `led.bar <percent> [r g b]` | A bar showing a value |
| `led.type <type> [count] [order]` | Type, count and order of chain 1 (for example `led.type sk9822 30 BGR`, or `led.type 3-wire 10`). Lasts until config.json is read again |
| `led.chain2 <none\|type> [count] [order]` | Second one-wire chain on `LED_CLK` |
| `led.clock <hz>` | SPI clock for clocked types |
| `led.ma` | Current estimate and ceiling |
| `led.max <ma>` | Configured ceiling |
| `led.model <ma_per_channel> [idle_ua]` | Currents used by the estimate |
| `led.selfcheck` | Runs in `all`. Checks the encoder bytes, the order parsing, the current scaling and the effects on known frames. No hardware needed |

- Effects stop as soon as `fill`, `set` or `off` is used.
- The status key is `leds`. It holds the type, count, order, chain 2, clock (asked for and real), powered, held on,
  paused, brightness, estimated mA, wanted mA, ceiling, USB, limit scale, effect, frames sent and errors.

## API

See `include/leds/leds.h`. Every call is thread-safe. The encoders, the current estimate, the limiter and the effects
(`core.cpp`, `effects.cpp`) are plain C++ with no ESP-IDF. They can be built for a PC and unit-tested. `leds::self_test()`
and `leds::fx::self_test()` are the same checks that `led.selfcheck` runs.

## To measure on hardware

This list was written before the boards were built. Which of its detailed measurements have been done is not recorded here. Item 5 (one-wire timings) has not been done: 3-wire LEDs work (2026-12-17), but nobody has scoped them.

1. **5 V settle time.** Put a scope on the 5 V at the LED connector and trigger on `LED_EN` rising. Run `led.fill 32 32 32`
   with the LEDs connected. Measure the time until the rail is within 5% of 4.95 V and stays there. Set
   `CONFIG_NERF_LEDS_EN_SETTLE_MS` to about twice that. Also check that the first frame is right, with no random colours.
2. **5 V when off.** Measure the LED 5 V with `LED_EN` low and a battery fitted. If the TPS61023 passes the battery
   through when it is off, the LEDs stay powered. In that case the black frame is what keeps them dark.
3. **Clock and data when off.** After `led.off`, check on a scope that `LED_CLK` and `LED_DATA` stay low at the
   connector, before and after `LED_EN` falls. Check there is no spike when the driver lets go.
4. **SPI clock over the real cable.** Use `led.clock` and `led.test`, or a rainbow on all LEDs. Start at 4 MHz. Raise the
   clock until the far LEDs go wrong, then use about half of that. Scope clock and data at the far end of the cable.
   `status` shows the real clock the driver set.
5. **One-wire timings.** Scope `LED_DATA` after the level shifter with `led.type ws2812b`. Check the high times
   (about 400 ns and 800 ns) and the 300 us latch gap. The level shifter's delay can stretch or shrink the pulses.
6. **Current against the estimate.** Use a USB power meter, or a meter in the 5 V line. For each step, note the board's
   current first with the LEDs off:
   - `led.on` with black: the idle current.
   - `led.fill 255 0 0`, then green and blue: the current per channel.
   - `led.fill 255 255 255` with `led.max` high enough on battery.
   Compare each with `led.ma`. Set `led.model` (later config.json) from what you measure.
7. **Limit.** On USB, run `led.fill 255 255 255` on all LEDs. The measured LED current must stay under 150 mA plus a
   margin. The LEDs must not flicker. Unplug USB once power calls `set_usb_present(false)`: the LEDs should brighten
   up to 400 mA over about half a second.
8. **Flash pause.** Copy a file to the USB drive while a rainbow runs. The LEDs should freeze, with no wrong colours,
   then go on.
9. **Order and count.** Run `led.test` and answer the `ask:` line.
