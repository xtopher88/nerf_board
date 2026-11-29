"""Blaster FX board: how each schematic block is drawn.

A script says what is wired to what. Parts are found by the nets they join, or by tag, and positions are relative to
pins already placed, in units U (2.54 mm). Supply paths run left to right, loads hang down to ground and pull-ups go up
to their rail. Every signal that stays inside a block is wired. A label is used only where a signal leaves its block, or
to name a net that is already complete.
"""
from kicad_builder.sch_blocks import Trunk, chip, divider, drop
from kicad_builder.schematic import U, mv

SHEETS = {"charge": ["usb", "charger", "battery", "thermistor", "flags"],
          "power": ["latch", "ldo", "flags"],
          "mcu": ["mcu", "buttons", "imu", "led", "uart", "mounting"],
          "io": ["switches", "audio"],
          "leds": ["led_power", "led_out"]}


def at(p, dx, dy):
    """The point dx units right of and dy units below p."""
    return mv(mv(p, "R", dx), "D", dy)


# ---------------------------------------------------------------------------------------
# power
# ---------------------------------------------------------------------------------------
def usb(c):
    """Connector, CC pull-downs, ESD array and series resistors. The array's two pins per line are joined by a wire
    over the top (D-) and under the bottom (D+) of its body."""
    j = c.ic("J_USB")
    c.rail("VBUS", c.w(j.p("A4"), mv(j.p("A4"), "R", 2)))

    k = c.w(j.p("A5"), mv(j.p("A5"), "R", 6))                     # CC1 steps up, clear of CC2
    k = c.w(k, mv(k, "U", 3))
    c.anon("CC1", k, "U", 1, "R")
    e = c.two("CC1", "GND", c.w(k, mv(k, "R", 6)), "R")
    c.gnd(c.w(e, mv(e, "R", 1)))
    k = c.w(j.p("B5"), mv(j.p("B5"), "R", 8))
    c.anon("CC2", k, "U", 1, "R")
    e = c.two("CC2", "GND", c.w(k, mv(k, "R", 4)), "R")
    c.gnd(c.w(e, mv(e, "R", 1)))

    dm, dp = mv(j.p("B7"), "R", 1), mv(j.p("A6"), "R", 1)         # both plug orientations joined
    c.w(j.p("A7"), mv(j.p("A7"), "R", 1), dm, j.p("B7"))
    c.w(j.p("B6"), mv(j.p("B6"), "R", 1), dp, j.p("A6"))
    esd = c.ic("U_ESD", at=mv(dm, "R", 25), anchor=1, face={1: "L"}, f="TA")
    c.w(dm, esd.p(1))
    c.w(dp, esd.p(3))
    c.anon("USB_DM", mv(dm, "R", 5), "U", 1, "R")
    c.anon("USB_DP", mv(dp, "R", 5), "D", 1, "R")
    for near, far, net, out, d in ((1, 6, "USB_DM", "MCU_DM", "U"), (3, 4, "USB_DP", "MCU_DP", "D")):
        a, b = mv(esd.p(near), "L", 4), mv(esd.p(far), "R", 6)
        top = mv(a, d, 7)
        c.w(a, top, (b[0], top[1]), b, esd.p(far))
        tap = mv(b, d, 3)
        e = c.two(net, out, c.w(tap, mv(tap, "R", 2)), "R")
        c.lab(out, c.w(e, mv(e, "R", 1)), "R")


def battery(c):
    """Connector, fuse, VBAT rail, then the sense divider with its filter capacitor."""
    j = c.ic("J_BAT", face={1: "R"})
    c.gnd(c.w(j.p(2), mv(j.p(2), "R", 2)))
    t = Trunk(c, j.p(1)).go(6)
    t.tag("VBAT_IN", anon=True)
    t.go(8).ser("VBAT_IN", "VBAT")
    t.rail("VBAT")
    t.go(2)
    divider(c, t.node(), "VBAT", "VBAT_SENSE")


def charger(c):
    """VBUS in from the left with its capacitor and the EN1 divider, the program resistors hanging on the left, and the
    CHG_OUT and VBAT rails with their capacitors on the right."""
    u = c.ic("U_CHG")

    # Left: EN1 divider furthest out, hung from the VBUS path that runs over the IC to IN.
    en = c.w(u.p(6), mv(u.p(6), "L", 23))
    c.anon("CHG_EN1", mv(en, "R", 2), "D", 1, "R")
    drop(c, en, "CHG_EN1", "GND")
    top = c.two("CHG_EN1", "VBUS", c.w(en, mv(en, "U", 1)), "U")
    y = mv(u.p(13), "U", 3)[1]
    start = (en[0] - 8 * U, y)
    c.rail("VBUS", start)
    c.w(start, (en[0], y), (u.p(13)[0], y), u.p(13))
    c.w(top, (top[0], y))
    drop(c, start, "VBUS", "GND")                                 # C_CHG_IN

    k = c.w(u.p(14), mv(u.p(14), "L", 10))                        # R_TMR, its text above so it clears the EN1 wire
    c.anon("CHG_TMR", mv(u.p(14), "L", 4), "U", 1, "L")
    e = c.two("CHG_TMR", "GND", k, "L", f="T")
    c.pw("GND", c.w(e, mv(e, "L", 1)), "L")
    for pin, net, n in ((16, "CHG_ISET", 4), (12, "CHG_ILIM", 13)):
        k = c.w(u.p(pin), mv(u.p(pin), "L", n))
        c.anon(net, k, "L", 1)
        drop(c, k, net, "GND")

    # Right: the rails run above the status signals.
    k = mv(u.p(10), "R", 2)
    t = Trunk(c, c.w(u.p(10), k, mv(k, "U", 4))).go(4)
    t.drop("CHG_OUT", "GND")
    t.rail("CHG_OUT")
    t = Trunk(c, u.p(2)).go(18)
    t.drop("VBAT", "GND")
    t.rail("VBAT")

    n = c.w(u.p(9), mv(u.p(9), "R", 3))                           # CHG_STAT and its pull-up
    c.lab("CHG_STAT", c.w(n, mv(n, "D", 3), at(n, 1, 3)), "R")
    e = c.two("CHG_STAT", "+3V3", c.w(n, mv(n, "R", 6)), "R", f="B")
    c.rail("+3V3", c.w(e, mv(e, "R", 2)))


def thermistor(c):
    """TS, the board NTC (DNI), the 0 ohm link, the ESD diode and the connector, left to right."""
    t = Trunk(c, c.lab("TS", (0.0, 0.0), "L")).go(2)
    t.drop("TS", "GND")                                           # TH_BOARD
    t.go(1).ser("TS", "TS_EXT")                                   # R_TH_LINK
    t.go(1).tag("TS_EXT", anon=True)
    t.go(6)
    t.drop("TS_EXT", "GND")                                       # D_TS
    j = c.ic("J_TH", at=t.node(), anchor=1, face={1: "L"})
    c.gnd(c.w(j.p(2), mv(j.p(2), "L", 1)))


def latch(c):
    """CHG_OUT through Q_PWR to VSYS along the top. Below it, the PG_N line, and under that the three things that can
    pull it low: the trigger (left), USB power (middle) and the firmware (right)."""
    o = (0.0, 0.0)
    pg = at(o, 4, 6)                                              # PG_N under R_OFF
    gate = at(o, 15, 6)                                           # LATCH_GATE under C_SOFT

    c.rail("CHG_OUT", o)
    q = c.ic("Q_PWR", at=at(o, 22, 0), anchor=2, face={2: "L", 3: "R", 1: "D"})
    c.w(o, q.p(2))
    c.w(drop(c, at(o, 4, 0), "CHG_OUT", "PG_N"), pg)
    c.w(drop(c, at(o, 15, 0), "CHG_OUT", "LATCH_GATE"), gate)
    e = c.two("PG_N", "LATCH_GATE", c.w(pg, mv(pg, "R", 4)), "R")
    c.w(e, gate, (q.p(1)[0], gate[1]), q.p(1))
    c.anon("LATCH_GATE", gate, "D", 1, "R")
    t = Trunk(c, q.p(3)).go(4)
    t.drop("VSYS", "GND")                                         # C_VSYS, C_VSYS2, C_VSYS3
    t.go(5).drop("VSYS", "GND")
    t.go(5).drop("VSYS", "GND")
    t.rail("VSYS")

    bus = c.w(pg, mv(pg, "D", 5))
    c.anon("PG_N", mv(pg, "D", 2), "L", 1)

    # Trigger: D_TRIG pulls PG_N and TRIG_SENSE low together.
    d1 = c.ic("D_TRIG", at=mv(bus, "L", 8), anchor=1, face={1: "R", 3: "D"})
    c.w(bus, d1.p(1))
    s = c.w(d1.p(2), mv(d1.p(2), "L", 3))
    drop(c, s, "TRIG_SENSE", "+3V3", "U")
    c.lab("TRIG_SENSE", c.w(s, mv(s, "L", 1)), "L")
    k = c.w(d1.p(3), mv(d1.p(3), "D", 3))
    c.lab("TRIG", c.w(k, mv(k, "L", 2)), "L")
    e = c.two("TRIG", "CHG_OUT", c.w(k, mv(k, "R", 1)), "R")
    c.rail("CHG_OUT", c.w(e, mv(e, "R", 2)))

    # USB power: JP1, then D_USB pulls PG_N and USB_PGOOD low together.
    w = c.two("PG_N", "USB_WAKE", c.w(bus, mv(bus, "D", 1)), "D")
    w = c.w(w, mv(w, "D", 5))                                     # room for +3V3 under the PG_N line
    c.anon("USB_WAKE", w, "L", 1)
    d2 = c.ic("D_USB", at=mv(w, "R", 3), anchor=1, face={1: "L", 3: "D"})
    c.w(w, d2.p(1))
    s = c.w(d2.p(2), mv(d2.p(2), "R", 3))
    drop(c, s, "USB_PGOOD", "+3V3", "U")
    c.lab("USB_PGOOD", c.w(s, mv(s, "R", 1)), "R")
    k = c.w(d2.p(3), mv(d2.p(3), "D", 4))
    c.lab("CHG_PGOOD", c.w(k, mv(k, "L", 2)), "L")
    e = c.two("CHG_PGOOD", "CHG_OUT", c.w(k, mv(k, "R", 3)), "R")
    c.rail("CHG_OUT", c.w(e, mv(e, "R", 2)))

    # Firmware: PWR_HOLD turns on Q_HOLD.
    dp = mv(bus, "R", 32)
    c.w(bus, dp)
    h = c.ic("Q_HOLD", at=c.w(dp, mv(dp, "D", 1)), anchor=3, face={1: "L", 3: "U"})
    c.gnd(h.p(2))
    g = c.w(h.p(1), mv(h.p(1), "L", 4))
    drop(c, g, "PWR_HOLD", "GND")
    c.lab("PWR_HOLD", c.w(g, mv(g, "L", 1)), "L")


def ldo(c):
    """VSYS, input capacitor, regulator with EN tied to IN, output capacitor, +3V3."""
    c.rail("VSYS", (0.0, 0.0))
    t = Trunk(c, (0.0, 0.0)).go(2)
    t.drop("VSYS", "GND")
    t.go(4)
    u = c.ic("U_LDO", at=t.node(), anchor=1, face={1: "L"})
    k = mv(u.p(3), "L", 2)
    c.w(u.p(3), k, (k[0], t.p[1]))
    s = Trunk(c, u.p(5)).go(3)
    s.drop("+3V3", "GND")
    s.rail("+3V3")


def flags(c):
    def one(part):
        def draw(c):
            u = c.ic(part, face={"1": "D"})
            c.lab(part.pins["1"], c.w(u.p(1), mv(u.p(1), "D", 1)), "R")
        return draw
    c.grid([[one(p) for p in c.parts]], gx=1)


# ---------------------------------------------------------------------------------------
# MCU
# ---------------------------------------------------------------------------------------
def mcu(c):
    """The module, a label on each pin that leaves the block, and its capacitors wired to the 3V3 pin above it."""
    u = c.ic("U_MCU", f="BR")
    n = c.w(u.p(2), mv(u.p(2), "U", 8))
    c.rail("+3V3", n)
    t = Trunk(c, n).go(4)
    t.drop("+3V3", "GND")
    t.drop("+3V3", "GND")


def buttons(c):
    """Each button: pull-up to +3V3, the node, then whatever hangs from it to ground."""
    def one(net):
        def draw(c):
            c.rail("+3V3", (0.0, 0.0))
            divider(c, (0.0, 0.0), "+3V3", net)
        return draw
    c.grid([[one("EN"), one("BOOT")]], gx=6)


def led(c):
    t = Trunk(c, c.lab("STATUS_LED", (0.0, 0.0), "L")).ser("STATUS_LED", "LED_A")
    t.tag("LED_A", anon=True)
    t.go(3).ser("LED_A", "GND")
    c.gnd(t.go(1).node())


def uart(c):
    def pad(tag):
        def draw(c):
            part = c.part(tag)
            u = c.ic(part, face={"1": "D"})
            p = c.w(u.p(1), mv(u.p(1), "D", 1))
            if part.pins["1"] == "GND":
                c.gnd(p, lead=0)
            else:
                c.lab(part.pins["1"], p, "R")
        return draw
    c.grid([[pad(t) for t in ("TP_TXD0", "TP_RXD0", "TP_GND")]], gx=4)


def mounting(c):
    c.grid([[chip("H_USB"), chip("H_TOP")]], gx=4)


def imu(c):
    """The IMU with its I2C pull-ups wired to the bus, and its capacitors wired to the supply pins above it."""
    u = c.ic("U_IMU", f="TA")
    n = c.w(u.p(5), mv(u.p(5), "U", 7))
    c.w(u.p(8), (u.p(8)[0], n[1]))
    c.rail("+3V3", n)
    t = Trunk(c, n).go(6)
    t.drop("+3V3", "GND")
    t.drop("+3V3", "GND")
    for pin, net, x in ((14, "I2C_SDA", 8), (13, "I2C_SCL", 18)):
        k = c.w(u.p(pin), mv(u.p(pin), "L", x))
        drop(c, k, net, "+3V3", "U")
        c.lab(net, c.w(k, mv(k, "L", 1)), "L")


# ---------------------------------------------------------------------------------------
# inputs and outputs
# ---------------------------------------------------------------------------------------
def switches(c):
    """One row per switch, drawn alike: connector with its own ground, ESD diode, then the pull-up and filter. The
    trigger has no filter: it goes straight to the latch."""
    def one(name):
        raw = name if name == "TRIG" else f"{name}_IN"

        def draw(c):
            j = c.ic(f"J_{name}", face={1: "R"})
            c.gnd(c.w(j.p(2), mv(j.p(2), "R", 2)))
            t = Trunk(c, j.p(1)).go(5)
            if raw != name:
                t.tag(raw, "U", anon=True)
            t.go(5)
            t.drop(raw, "GND")                                    # ESD diode
            if raw != name:
                t.drop(raw, "+3V3", "U")                          # pull-up
                t.ser(raw, name)
                t.go(1)
                t.drop(name, "GND")
            t.lab(name)
        return draw
    c.grid([[one(n)] for n in ("TRIG", "MODE", "AUX1", "AUX2")], gy=2)


def audio(c):
    """VSYS and its capacitors above the amplifier, I2S in on the left, the speaker wired on the right."""
    u = c.ic("U_AMP")
    n = c.w(u.p(7), mv(u.p(7), "U", 6))
    start = mv(n, "L", 14)
    c.rail("VSYS", start)
    t = Trunk(c, start)
    t.drop("VSYS", "GND")
    t.drop("VSYS", "GND")
    c.w(t.p, n)

    k = c.w(u.p(4), mv(u.p(4), "L", 4))
    c.anon("AMP_SD_R", mv(u.p(4), "L", 2), "D", 3, "L")
    e = c.two("AMP_SD_R", "AMP_SD", c.w(k, mv(k, "L", 4)), "L")
    c.lab("AMP_SD", c.w(e, mv(e, "L", 1)), "L")

    j = c.ic("J_SPK", at=mv(u.p(9), "R", 12), anchor=1, face={1: "L"})
    c.w(u.p(9), j.p(1))
    c.w(u.p(10), j.p(2))
    c.anon("SPK_P", mv(u.p(9), "R", 3), "U", 1, "R")
    c.anon("SPK_N", mv(u.p(10), "R", 3), "D", 1, "R")


def led_power(c):
    """VBAT and its capacitor, the switch with its enable and limit resistors, then VLED and its capacitor."""
    u = c.ic("U_LEDSW")
    start = mv(u.p(1), "L", 22)
    c.rail("VBAT", start)
    t = Trunk(c, start)
    t.drop("VBAT", "GND")
    c.w(t.p, u.p(1))

    k = c.w(u.p(5), mv(u.p(5), "L", 3))                           # current limit
    c.anon("LED_ILIM", k, "L", 1)
    drop(c, k, "LED_ILIM", "GND")
    k = c.w(u.p(3), mv(u.p(3), "L", 12))                          # enable and its pull-down
    drop(c, k, "LED_EN", "GND")
    c.lab("LED_EN", c.w(k, mv(k, "L", 1)), "L")

    k = mv(u.p(6), "R", 1)                                        # VLED runs above the fault signal
    t = Trunk(c, c.w(u.p(6), k, mv(k, "U", 5))).go(16)
    t.drop("VLED", "GND")
    t.rail("VLED")
    n = c.w(u.p(4), mv(u.p(4), "R", 3))
    c.lab("LED_FAULT", c.w(n, mv(n, "D", 3), at(n, 1, 3)), "R")
    e = c.two("LED_FAULT", "+3V3", c.w(n, mv(n, "R", 3)), "R", f="B")
    c.rail("+3V3", c.w(e, mv(e, "R", 2)))


def led_out(c):
    """Three identical channels: buffer, series resistor, ESD diode, connector."""
    def channel(n):
        def draw(c):
            y, out = f"LED{n}_Y", f"LED{n}_OUT"
            u = c.ic(f"U_LED{n}", f="BR")
            k = c.w(u.p(2), mv(u.p(2), "L", 4))                   # input and its pull-down
            drop(c, k, f"LED_DATA{n}", "GND")
            c.lab(f"LED_DATA{n}", c.w(k, mv(k, "L", 1)), "L")
            oe = c.w(u.p(1), mv(u.p(1), "U", 1))                  # output always enabled
            c.gnd(c.w(oe, mv(oe, "R", 3)))
            v = c.w(u.p(5), mv(u.p(5), "U", 4))
            c.rail("VLED", v)
            drop(c, c.w(v, mv(v, "L", 7)), "VLED", "GND")         # C_LEDn
            t = Trunk(c, u.p(4)).go(2)
            t.tag(y, "U", anon=True)
            t.go(6).ser(y, out)
            t.go(1).tag(out, anon=True)
            t.go(7)
            t.drop(out, "GND")                                    # D_LEDn
            t.go(3)
            j = c.ic(f"J_LED{n}", at=t.node(), anchor=2, face={2: "L"})
            c.rail("VLED", c.w(j.p(1), mv(j.p(1), "L", 2)))
            c.gnd(c.w(j.p(3), mv(j.p(3), "L", 1)))
        return draw
    c.grid([[channel(1)], [channel(2)], [channel(3)]], gy=3)


BLOCKS = {"usb": usb, "battery": battery, "charger": charger, "thermistor": thermistor, "latch": latch, "ldo": ldo,
          "flags": flags, "mcu": mcu, "buttons": buttons, "led": led, "uart": uart, "imu": imu, "mounting": mounting,
          "switches": switches, "audio": audio, "led_power": led_power, "led_out": led_out}
