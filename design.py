"""Blaster FX board: ESP32-S3 sound, light and Bluetooth board for cosplay blasters.

1S LiPo (JST PH) with USB-C charging, a trigger-operated soft-power latch, an I2S speaker amplifier, an IMU and three
WS2812B-V6 outputs on one switched, current-limited supply. The reasons for each choice are in docs/part-selection.md,
the edge layout is in docs/floor-plan.md, and open items are in docs/TODO.md.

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
    "22": ("C25092", "0402WGF220JTCE"), "330": ("C25104", "0402WGF3300TCE"), "1k": ("C11702", "0402WGF1001TCE"),
    "2k": ("C4109", "0402WGF2001TCE"), "3.3k": ("C25890", "0402WGF3301TCE"), "4.7k": ("C25900", "0402WGF4701TCE"),
    "5.1k": ("C25905", "0402WGF5101TCE"), "10k": ("C25744", "0402WGF1002TCE"), "100k": ("C25741", "0402WGF1003TCE"),
    "1M": ("C26083", "0402WGF1004TCE"),
    "0": ("C21189", "0603WAF0000T5E"), "3.6k": ("C22980", "0603WAF3601T5E"), "24k": ("C23352", "0603WAF2402T5E"), "56k": ("C23206", "0603WAF5602T5E"),
    "470nF 25V": ("C92361", "CL05A474KA5NNNC"), "100nF 16V": ("C1525", "CL05B104KO5NNNC"),
    "1uF 25V": ("C52923", "CL05A105KA5NQNC"), "1uF 50V": ("C15849", "CL10A105KB8NNNC"),
    "10uF 10V": ("C19702", "CL10A106KP8NNNC"), "22uF 25V": ("C45783", "CL21A226MAQNNNE"),
    "100uF 6.3V": ("C15008", "CL31A107MQHNNNE"),
}
R_0603 = ("0", "3.6k", "24k", "56k")
C_FP = {"1uF 50V": "C0603", "10uF 10V": "C0603", "22uF 25V": "C0805", "100uF 6.3V": "C1206"}


class Design(BaseDesign):
    FP = {**BaseDesign.FP,
          "WROOM1": "RF_Module:ESP32-S3-WROOM-1",
          "USBC": "parts:HRO_TYPE-C-31-M-12",
          "PH2": "parts:JST_S2B-PH-SM4-TB",
          "VQFN16": "Package_DFN_QFN:VQFN-16-1EP_3x3mm_P0.5mm_EP1.6x1.6mm_ThermalVias",
          "TQFN16": "Package_DFN_QFN:TQFN-16-1EP_3x3mm_P0.5mm_EP1.23x1.23mm_ThermalVias",
          "LGA14": "parts:Bosch_BMI270_LGA-14_3x2.5mm_P0.5mm",
          "SOD323": "Diode_SMD:D_SOD-323",
          "SKRTLA": "parts:Alps_SKRTLAE010",
          "SJ2": "Jumper:SolderJumper-2_P1.3mm_Bridged_RoundedPad1.0x1.5mm",
          "TPD1": "TestPoint:TestPoint_Pad_D1.0mm",
          "ML2": "parts:Molex_Micro-Lock_Plus_505567-0271_1x02-1MP_P1.25mm_Horizontal",
          "ML3": "parts:Molex_Micro-Lock_Plus_505567-0371_1x03-1MP_P1.25mm_Horizontal",
          "HOLE_M2": "MountingHole:MountingHole_2.2mm_M2"}
    HEIGHT = {**BaseDesign.HEIGHT, "WROOM1": 3.1, "USBC": 3.3, "PH2": 5.5, "VQFN16": 1.0, "TQFN16": 0.8, "LGA14": 0.87,
              "SOD323": 1.1, "SKRTLA": 3.4, "SJ2": 0.0, "TPD1": 0.0, "ML2": 4.2, "ML3": 4.2, "HOLE_M2": 0.0}
    NO_BOM = (*BaseDesign.NO_BOM, "TPD1", "SJ2", "HOLE_M2")

    def back_to(self, gid):
        """Add more parts to an earlier block. They take the next free numbers, so no existing part is renumbered."""
        assert gid in self.groups
        self._group = gid

    def r(self, a, b, value, **kw):
        lcsc, mpn = PASSIVE[value]
        return self.R(a, b, value, "R0603" if value in R_0603 else "R0402", lcsc=lcsc, mpn=mpn, **kw)

    def c(self, a, b, value, **kw):
        lcsc, mpn = PASSIVE[value]
        return self.C(a, b, value, C_FP.get(value, "C0402"), lcsc=lcsc, mpn=mpn, **kw)

    def esd(self, net, tag):
        """ESD diode from a wire that leaves the board to ground. Bidirectional, so either way round."""
        return self.add("D", "Device:D_TVS", "PESD5V0", "SOD323", {1: net, 2: "GND"}, tag=tag, lcsc="C2827694",
                        mpn="TECH PUBLIC PESD5V0S1BA", note="Place at the connector. Clamping voltage, leakage and "
                        "capacitance not checked in the datasheet")

    def micro_lock(self, value, nets, tag, lcsc, mpn, note=""):
        """Molex Micro-Lock Plus 1.25 mm right-angle header. Its solder tabs go to ground."""
        n = len(nets)
        pins = {**{i + 1: net for i, net in enumerate(nets)}, "MP": "GND"}
        return self.add("J", f"Connector_Generic_MountingPin:Conn_01x{n:02d}_MountingPin", value, f"ML{n}", pins,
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
    (7, "IO7", "LED_DATA1", "GPIO out", ""),
    (8, "IO15", "LED_DATA2", "GPIO out", ""),
    (9, "IO16", "I2S_DOUT", "GPIO out", ""),
    (10, "IO17", "I2S_BCLK", "GPIO out", ""),
    (11, "IO18", "NC", "", "spare; can glitch high at power-up (Table 2-2): inputs only"),
    (12, "IO8", "I2S_LRCLK", "GPIO out", ""),
    (13, "USB_D-", "MCU_DM", "", "USB"),
    (14, "USB_D+", "MCU_DP", "", "USB"),
    (15, "IO3", "NC", "", "strapping pin, left open"),
    (16, "IO46", "NC", "", "strapping pin, left open"),
    (17, "IO9", "VBAT_SENSE", "", "ADC1 input, battery / 2"),
    (18, "IO10", "LED_FAULT", "GPIO in", ""),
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
    (32, "IO39", "AUX1", "GPIO in", "JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (33, "IO40", "MODE", "GPIO in", "JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (34, "IO41", "AUX2", "GPIO in", "JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (35, "IO42", "NC", "", "spare; JTAG pad, free while JTAG uses USB (Table 3-5): inputs only"),
    (36, "RXD0", "RXD0", "", ""),
    (37, "TXD0", "TXD0", "", ""),
    (38, "IO2", "LED_DATA3", "GPIO out", ""),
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
            "USB 2.0 device. A separate 5.1k on each CC pin. The ESD array's two pins per line are the same node, so each "
            "line is wired to both. 22 ohm in series at the module, as Espressif suggests.")
    d.add("J", "Connector:USB_C_Receptacle_USB2.0_16P", "TYPE-C-31-M-12", "USBC",
          {"A4": "VBUS", "A9": "VBUS", "B4": "VBUS", "B9": "VBUS",
           "A1": "GND", "A12": "GND", "B1": "GND", "B12": "GND", "SH": "GND", "A5": "CC1", "B5": "CC2",
           "A7": "USB_DM", "B7": "USB_DM", "A6": "USB_DP", "B6": "USB_DP"},
          tag="J_USB", lcsc="C165948", mpn="Korean Hroparts TYPE-C-31-M-12", note="Edge 1, between BOOT and RESET")
    d.r("CC1", "GND", "5.1k")
    d.r("CC2", "GND", "5.1k")
    d.add("U", "Power_Protection:USBLC6-2SC6", "USBLC6-2SC6", "SOT23-6",
          {1: "USB_DM", 6: "USB_DM", 3: "USB_DP", 4: "USB_DP", 5: "VBUS", 2: "GND"},
          tag="U_ESD", lcsc="C7519", mpn="ST USBLC6-2SC6", note="Place at the connector")
    d.r("USB_DM", "MCU_DM", "22", tag="R_DM", note="Place at the module")
    d.r("USB_DP", "MCU_DP", "22", tag="R_DP", note="Place at the module")

    d.group("battery", "Battery input and voltage sense",
            "Pad 1 = +, pad 2 = - (KiCad's pad numbers). Checked against SparkFun and Adafruit packs: check any other pack "
            "with a meter. SparkFun's own footprint numbers the two pads the other way round. There is no "
            "reverse-battery protection. JST PH is rated 2 A. {F_BAT} opens within 5 s at 5 A, the charger's absolute "
            "maximum. Sense: 2.1 V at 4.2 V.")
    d.add("J", "Connector_Generic_MountingPin:Conn_01x02_MountingPin", "BATTERY", "PH2",
          {1: "VBAT_IN", 2: "GND", "MP": "GND"}, tag="J_BAT", lcsc="C295747", mpn="JST S2B-PH-SM4-TB(LF)(SN)",
          note="Pad 1 is + and pad 2 is -, checked against SparkFun and Adafruit packs (docs/TODO.md). Print + and - "
          "beside the connector")
    d.add("F", "Device:Fuse", "2.5A 32V", "F1206", {1: "VBAT_IN", 2: "VBAT"}, tag="F_BAT", lcsc="C187599",
          mpn="Littelfuse 046602.5NRHF", note="Very fast-acting, one-time. Do not fit a larger or slower fuse. Place at the "
          "connector (docs/part-selection.md 3.15)")
    d.r("VBAT", "VBAT_SENSE", "1M")
    d.r("VBAT_SENSE", "GND", "1M")
    d.c("VBAT_SENSE", "GND", "100nF 16V", note="At the ADC pin: supplies the sampling charge")

    d.group("charger", "LiPo charger with power path (BQ24074)",
            "Input limited to 500 mA (EN1 high, EN2 low). EN1 is fed from VBUS, not CHG_OUT, so it draws nothing from "
            "the battery. {R_CHG_ILIM} must still be fitted, or charging is disabled. {R_ISET} sets the charge current "
            "(890 V / {R_ISET}): about 250 mA. The cell must allow 275 mA. {R_TMR} sets the timer to about 7.5 h. ITERM open: "
            "charging ends at 10 %.")
    d.add("U", "Battery_Management:BQ24074RGT", "BQ24074RGTR", "VQFN16",
          {13: "VBUS", 10: "CHG_OUT", 11: "CHG_OUT", 2: "VBAT", 3: "VBAT", 8: "GND", 17: "GND",
           1: "TS", 4: "GND", 5: "GND", 6: "CHG_EN1", 7: "CHG_PGOOD", 9: "CHG_STAT",
           12: "CHG_ILIM", 14: "CHG_TMR", 15: "NC", 16: "CHG_ISET"},
          tag="U_CHG", lcsc="C54313", mpn="TI BQ24074RGTR", note="CE low: charging enabled")
    d.c("VBUS", "GND", "1uF 50V", tag="C_CHG_IN", note="IN pin: 1 to 10 uF")
    d.c("CHG_OUT", "GND", "10uF 10V", tag="C_CHG_OUT", note="OUT pins: 4.7 to 47 uF")
    d.c("VBAT", "GND", "10uF 10V", tag="C_CHG_BAT", note="BAT pins: 4.7 to 47 uF")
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

    d.group("thermistor", "Battery thermistor",
            "10k B3950. The external thermistor on {J_TH} and the board NTC {TH_BOARD} (DNI) are in parallel: use ONE, NEVER BOTH. "
            "Both would allow charging well below freezing. Remove {R_TH_LINK} before fitting {TH_BOARD}. With neither, TS is "
            "open and the charger does not charge. Never fit a fixed 10k.")
    d.add("TH", "Device:Thermistor_NTC", "10k B3950 DNI", "R0603", {1: "TS", 2: "GND"}, tag="TH_BOARD", dnp=True,
          lcsc="C279936", mpn="Sunlord SDNT1608X103F3950FTF",
          note="Do not install. Fit only with the board stuck to the cell, after removing {R_TH_LINK}")
    d.r("TS", "TS_EXT", "0", tag="R_TH_LINK", note="Remove before fitting {TH_BOARD}")
    d.esd("TS_EXT", "D_TS")
    d.micro_lock("THERMISTOR", ["TS_EXT", "GND"], "J_TH", "C5197296", "Molex 505567-0271",
                 "Battery edge (edge 3)")

    # =====================================================================================
    d.sheet("power", "Soft power and 3.3 V")
    # =====================================================================================
    d.group("latch", "Soft-power latch",
            "Pulling PG_N low turns {Q_PWR} on. The trigger does it through {D_TRIG}, the firmware through {Q_HOLD}, and USB "
            "power through {JP_USB} and {D_USB}. {JP_USB} must be closed for the bootloader buttons. {D_USB} and "
            "{R_PGOOD} stop the pull-up {R_USB_PGOOD} from holding the board on. The gate timing ({R_SOFT}, {C_SOFT}) "
            "limits the turn-on current into {C_VSYS}, {C_VSYS2} and {C_VSYS3}. Simulated: docs/STATUS.md.")
    d.PFET("LATCH_GATE", "VSYS", "CHG_OUT", "DMP2035U", tag="Q_PWR", lcsc="C110499", mpn="Diodes DMP2035U-7")
    d.r("CHG_OUT", "PG_N", "10k", tag="R_OFF", note="Holds {Q_PWR} off. 10k, not 100k: the BAT54Cs leak when hot")
    d.r("PG_N", "LATCH_GATE", "100k", tag="R_SOFT", note="Soft start with {C_SOFT}")
    d.c("CHG_OUT", "LATCH_GATE", "470nF 25V", tag="C_SOFT", note="Soft start with {R_SOFT}, sized by simulating the inrush")
    d.c("VSYS", "GND", "100uF 6.3V", tag="C_VSYS", note="With {C_VSYS2} and {C_VSYS3}: about 135 uF in all at 4 V (DC bias)")
    d.add("D", "Diode:BAT54C", "BAT54C", "SOT23", {1: "PG_N", 2: "TRIG_SENSE", 3: "TRIG"}, tag="D_TRIG",
          lcsc="C37704", mpn="Nexperia BAT54C,215", note="README D1 and D2")
    d.r("CHG_OUT", "TRIG", "10k", tag="R_TRIG", note="10k, not 100k: {D_TRIG} leaks when hot")
    d.r("TRIG_SENSE", "+3V3", "10k", tag="R_TRIG_SENSE", note="README R5")
    d.add("JP", "Jumper:SolderJumper_2_Bridged", "USB WAKE", "SJ2", {1: "PG_N", 2: "USB_WAKE"}, tag="JP_USB",
          note="Closed as built; cut to disable USB wake. The bootloader buttons need it closed")
    d.add("D", "Diode:BAT54C", "BAT54C", "SOT23", {1: "USB_WAKE", 2: "USB_PGOOD", 3: "CHG_PGOOD"}, tag="D_USB",
          lcsc="C37704", mpn="Nexperia BAT54C,215", note="Replaces README D3 (part-selection.md 3.2)")
    d.r("CHG_OUT", "CHG_PGOOD", "10k", tag="R_PGOOD",
        note="Keeps {D_USB} reverse-biased when there is no USB power. 10k, not 100k: {D_USB} leaks when hot")
    d.r("USB_PGOOD", "+3V3", "10k", tag="R_USB_PGOOD")
    d.NFET("PWR_HOLD", "PG_N", "GND", "2N7002", tag="Q_HOLD", lcsc="C8545", mpn="JSCJ 2N7002", note="README Q2")
    d.r("PWR_HOLD", "GND", "100k", tag="R_HOLD", note="README R4: off at reset")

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
        note="Antenna past board edge 2")
    d.c("+3V3", "GND", "22uF 25V", tag="C_MCU_BULK")
    d.c("+3V3", "GND", "100nF 16V", tag="C_MCU_HF", note="At the 3V3 pin")

    d.group("buttons", "RESET and BOOT buttons",
            "Right-angle, on the USB edge. Plug in USB, hold BOOT and tap RESET. On battery, RESET turns the board off "
            "unless the trigger is held. 10k and 1 uF on EN, and a pull-up on BOOT, are from Espressif's checklist.")
    d.r("+3V3", "EN", "10k", tag="R_EN")
    d.c("EN", "GND", "1uF 25V", tag="C_EN", note="At the module's EN pin")
    d.add("SW", "Switch:SW_Push", "RESET", "SKRTLA", {1: "EN", 2: "GND"}, tag="SW_RESET", lcsc="C110293",
          mpn="Alps Alpine SKRTLAE010")
    d.r("+3V3", "BOOT", "10k", tag="R_BOOT")
    d.add("SW", "Switch:SW_Push", "BOOT", "SKRTLA", {1: "BOOT", 2: "GND"}, tag="SW_BOOT", lcsc="C110293",
          mpn="Alps Alpine SKRTLAE010")

    d.group("led", "Status LED", "STATUS_LED high lights it.")
    d.r("STATUS_LED", "LED_A", "1k")
    d.LED("LED_A", "GND", "red", tag="D_STATUS", lcsc="C2286", mpn="Hubei KENTO KT-0603R")

    d.group("uart", "UART0 test pads", "Boot log and recovery. USB is the normal way to program the board.")
    for net in ("TXD0", "RXD0", "GND"):
        d.add("TP", "Connector:TestPoint", net, "TPD1", {1: net}, tag=f"TP_{net}")

    d.group("mounting", "M2 mounting hole", "One 2.2 mm hole near the middle, not plated and not connected.")
    d.add("H", "Mechanical:MountingHole", "M2", "HOLE_M2", {}, tag="H_MID")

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
    d.group("switches", "Trigger and switch inputs",
            "One 2-pin connector per switch: pin 1 = signal, pin 2 = ground. Each switch closes its signal to ground. "
            "TRIG goes straight to the latch. MODE, AUX1 and AUX2 each have a 10k pull-up and a 1k / 100 nF filter. Every "
            "input has an ESD diode.")
    for name, label in (("TRIG", "TRIGGER"), ("MODE", "MODE"), ("AUX1", "AUX1"), ("AUX2", "AUX2")):
        raw = name if name == "TRIG" else f"{name}_IN"
        d.micro_lock(label, [raw, "GND"], f"J_{name}", "C5197296", "Molex 505567-0271",
                     "Switch edge (edge 4)")
        d.esd(raw, f"D_SW_{name}")
        if name != "TRIG":
            d.r(raw, "+3V3", "10k")
            d.r(raw, name, "1k")
            d.c(name, "GND", "100nF 16V")

    d.group("audio", "Speaker amplifier (MAX98357A)",
            "I2S class D, powered from VSYS. AMP_SD high plays the left channel, so firmware puts the mono sound there. "
            "{R_AMP_SD} protects SD_MODE, and its internal 100k keeps the amplifier off at reset. GAIN open: 9 dB. "
            "Keep the speaker wires twisted.")
    d.add("U", "parts:MAX98357AETE", "MAX98357AETE+T", "TQFN16",
          {1: "I2S_DOUT", 2: "NC", 3: "GND", 4: "AMP_SD_R", 5: "NC", 6: "NC", 7: "VSYS", 8: "VSYS", 9: "SPK_P",
           10: "SPK_N", 11: "GND", 12: "NC", 13: "NC", 14: "I2S_LRCLK", 15: "GND", 16: "I2S_BCLK", 17: "GND"},
          tag="U_AMP", lcsc="C910544", mpn="Analog Devices MAX98357AETE+T")
    d.c("VSYS", "GND", "10uF 10V")
    d.c("VSYS", "GND", "100nF 16V", note="At the VDD pins")
    d.r("AMP_SD", "AMP_SD_R", "2k", tag="R_AMP_SD")
    d.micro_lock("SPEAKER", ["SPK_P", "SPK_N"], "J_SPK", "C5197296", "Molex 505567-0271",
                 "Neither side is ground. Battery edge (edge 3)")

    # =====================================================================================
    d.sheet("leds", "LED power and outputs")
    # =====================================================================================
    d.group("led_power", "Switched LED power (VLED)",
            "One switch for all three LED outputs, fed straight from the battery. Firmware turns it off on low battery; "
            "{R_LED_EN} keeps it off when the MCU is off or in reset. {R_LED_ILIM} limits the total to 1.00 to 1.16 A. "
            "FAULT is low on a short. Keep it off on USB.")
    d.add("U", "parts:TPS2553DBV", "TPS2553DBVR", "SOT23-6",
          {1: "VBAT", 2: "GND", 3: "LED_EN", 4: "LED_FAULT", 5: "LED_ILIM", 6: "VLED"},
          tag="U_LEDSW", lcsc="C55266", mpn="TI TPS2553DBVR")
    d.c("VBAT", "GND", "10uF 10V", tag="C_LEDSW_IN", note="At the IN pin")
    d.r("LED_EN", "GND", "10k", tag="R_LED_EN")
    d.r("LED_ILIM", "GND", "24k", tag="R_LED_ILIM")
    d.r("LED_FAULT", "+3V3", "10k", tag="R_LED_FAULT")
    d.c("VLED", "GND", "100uF 6.3V", tag="C_VLED", note="Size to be confirmed with the inrush simulation")

    d.group("led_out", "LED outputs 1 to 3 (WS2812B-V6)",
            "Three identical outputs. Each buffer runs from VLED, so its data turns off with the LED power. Hold DATA low "
            "before turning VLED off. The 74AHCT1G125 symbol is used because its pins match; the part is the "
            "SN74LV1T125, which works at battery voltage.")
    for n in (1, 2, 3):
        d.add("U", "74xGxx:74AHCT1G125", "SN74LV1T125DBVR", "SOT23-5",
              {1: "GND", 2: f"LED_DATA{n}", 3: "GND", 4: f"LED{n}_Y", 5: "VLED"}, tag=f"U_LED{n}", lcsc="C473338",
              mpn="TI SN74LV1T125DBVR", note="Check that its input may be driven while it is unpowered")
        d.c("VLED", "GND", "100nF 16V", tag=f"C_LED{n}")
        d.r(f"LED{n}_Y", f"LED{n}_OUT", "330", tag=f"R_LED{n}", note="At the buffer")
        d.esd(f"LED{n}_OUT", f"D_LED{n}")
        d.micro_lock(f"LED{n}", ["VLED", f"LED{n}_OUT", "GND"], f"J_LED{n}", "C3015240", "Molex 505567-0371",
                     "Switch edge (edge 4)" if n == 3 else "Battery edge (edge 3)")

    # Added last so that no other reference number changes
    d.back_to("latch")
    d.c("VSYS", "GND", "100uF 6.3V", tag="C_VSYS2", note="See {C_VSYS}")
    d.c("VSYS", "GND", "100uF 6.3V", tag="C_VSYS3", note="See {C_VSYS}")
    d.back_to("led_out")
    for n in (1, 2, 3):
        d.r(f"LED_DATA{n}", "GND", "100k", tag=f"R_PD_LED{n}",
            note="Holds the buffer input low while the MCU is in reset. VLED can stay up: the LED switch does not discharge it")

    # {TAG} in a note becomes the reference on the drawing, so the notes stay right when parts are renumbered.
    refs = {p.tag: p.ref for p in d.parts}
    named = lambda s: re.sub(r"\{(\w+)\}", lambda m: refs[m[1]], s)          # noqa: E731
    for gid, (sheet, title, note) in d.groups.items():
        d.groups[gid] = (sheet, title, named(note))
    for p in d.parts:
        p.note = named(p.note)
    return d
