"""What tools/pack.py places and how it judges a placement. Edit this file, not the positions in board.yaml."""

# Blocks, drawn as seen from the part's own side with the IC at 0 degrees. The first part is the host. Each other part:
#   tag, rotation, its pad, the part it sits beside, that part's pad, which side of it (L R U D), extra shift along that side
# Its courtyard goes BLOCK_GAP from the other part's, with the two pads level with each other. Pad None: the part's origin.
BLOCK_GAP = 0.1
BLOCKS = {
    # C_BST_OUT1 stands between the IC and the inductor, across VOUT and GND, with the SW track between its pads: the hot loop
    # is then as small as it can be. C_BST_IN sits across VIN and GND, and the divider is at the FB pin.
    "boost": [("U_BOOST", 0),
              ("C_BST_OUT1", 270, None, "U_BOOST", 5, "R", 0.0), ("L_BOOST", 180, 2, "C_BST_OUT1", None, "R", 0.0),
              ("C_BST_IN", 0, 1, "U_BOOST", 3, "D", -0.3), ("R_FB_TOP", 180, 2, "U_BOOST", 1, "U", 0.0),
              ("R_FB_BOT", 90, 1, "U_BOOST", 1, "L", 0.1)],
    "charger": [("U_CHG", 0),
                ("C_CHG_IN", 0, 1, "U_CHG", 13, "U", 0.0), ("R_TMR", 90, 1, "U_CHG", 14, "U", -0.75),
                ("R_ISET", 90, 1, "U_CHG", 16, "U", -0.75)],
    "amp": [("U_AMP", 0), ("C_AMP", 0, 1, "U_AMP", 8, "D", -0.2), ("C_AMP_BULK", 0, 1, "C_AMP", 1, "D", 0.0),
            ("R_AMP_SD", 90, 2, "U_AMP", 4, "L", 0.0)],
    "ldo": [("U_LDO", 0), ("C_LDO_IN", 270, 1, "U_LDO", 1, "L", -0.15), ("C_LDO_OUT", 270, 1, "U_LDO", 5, "R", -0.15)],
    "imu": [("U_IMU", 0), ("C_IMU_VDDIO", 0, 1, "U_IMU", 5, "D", 0.0), ("C_IMU_VDD", 90, 1, "U_IMU", 8, "R", 0.0),
            ("R_SCL", 90, 1, "U_IMU", 13, "U", 0.0), ("R_SDA", 90, 1, "U_IMU", 14, "U", -0.6)],
    "shifter": [("U_LS", 0), ("C_LS_A", 0, 1, "U_LS", 1, "U", -0.05), ("C_LS_B", 180, 1, "U_LS", 8, "U", 0.05),
                ("R_DATA", 0, 1, "U_LS", 7, "R", 0.3), ("R_CLK", 0, 1, "U_LS", 6, "R", -0.3)],
}
CONNECTORS = ("J_BAT", "J_LED", "J_SPK", "J_TRIG", "J_MODE")
CONN_EDGE = 2.60                            # connector origin to the board edge: the solder tab pads are then 0.3 mm inside it
CONN_BOTTOM = 7.6                           # lowest courtyard edge of a connector above the USB edge: clear of the USB-C legs
ACCESS = 1.0                                # inboard of each connector, room to take the plug out: no tall parts
TALL = ("U_LDO", "Q_PWR", "D_TRIG", "D_USB", "Q_HOLD", "L_BOOST", "C_VSYS", "C_BST_OUT1", "C_BST_OUT2", "C_MCU_BULK", "U_AMP",
        "U_CHG", "U_IMU", "U_LS", "C_CHG_IN", "C_CHG_OUT", "C_CHG_BAT", "C_LDO_IN", "C_LDO_OUT", "C_AMP_BULK", "C_BST_IN")

# Where a part, or the block it is in, may go. Anything else: both sides.
BACK = ("B",)
FRONT = ("F",)
SIDES = {"U_AMP": BACK, "U_LS": BACK, "U_BOOST": BACK, "U_LDO": BACK, "U_IMU": BACK, "U_CHG": BACK,
         "D_SW_TRIG": BACK, "D_SW_MODE": BACK, "D_CLK": BACK, "D_DATA": BACK, "C_MCU_HF": BACK, "C_MCU_BULK": BACK,
         "C_EN": BACK, "D_STATUS": FRONT, "R_CC1": BACK, "Q_PWR": BACK,
         **dict.fromkeys(CONNECTORS, BACK)}
# Parts that must be on the same side as the first one
TOGETHER = [("U_CHG", "C_CHG_OUT", "C_CHG_BAT", "R_CHG_ILIM"), ("U_BOOST", "C_BST_OUT2"), ("R_STATUS", "D_STATUS"), ("Q_PWR", "C_VSYS", "C_SOFT")]

# Short links: weight, (tag, pad), (tag, pad). The cost is weight x the Manhattan distance between the pads.
LINKS = [
    (4, ("C_BST_OUT2", 1), ("C_BST_OUT1", 1)), (3, ("C_BST_OUT2", 2), ("C_BST_OUT1", 2)), (2, ("R_LED_EN", 1), ("U_BOOST", 2)),
    (16, ("C_CHG_OUT", 1), ("U_CHG", 10)), (14, ("C_CHG_BAT", 1), ("U_CHG", 3)), (3, ("R_CHG_ILIM", 1), ("U_CHG", 12)),
    (6, ("Q_PWR", 2), ("C_CHG_OUT", 1)), (5, ("F_BAT", 2), ("C_CHG_BAT", 1)), (6, ("F_BAT", 1), ("J_BAT", 1)),
    (3, ("C_VSYS", 1), ("Q_PWR", 3)), (2, ("C_SOFT", 2), ("Q_PWR", 1)), (2, ("C_SOFT", 1), ("Q_PWR", 2)),
    (2, ("R_EN1_TOP", 2), ("U_CHG", 6)), (2, ("R_EN1_BOT", 1), ("U_CHG", 6)),
    (5, ("U_AMP", 9), ("J_SPK", 1)), (5, ("U_AMP", 10), ("J_SPK", 2)), (2, ("C_BST_OUT2", 1), ("J_LED", 1)),
    # ESD protection at the connectors
    (6, ("D_CLK", 1), ("J_LED", 2)), (6, ("D_DATA", 1), ("J_LED", 3)), (3, ("R_CLK", 2), ("D_CLK", 1)), (3, ("R_DATA", 2), ("D_DATA", 1)),
    (6, ("D_SW_TRIG", 1), ("J_TRIG", 1)), (6, ("D_SW_MODE", 1), ("J_MODE", 1)), (2, ("C_MODE", 1), ("U_MCU", 33)),
    (3, ("R_CC1", 1), ("J_USB", "A5")), (3, ("R_CC2", 1), ("J_USB", "B5")),
    # module: decoupling and reset filter at pins 2 and 3, sense capacitor at its ADC pin
    (8, ("C_MCU_HF", 1), ("U_MCU", 2)), (6, ("C_MCU_BULK", 1), ("U_MCU", 2)), (5, ("C_EN", 1), ("U_MCU", 3)),
    (3, ("C_VS", 1), ("U_MCU", 17)), (2, ("R_VS_BOT", 1), ("R_VS_TOP", 2)), (1, ("TH_BOARD", 1), ("J_BAT", 3)),
    (2, ("R_TRIG", 2), ("J_TRIG", 1)), (2, ("R_HOLD", 1), ("Q_HOLD", 1)),
]
# Keep apart: weight, tag, distance between centres (either side of the board), tags
APART = [(6, "TH_BOARD", 7.0, ("U_CHG", "U_BOOST", "L_BOOST", "U_LDO", "Q_PWR")), (3, "U_IMU", 4.0, ("L_BOOST", "U_CHG")),
         (4, "U_AMP", 4.5, ("L_BOOST",))]
# Keep away from the antenna (and TH_BOARD from the module): shortest distance from the part's origin to the top edge
FROM_TOP = {"U_BOOST": 4.5, "L_BOOST": 5.0, "U_AMP": 3.0,
            "TH_BOARD": 20.5,                               # below the module, whose heat would hide a cold cell
            **dict.fromkeys(CONNECTORS, 5.5)}
NET_W = {"VSYS": 1.2, "CHG_OUT": 1.2, "VBAT": 1.5, "VBUS": 1.2, "VLED": 1.2, "BST_SW": 6.0, "BST_FB": 3.0, "USB_DP": 2.0,
         "USB_DM": 2.0, "ESD_DP": 2.0, "ESD_DM": 2.0, "MCU_DP": 2.0, "MCU_DM": 2.0, "VBAT_IN": 4.0, "SPK_P": 1.5, "SPK_N": 1.5}
PLANES = ("GND", "+3V3")

FLIP = 1.5                                  # mm of link added when a link's ends are on different sides: it needs vias
GAP = 0.05                                  # courtyard to courtyard, never less
SOFT_GAP, SOFT_W = 0.45, 3.0                # gaps smaller than this cost a little, so spare room is shared out
ALIGN, ALIGN_REACH = 1.6, 1.0               # reward for each pair of neighbours (this close) whose centres line up
# Opposite USB-C's shell, only ground vias are allowed (tools/route_kicad.py), so every other pad there has to be reached on its
# own layer. Half width of that area, its height above the USB edge, and the cost of each pad that is not ground
SHELL_X, SHELL_TOP, SHELL_PAD = 4.7, 5.6, 14.0
# Kept clear of parts on the front: x0, x1, then z0, z1 above the top of USB-C's pins. D+ and D- leave to the left here, above
# the other pins. CC1 is on that side of them, so it leaves behind the pins, and its resistor is on the back
# The second area is D-'s way from its resistor to the module's pin 13
LANE_HOST, LANES = "J_USB", ((-6.4, 1.2, 0.0, 2.0), (-8.8, -8.3, -0.7, 1.95))
# Pins that the USB pair closes in, so their vias are fixed: part, pad, and where the via is from the middle of the pad (x, z).
# USB-C's go above its pins, between them and the pair: never under its shell.
ESCAPES = (("J_USB", "A4", 0.0, 1.0), ("J_USB", "A5", 0.0, 1.0),
           # ground vias in the module's centre pad, in a line between its paste openings. Others are added where there is room
           *(("U_MCU", "41", 0.7, dz) for dz in (1.6, 0.95, 0.3, -0.35)))
# Fixed front tracks with no via: part, pad, and the points the track passes through, from the middle of the pad (x, z).
# U_ESD (ST USBLC6-2P6) joins pins 1 and 6, and 3 and 4, inside, so the USB pair passes through it (ST's Figure 18) and
# nothing crosses between its rows. GND and VBUS leave their middle pins into that 0.62 mm gap, GND down and VBUS up, at
# 45 degrees so that each clears the other and the pads. The router joins each end to its net: there is no room for a via
# there on the back (R_MODE_PU below, the battery marks and J_BAT above).
STUBS = (("U_ESD", "2", ((-0.505, 0.0), (-0.805, -0.30), (-0.805, -1.00))),
         ("U_ESD", "5", ((0.505, 0.0), (0.805, 0.30), (0.805, 0.95))))
# Kept clear of parts: side, x0, x1, z0, z1. The battery polarity text, below the battery connector
KEEP = (("B", -9.9, -5.1, -8.75, -7.5),)
EDGE = 0.15                                 # courtyard to board edge: a 0402 pad is then at least 0.3 mm from it
CORNER = 0.65                               # square kept clear at each corner, for the 1 mm radius
GRID = 0.05
HOLE_OK = ("U_MCU", "J_USB")                # ground thermal vias may come out under these parts' bodies, but not their pads
