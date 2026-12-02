"""Blaster FX board: ESP32-S3 sound, light and Bluetooth board for cosplay blasters.

Revision B, the small version (owner, 2026-11-29). 1S LiPo with USB-C charging, a trigger-operated soft-power latch, an I2S
speaker amplifier, an IMU, and one output for 5 to 10 APA102 LEDs with its own 5 V boost converter. The reasons for each
choice are in docs/rev-b.md, the layout is in docs/floor-plan.md, and open items are in docs/TODO.md. Revision A is on the
git branch order-files-rev-a. docs/part-selection.md still explains the parts the two share.

Net names follow the README's latch circuit. PG_N there is the latch's pull-down node, not the charger's power-good
output, which is CHG_PGOOD.

Support parts follow the part they serve, because the order here is a placement input.
"""
import re

from kicad_builder.design import Design as BaseDesign

# Nets fed from a connector or through a passive or FET. VBAT, CHG_OUT, +3V3 and VLED are driven by IC outputs.
POWER_FLAG_NETS = ["GND", "VBUS", "VSYS"]

# JLCPCB part number and maker's part number of every stock passive, by value key (live API, 2026-11-28).
PASSIVE = {
    "22": ("C25092", "0402WGF220JTCE"), "100": ("C25076", "0402WGF1000TCE"), "1k": ("C11702", "0402WGF1001TCE"),
    "2k": ("C4109", "0402WGF2001TCE"), "3.3k": ("C25890", "0402WGF3301TCE"), "3.6k": ("C25891", "0402WGF3601TCE"),
    "4.7k": ("C25900", "0402WGF4701TCE"), "5.1k": ("C25905", "0402WGF5101TCE"), "10k": ("C25744", "0402WGF1002TCE"),
    "56k": ("C25796", "0402WGF5602TCE"), "100k": ("C25741", "0402WGF1003TCE"), "732k": ("C27016", "0402WGF7323TCE"),
    "1M": ("C26083", "0402WGF1004TCE"),
    "470nF 25V": ("C92361", "CL05A474KA5NNNC"), "100nF 16V": ("C1525", "CL05B104KO5NNNC"),
    "1uF 25V": ("C52923", "CL05A105KA5NQNC"), "1uF 50V": ("C15849", "CL10A105KB8NNNC"),
    "10uF 10V": ("C19702", "CL10A106KP8NNNC"), "22uF 25V": ("C45783", "CL21A226MAQNNNE"),
}
C_FP = {"1uF 50V": "C0603", "10uF 10V": "C0603", "22uF 25V": "C0805"}


class Design(BaseDesign):
    FP = {**BaseDesign.FP,
          "WROOM1": "parts:Espressif_ESP32-S3-WROOM-1_NoVias",
          "USBC": "parts:HRO_TYPE-C-31-M-12",
          "VQFN16": "Package_DFN_QFN:VQFN-16-1EP_3x3mm_P0.5mm_EP1.6x1.6mm_ThermalVias",
          "TQFN16": "Package_DFN_QFN:TQFN-16-1EP_3x3mm_P0.5mm_EP1.23x1.23mm_ThermalVias",
          "LGA14": "parts:Bosch_BMI270_LGA-14_3x2.5mm_P0.5mm",
          "SOD882": "Diode_SMD:D_SOD-882",
          "SOT323": "Package_TO_SOT_SMD:SOT-323_SC-70",
          "SOT563": "Package_TO_SOT_SMD:SOT-563",
          "VSSOP8": "parts:VSSOP-8_TI_DCU0008A",
          "L2520": "Inductor_SMD:L_Changjiang_FTC252012S",
          "F0603": "Fuse:Fuse_0603_1608Metric",
          "B3U": "Button_Switch_SMD:SW_SPST_B3U-3000P",
          "TPD1": "TestPoint:TestPoint_Pad_D1.0mm",
          "EZMATE_2": "parts:Molex_Pico-EZmate_78171-0002_1x02-1MP_P1.20mm_Vertical_SmallCourtyard",
          "EZMATE_3": "parts:Molex_Pico-EZmate_78171-0003_1x03-1MP_P1.20mm_Vertical_SmallCourtyard",
          "EZMATE_4": "parts:Molex_Pico-EZmate_78171-0004_1x04-1MP_P1.20mm_Vertical_SmallCourtyard"}
    HEIGHT = {**BaseDesign.HEIGHT, "WROOM1": 3.1, "USBC": 3.3, "VQFN16": 1.0, "TQFN16": 0.8, "LGA14": 0.87,
              "SOD882": 0.5, "SOT323": 1.1, "SOT563": 0.6, "VSSOP8": 0.9, "L2520": 1.2, "F0603": 0.6,
              "B3U": 1.35, "TPD1": 0.0, "EZMATE_2": 1.55, "EZMATE_3": 1.55, "EZMATE_4": 1.55}
    NO_BOM = (*BaseDesign.NO_BOM, "TPD1")

    def r(self, a, b, value, **kw):
        lcsc, mpn = PASSIVE[value]
        return self.R(a, b, value, "R0402", lcsc=lcsc, mpn=mpn, **kw)

    def c(self, a, b, value, **kw):
        lcsc, mpn = PASSIVE[value]
        return self.C(a, b, value, C_FP.get(value, "C0402"), lcsc=lcsc, mpn=mpn, **kw)

    def esd(self, net, tag):
        """ESD diode from a wire that leaves the board to ground. Bidirectional, so either way round."""
        return self.add("D", "Device:D_TVS", "PESD5V0S1BL", "SOD882", {1: net, 2: "GND"}, tag=tag, lcsc="C84374",
                        mpn="Nexperia PESD5V0S1BL,315", note="Place at the connector")

    def ezmate(self, value, nets, tag, lcsc, mpn, note=""):
        """Molex Pico-EZmate 1.2 mm header, plug pushed down from above. Its solder tabs go to ground."""
        n = len(nets)
        pins = {**{i + 1: net for i, net in enumerate(nets)}, "MP": "GND"}
        return self.add("J", f"Connector_Generic_MountingPin:Conn_01x{n:02d}_MountingPin", value, f"EZMATE_{n}", pins,
                        tag=tag, lcsc=lcsc, mpn=mpn, note=note)


# The module's pins: number, KiCad pin name, net, function, note. Change movable signals only with `pinmap --apply`
# (rules in mcu.py).
MCU_PINS = [
    (1, "GND", "GND", "", ""),
    (2, "3V3", "+3V3", "", ""),
    (3, "EN", "EN", "", ""),
    (4, "IO4", "NC", "", "spare"),
    (5, "IO5", "NC", "", "spare"),
    (6, "IO6", "AMP_SD", "GPIO out", ""),
    (7, "IO7", "LED_CLK", "GPIO out", ""),
    (8, "IO15", "LED_DATA", "GPIO out", ""),
    (9, "IO16", "I2S_DOUT", "GPIO out", ""),
    (10, "IO17", "I2S_BCLK", "GPIO out", ""),
    (11, "IO18", "NC", "", "spare; can glitch high at power-up (Table 2-2): inputs only"),
    (12, "IO8", "I2S_LRCLK", "GPIO out", ""),
    (13, "USB_D-", "MCU_DM", "", "USB"),
    (14, "USB_D+", "MCU_DP", "", "USB"),
    (15, "IO3", "NC", "", "strapping pin, left open"),
    (16, "IO46", "NC", "", "strapping pin, left open"),
    (17, "IO9", "VBAT_SENSE", "", "ADC1 input, battery / 2"),
    (18, "IO10", "NC", "", "spare"),
    (19, "IO11", "LED_EN", "GPIO out", ""),
    (20, "IO12", "IMU_INT", "GPIO in", ""),
    (21, "IO13", "I2C_SCL", "GPIO out", ""),
    (22, "IO14", "USB_PGOOD", "GPIO in", ""),
    (23, "IO21", "TRIG_SENSE", "GPIO in", ""),
    (24, "IO47", "PWR_HOLD", "GPIO out", ""),
    (25, "IO48", "CHG_STAT", "GPIO in", ""),
    (26, "IO45", "NC", "", "strapping pin, left open"),
    (27, "IO0", "BOOT", "", "strapping pin"),
    (28, "IO35", "NC", "", "PSRAM"),
    (29, "IO36", "NC", "", "PSRAM"),
    (30, "IO37", "NC", "", "PSRAM"),
    (31, "IO38", "STATUS_LED", "GPIO out", ""),
    (32, "IO39", "NC", "", "spare; JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (33, "IO40", "MODE", "GPIO in", "JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (34, "IO41", "NC", "", "spare; JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (35, "IO42", "NC", "", "spare; JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (36, "RXD0", "RXD0", "", ""),
    (37, "TXD0", "TXD0", "", ""),
    (38, "IO2", "NC", "", "spare"),
    (39, "IO1", "I2C_SDA", "GPIO out", ""),
    (40, "GND", "GND", "", ""),
    (41, "GND", "GND", "", ""),
]


def build():
    d = Design()

    # =====================================================================================
    d.sheet("charge", "USB-C, battery and charging")
    # =====================================================================================
    d.group("usb", "USB-C port",
            "USB 2.0 device. A separate 5.1k on each CC pin. Each data line passes through the ESD array, in at pin 1 or 3 "
            "and out at the opposite pin (ST's flow-through layout). 22 ohm in series at the module, as Espressif suggests.")
    d.add("J", "Connector:USB_C_Receptacle_USB2.0_16P", "TYPE-C-31-M-12", "USBC",
          {"A4": "VBUS", "A9": "VBUS", "B4": "VBUS", "B9": "VBUS",
           "A1": "GND", "A12": "GND", "B1": "GND", "B12": "GND", "SH": "GND", "A5": "CC1", "B5": "CC2",
           "A7": "USB_DM", "B7": "USB_DM", "A6": "USB_DP", "B6": "USB_DP"},
          tag="J_USB", lcsc="C165948", mpn="Korean Hroparts TYPE-C-31-M-12", note="USB edge, between BOOT and RESET")
    d.r("CC1", "GND", "5.1k", tag="R_CC1")
    d.r("CC2", "GND", "5.1k", tag="R_CC2")
    # The data lines pass through U_ESD, in at pins 1 and 3 and out at 6 and 4 (ST DS4260 rev 7, Figures 15 and 17; owner, 2026-12-01).
    # D- on I/O1 (pins 1 and 6), where the routing put it
    d.usb_esd("USB_DP", "USB_DM", "ESD_DP", "ESD_DM", dm_first=True, tag="U_ESD", note="Place at the connector")
    d.r("ESD_DM", "MCU_DM", "22", tag="R_DM", note="Place at the module")
    d.r("ESD_DP", "MCU_DP", "22", tag="R_DP", note="Place at the module")

    d.group("battery", "Battery input and voltage sense",
            "Pin 1 = +, pin 2 = not connected, pin 3 = -. Three pins, so the battery plug matches no other connector on the "
            "board. There is no reverse-battery protection: check the plug with a meter. Pico-EZmate is rated 1.5 A per "
            "contact with 28 AWG wire. {F_BAT} carries 1.5 A continuously and opens within 5 s at 4 A. Sense: 2.1 V at 4.2 V.")
    d.ezmate("BATTERY", ["VBAT_IN", "NC", "GND"], "J_BAT", "C564183", "Molex 78171-0003",
                 "Pin 1 is + and pin 3 is -. Print + and - beside the connector")
    d.add("F", "Device:Fuse", "2A 32V", "F0603", {1: "VBAT_IN", 2: "VBAT"}, tag="F_BAT", lcsc="C187605",
          mpn="Littelfuse 0467002.NRHF", note="Very fast-acting, one-time. Do not fit a larger or slower fuse. Place at the "
          "connector (docs/rev-b.md)")
    d.r("VBAT", "VBAT_SENSE", "1M", tag="R_VS_TOP")
    d.r("VBAT_SENSE", "GND", "1M", tag="R_VS_BOT")
    d.c("VBAT_SENSE", "GND", "100nF 16V", tag="C_VS", note="At the ADC pin: supplies the sampling charge")

    d.group("charger", "LiPo charger with power path (BQ24074)",
            "Input limited to 500 mA (EN1 high, EN2 low). EN1 is fed from VBUS, not CHG_OUT, so it draws nothing from "
            "the battery. {R_CHG_ILIM} must still be fitted, or charging is disabled. {R_ISET} sets the charge current "
            "(890 V / {R_ISET}): about 250 mA. The cell must allow 275 mA. {R_TMR} sets the timer to about 7.5 h. ITERM open: "
            "charging ends at 10 %. {TH_BOARD} measures the board, not the cell. Charging pauses outside about 3.5 to 47 C. "
            "Never replace it with a fixed 10k.")
    d.add("U", "Battery_Management:BQ24074RGT", "BQ24074RGTR", "VQFN16",
          {13: "VBUS", 10: "CHG_OUT", 11: "CHG_OUT", 2: "VBAT", 3: "VBAT", 8: "GND", 17: "GND",
           1: "TS", 4: "GND", 5: "GND", 6: "CHG_EN1", 7: "CHG_PGOOD", 9: "CHG_STAT",
           12: "CHG_ILIM", 14: "CHG_TMR", 15: "NC", 16: "CHG_ISET"},
          tag="U_CHG", lcsc="C54313", mpn="TI BQ24074RGTR", note="CE low: charging enabled")
    d.c("VBUS", "GND", "1uF 50V", tag="C_CHG_IN", note="IN pin: 1 to 10 uF")
    d.c("CHG_OUT", "GND", "10uF 10V", tag="C_CHG_OUT", note="OUT pins: 4.7 to 47 uF")
    d.c("VBAT", "GND", "10uF 10V", tag="C_CHG_BAT", note="BAT pins: 4.7 to 47 uF")
    d.add("TH", "Device:Thermistor_NTC", "10k B3950", "R0603", {1: "TS", 2: "GND"}, tag="TH_BOARD",
          lcsc="C279936", mpn="Sunlord SDNT1608X103F3950FTF", note="Away from the charger, the boost converter and the module")
    d.r("VBUS", "CHG_EN1", "100k", tag="R_EN1_TOP", note="EN1 is about 2 V on a 5 V USB supply, after the pin's input "
        "current (logic high is 1.4 to 6 V)")
    d.r("CHG_EN1", "GND", "100k", tag="R_EN1_BOT")
    d.r("CHG_TMR", "GND", "56k", tag="R_TMR", note="Charge timer about 7.5 h (5.6 to 9.3 h)")
    d.r("CHG_ILIM", "GND", "3.3k", tag="R_CHG_ILIM", note="Must be fitted. Only sets the limit (about 460 mA) if EN2 is "
        "high and EN1 is low; the 500 mA USB mode is used here")
    d.r("CHG_ISET", "GND", "3.6k", tag="R_ISET", note="247 mA (219 to 274 with tolerances). 1 %, 590 ohm to 8.9k. Others: "
        "4.7k = 189 mA, 3.0k = 297 mA, 2.2k = 405 mA, 1.8k = 494 mA, 1.5k = 593 mA, 1.2k = 742 mA "
        "(docs/part-selection.md 3.13)")
    d.r("CHG_STAT", "+3V3", "10k", tag="R_CHG_STAT", note="CHG is open-drain, low while charging")

    # =====================================================================================
    d.sheet("power", "Soft power and 3.3 V")
    # =====================================================================================
    d.group("latch", "Soft-power latch",
            "Pulling PG_N low turns {Q_PWR} on. The trigger does it through {D_TRIG}, the firmware through {Q_HOLD}, and USB "
            "power through {D_USB}, which the bootloader buttons also need. {D_USB} and {R_PGOOD} stop the pull-up "
            "{R_USB_PGOOD} from holding the board on. The gate timing ({R_SOFT}, {C_SOFT}) limits the turn-on current. "
            "VSYS feeds everything, including the LED boost converter.")
    d.PFET("LATCH_GATE", "VSYS", "CHG_OUT", "DMP2035U", tag="Q_PWR", lcsc="C110499", mpn="Diodes DMP2035U-7")
    d.r("CHG_OUT", "PG_N", "10k", tag="R_OFF", note="Holds {Q_PWR} off. 10k, not 100k: the BAT54Cs leak when hot")
    d.r("PG_N", "LATCH_GATE", "100k", tag="R_SOFT", note="Soft start with {C_SOFT}")
    d.c("CHG_OUT", "LATCH_GATE", "470nF 25V", tag="C_SOFT", note="Soft start with {R_SOFT}, sized by simulating the inrush")
    d.c("VSYS", "GND", "22uF 25V", tag="C_VSYS", note="Bulk. The amplifier, regulator and boost converter each have their own 10 uF")
    d.add("D", "Diode:BAT54CW", "BAT54CW", "SOT323", {1: "PG_N", 2: "TRIG_SENSE", 3: "TRIG"}, tag="D_TRIG",
          lcsc="C82467", mpn="onsemi BAT54CWT1G")
    d.r("CHG_OUT", "TRIG", "10k", tag="R_TRIG", note="10k, not 100k: {D_TRIG} leaks when hot")
    d.r("TRIG_SENSE", "+3V3", "10k", tag="R_TRIG_SENSE")
    d.add("D", "Diode:BAT54CW", "BAT54CW", "SOT323", {1: "PG_N", 2: "USB_PGOOD", 3: "CHG_PGOOD"}, tag="D_USB",
          lcsc="C82467", mpn="onsemi BAT54CWT1G")
    d.r("CHG_OUT", "CHG_PGOOD", "10k", tag="R_PGOOD",
        note="Keeps {D_USB} reverse-biased when there is no USB power. 10k, not 100k: {D_USB} leaks when hot")
    d.r("USB_PGOOD", "+3V3", "10k", tag="R_USB_PGOOD")
    d.add("Q", "Transistor_FET:Q_NMOS_GSD", "2N7002W", "SOT323", {1: "PWR_HOLD", 2: "GND", 3: "PG_N"}, tag="Q_HOLD",
          lcsc="C190607", mpn="JSCJ 2N7002W")
    d.r("PWR_HOLD", "GND", "100k", tag="R_HOLD", note="Off at reset")

    d.group("ldo", "3.3 V regulator (TLV75733P)", "1 A LDO, always on when VSYS is on. 1 to 200 uF on the output.")
    d.add("U", "Regulator_Linear:TLV75733PDBV", "TLV75733PDBVR", "SOT23-5",
          {1: "VSYS", 2: "GND", 3: "VSYS", 4: "NC", 5: "+3V3"}, tag="U_LDO", lcsc="C485517", mpn="TI TLV75733PDBVR")
    d.c("VSYS", "GND", "10uF 10V", tag="C_LDO_IN")
    d.c("+3V3", "GND", "10uF 10V", tag="C_LDO_OUT")

    # =====================================================================================
    d.sheet("mcu", "ESP32-S3 module, buttons, status LED and IMU")
    # =====================================================================================
    d.group("mcu", "ESP32-S3-WROOM-1-N16R8",
            "GPIO35 to 37 are used by the PSRAM. The strapping pins GPIO3, 45 and 46 are left open. The other pins are "
            "chosen to suit the layout.")
    d.add("U", "RF_Module:ESP32-S3-WROOM-1", "WROOM-1-N16R8", "WROOM1",
          {n: net for n, _, net, _, _ in MCU_PINS if net != "NC"},
          tag="U_MCU", lcsc="C2913202", mpn="Espressif ESP32-S3-WROOM-1-N16R8",
        note="Antenna past the board edge")
    d.c("+3V3", "GND", "22uF 25V", tag="C_MCU_BULK")
    d.c("+3V3", "GND", "100nF 16V", tag="C_MCU_HF", note="At the 3V3 pin")

    d.group("buttons", "RESET and BOOT buttons",
            "Right-angle, on the USB edge. Plug in USB, hold BOOT and tap RESET. On battery, RESET turns the board off "
            "unless the trigger is held. 10k and 1 uF on EN, and a pull-up on BOOT, are from Espressif's checklist.")
    d.r("+3V3", "EN", "10k", tag="R_EN")
    d.c("EN", "GND", "1uF 25V", tag="C_EN", note="At the module's EN pin")
    d.add("SW", "Switch:SW_Push", "RESET", "B3U", {1: "EN", 2: "GND"}, tag="SW_RESET", lcsc="C963349",
          mpn="Omron B3U-3000P")
    d.r("+3V3", "BOOT", "10k", tag="R_BOOT")
    d.add("SW", "Switch:SW_Push", "BOOT", "B3U", {1: "BOOT", 2: "GND"}, tag="SW_BOOT", lcsc="C963349",
          mpn="Omron B3U-3000P")

    d.group("led", "Status LED", "STATUS_LED high lights it.")
    d.r("STATUS_LED", "LED_A", "1k", tag="R_STATUS")
    d.LED("LED_A", "GND", "red", tag="D_STATUS", lcsc="C2286", mpn="Hubei KENTO KT-0603R")

    d.group("uart", "UART0 test pads", "Boot log and recovery. USB is the normal way to program the board.")
    for net in ("TXD0", "RXD0", "GND"):
        d.add("TP", "Connector:TestPoint", net, "TPD1", {1: net}, tag=f"TP_{net}")

    d.group("imu", "IMU (BMI270)",
            "I2C address 0x68 (SDO low). CSB high selects I2C. ASDx and ASCx are left open: Bosch says never to connect "
            "them to ground. Firmware must load Bosch's 8 KB configuration file after every power-up or soft reset.")
    d.add("U", "parts:BMI270", "BMI270", "LGA14",
          {1: "GND", 2: "NC", 3: "NC", 4: "IMU_INT", 5: "+3V3", 6: "GND", 7: "GND", 8: "+3V3", 9: "NC", 10: "NC",
           11: "NC", 12: "+3V3", 13: "I2C_SCL", 14: "I2C_SDA"}, tag="U_IMU", lcsc="C2836813", mpn="Bosch BMI270")
    d.c("+3V3", "GND", "100nF 16V", tag="C_IMU_VDD", note="VDD")
    d.c("+3V3", "GND", "100nF 16V", tag="C_IMU_VDDIO", note="VDDIO")
    d.r("I2C_SDA", "+3V3", "4.7k", tag="R_SDA")
    d.r("I2C_SCL", "+3V3", "4.7k", tag="R_SCL")

    # =====================================================================================
    d.sheet("io", "Switch inputs and audio")
    # =====================================================================================
    d.group("switches", "Trigger and mode inputs",
            "Pin 1 = signal, pin 2 = ground. Each switch closes its signal to ground. TRIG goes straight to the latch. MODE "
            "has a 10k pull-up and a 1k / 100 nF filter. Both have an ESD diode.")
    for name, label in (("TRIG", "TRIGGER"), ("MODE", "MODE")):
        raw = name if name == "TRIG" else f"{name}_IN"
        d.ezmate(label, [raw, "GND"], f"J_{name}", "C505023", "Molex 78171-0002")
        d.esd(raw, f"D_SW_{name}")
        if name != "TRIG":
            d.r(raw, "+3V3", "10k", tag=f"R_{name}_PU")
            d.r(raw, name, "1k", tag=f"R_{name}")
            d.c(name, "GND", "100nF 16V", tag=f"C_{name}")

    d.group("audio", "Speaker amplifier (MAX98357A)",
            "I2S class D, powered from VSYS. AMP_SD high plays the left channel, so firmware puts the mono sound there. "
            "{R_AMP_SD} protects SD_MODE, and its internal 100k keeps the amplifier off at reset. GAIN open: 9 dB. "
            "Keep the speaker wires twisted.")
    d.add("U", "parts:MAX98357AETE", "MAX98357AETE+T", "TQFN16",
          {1: "I2S_DOUT", 2: "NC", 3: "GND", 4: "AMP_SD_R", 5: "NC", 6: "NC", 7: "VSYS", 8: "VSYS", 9: "SPK_P",
           10: "SPK_N", 11: "GND", 12: "NC", 13: "NC", 14: "I2S_LRCLK", 15: "GND", 16: "I2S_BCLK", 17: "GND"},
          tag="U_AMP", lcsc="C910544", mpn="Analog Devices MAX98357AETE+T")
    d.c("VSYS", "GND", "10uF 10V", tag="C_AMP_BULK")
    d.c("VSYS", "GND", "100nF 16V", tag="C_AMP", note="At the VDD pins")
    d.r("AMP_SD", "AMP_SD_R", "2k", tag="R_AMP_SD")
    d.ezmate("SPEAKER", ["SPK_P", "SPK_N"], "J_SPK", "C505023", "Molex 78171-0002",
                 "Neither side is ground")

    # =====================================================================================
    d.sheet("leds", "LED 5 V supply and output")
    # =====================================================================================
    d.group("boost", "5 V boost converter for the LEDs (TPS61023)",
            "LED_EN high turns it on. {R_LED_EN} keeps it off when the MCU is off or in reset. Off disconnects VLED from VSYS, "
            "so there is no separate LED switch. VLED = 0.595 V x (1 + {R_FB_TOP} / {R_FB_BOT}) = 4.95 V. A dead short "
            "is limited to about 0.35 A, but an overload is not: {F_BAT} and the firmware's brightness limit protect the "
            "battery path. {L_BOOST}: Isat 5.6 A in JLC's listing.")
    d.add("U", "parts:TPS61023DRL", "TPS61023DRLR", "SOT563",
          {1: "BST_FB", 2: "LED_EN", 3: "VSYS", 4: "GND", 5: "BST_SW", 6: "VLED"},
          tag="U_BOOST", lcsc="C919459", mpn="TI TPS61023DRLR")
    d.add("L", "Device:L", "1uH", "L2520", {1: "VSYS", 2: "BST_SW"}, tag="L_BOOST", lcsc="C5832370",
          mpn="cjiang FTC252012S1R0MBCA", note="At the SW pin: keep BST_SW small")
    d.c("VSYS", "GND", "10uF 10V", tag="C_BST_IN", note="At VIN and GND")
    d.c("VLED", "GND", "22uF 25V", tag="C_BST_OUT1", note="At VOUT and GND. TI needs at least 4 uF after DC bias")
    d.c("VLED", "GND", "22uF 25V", tag="C_BST_OUT2")
    d.r("VLED", "BST_FB", "732k", tag="R_FB_TOP", note="At the FB pin")
    d.r("BST_FB", "GND", "100k", tag="R_FB_BOT", note="At the FB pin")
    d.r("LED_EN", "GND", "10k", tag="R_LED_EN")

    d.group("led_out", "LED output (APA102: clock and data)",
            "APA102 needs 0.7 x VDD for a high level, about 3.5 V, so {U_LS} shifts the 3.3 V signals to VLED. With either "
            "supply off, its outputs are off, so it cannot power the LEDs through their data pins. The pull-downs hold its "
            "inputs low during reset. {J_LED}: 1 = 5 V, 2 = clock (CI), 3 = data (DI), 4 = ground.")
    d.add("U", "Logic_LevelTranslator:SN74LVC2T45DCUR", "SN74LVC2T45DCUR", "VSSOP8",
          {1: "+3V3", 2: "LED_DATA", 3: "LED_CLK", 4: "GND", 5: "+3V3", 6: "LED_CLK_Y", 7: "LED_DATA_Y", 8: "VLED"},
          tag="U_LS", lcsc="C15741", mpn="TI SN74LVC2T45DCUR", note="DIR high: A to B")
    d.c("+3V3", "GND", "100nF 16V", tag="C_LS_A")
    d.c("VLED", "GND", "100nF 16V", tag="C_LS_B")
    for n in ("CLK", "DATA"):
        d.r(f"LED_{n}", "GND", "100k", tag=f"R_PD_{n}")
    for n in ("CLK", "DATA"):
        d.r(f"LED_{n}_Y", f"LED_{n}_OUT", "100", tag=f"R_{n}", note="At the level shifter")
        d.esd(f"LED_{n}_OUT", f"D_{n}")
    d.ezmate("LED", ["VLED", "LED_CLK_OUT", "LED_DATA_OUT", "GND"], "J_LED", "C588524", "Molex 78171-0004")

    # {TAG} in a note becomes the reference on the drawing, so the notes stay right when parts are renumbered.
    refs = {p.tag: p.ref for p in d.parts}
    named = lambda s: re.sub(r"\{(\w+)\}", lambda m: refs[m[1]], s)          # noqa: E731
    for gid, (sheet, title, note) in d.groups.items():
        d.groups[gid] = (sheet, title, named(note))
    for p in d.parts:
        p.note = named(p.note)
    return d
