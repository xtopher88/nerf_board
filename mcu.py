"""Blaster FX board: ESP32-S3-WROOM-1-N16R8. What each module signal needs, and which pins are restricted.

The GPIO matrix takes I2S, I2C, RMT (LED data) and plain GPIO to any free pin, so most signals can move. Limits from
Espressif's ESP32-S3 Series Datasheet v2.2:
- 2.3.4 and 2.3.5: GPIO0, 3, 45 and 46 are strapping pins. GPIO35 to 37 are used by this module's 8-line PSRAM. GPIO19
  and 20 are USB, and GPIO43 and 44 are UART0. None of these may be moved onto.
- Table 2-2, power-up glitches: of the pins a signal may use, only GPIO18 can glitch high. Keep outputs off it.
- 2.3.4 and Table 3-5: GPIO39 to 42 are the JTAG pads. JTAG uses the USB controller by default, which frees them, but
  they call for caution. Inputs only, so nothing on this board depends on them driving at start-up.
- Analog functions: ADC1 is GPIO1 to 10. KiCad's symbol does not list ADC inputs, so VBAT_SENSE is locked to an ADC1 pin.
"""
from kicad_builder.pin_rules import signal as _s

SYMBOL = "ESP32-S3-WROOM-1"
PACKAGE_PINS = 40
IO_PORT = r"IO(?:1|2|[4-9]|1[0-8]|21|38|39|4[0-2]|47|48)"      # the GPIOs a signal may be moved onto
PORT_PREFIX = "IO"
ADC_PREFIX = "ADC"                        # not in the symbol, so no signal may ask for kind "adc"
TIMERS = ()

WEAK = set()
NOT_5V = set()
INPUT_ONLY = {"IO18", "IO39", "IO40", "IO41", "IO42"}
PIN_NOTE = {"IO18": "can glitch high at power-up (Table 2-2): inputs only",
            **{f"IO{n}": "JTAG pad, free while JTAG uses USB (Table 3-5): inputs only" for n in (39, 40, 41, 42)}}

SIGNALS = {
    "BOOT": _s("lock", why="GPIO0 is the boot strapping pin"),
    "VBAT_SENSE": _s("lock", why="needs an ADC1 input (GPIO1 to 10). To move it, choose another ADC1 pin by hand"),
    "CHG_STAT": _s("in"), "USB_PGOOD": _s("in"), "TRIG_SENSE": _s("in"),
    "MODE": _s("in"), "AUX1": _s("in"), "AUX2": _s("in"),
    "IMU_INT": _s("in"), "LED_FAULT": _s("in"),
    "PWR_HOLD": _s("out"), "LED_EN": _s("out"), "AMP_SD": _s("out"), "STATUS_LED": _s("out"),
    "I2C_SDA": _s("out"), "I2C_SCL": _s("out"),                                    # driven both ways
    "I2S_BCLK": _s("out"), "I2S_LRCLK": _s("out"), "I2S_DOUT": _s("out"),
    "LED_DATA1": _s("out"), "LED_DATA2": _s("out"), "LED_DATA3": _s("out"),
}
GROUPS = {}
