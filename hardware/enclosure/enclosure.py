"""Parametric press-fit skeleton enclosure for the ESP32-S31 bench setup (CadQuery).

Parts (print in PLA, no supports):
  - base.stl   frame that holds the ESP32-S31-Function-CoreBoard-1 on four press-fit pins
  - deck.stl   top plate: WeAct 2.8" TFT (portrait), 0.91" SSD1306 OLED and a 40 mm speaker
               on the same face, plus holes over the RGB LED and the microphone.
               Print it upside down (display face on the bed).
  - post.stl   column with a pin on each end (print POST_COUNT of them, standing up)
  - enclosure_assembly.step  everything assembled, with placeholder boxes for the hardware

Coordinates: X/Y in the board top view (origin = CoreBoard bottom-left corner as in the
Espressif dimension DXF, USB-C edge at Y=0, J2 header edge at Y=55), Z up from the bed.

Sources:
  - CoreBoard 65 x 55 mm, M3 holes 3.5 mm from each edge, antenna overhang 6 mm on the left:
    Espressif esp32-s31-function-coreboard-1-dimensions.dxf (dimension entities).
  - LED / microphone / connector positions: estimated from the annotated board photo (+-2 mm).
  - WeAct 2.8" TFT: WeAct-2.8InchLCDModule_V10 3D.step (PCB 51 x 83.2 x 1.69, glass 50 x 69.2 x 3.8,
    holes 3 mm from the edges, P1 header 10.2 mm deep behind the PCB).
  - OLED 0.91": PCB 36 x 12.5 mm (user); window position typical, check OLED_WIN*.

Usage: python enclosure.py [out_dir]   (needs `pip install cadquery`)
"""

import sys
from pathlib import Path

import cadquery as cq

# ---------------------------------------------------------------- print tolerances (PLA, Ender 3 V3)
PRESS = 0.15          # radial interference for press-fit pins into printed sockets
CLEAR = 0.3           # clearance for pockets around purchased parts

# ---------------------------------------------------------------- CoreBoard
BOARD_W, BOARD_H, BOARD_T = 65.0, 55.0, 1.6
BOARD_HOLES = [(3.5, 3.5), (61.5, 3.5), (3.5, 51.5), (61.5, 51.5)]
BOARD_HOLE_D = 3.2            # M3 mounting holes (user); pin is BOARD_HOLE_D - 0.3
LED_XY = (1.7, 34.7)          # WS2812 (photo estimate)
MIC_XY = (14.3, 36.8)         # MEMS microphone (photo estimate)
ANTENNA_Y = (9.2, 31.0)       # module antenna overhang on the left edge (X -6..0)

# ---------------------------------------------------------------- base
BASE_T = 3.0                  # frame bar thickness
BAR_W = 7.0                   # frame bar width
STANDOFF_H = 5.0              # board bottom sits at BASE_T + STANDOFF_H
STANDOFF_D = 7.0

# ---------------------------------------------------------------- deck (top plate)
DECK_UNDER_Z = 46.0           # underside height: clears J2 dupont plugs (~32 mm) + wire bends
DECK_T = 2.5
RIB_H = 4.0                   # stiffening rib below the deck edge
X0, X1 = -4.0, 120.0          # deck outline
Y0, Y1 = -26.0, 82.0

# TFT (portrait, P1 header towards +Y like the current UI orientation)
TFT_W, TFT_H, TFT_PCB_T = 51.0, 83.2, 1.69
TFT_GLASS_W, TFT_GLASS_H, TFT_GLASS_T = 50.0, 69.2, 3.8
TFT_GLASS_OFF = (0.5, 7.0)    # glass corner offset on the PCB
TFT_HOLES = [(3.0, 3.0), (48.0, 3.0), (3.0, 80.2), (48.0, 80.2)]
TFT_POS = (18.0, BOARD_H / 2 - TFT_H / 2)   # PCB bottom-left in deck XY; X=18 keeps LED/mic clear
TFT_WIN_MARGIN = 1.5          # window = glass minus this per side

# OLED 0.91" (PCB 36 x 12.5 mm measured by the user; thickness still typical)
OLED_W, OLED_H, OLED_T = 36.0, 12.5, 2.8     # PCB + glass stack
OLED_WIN = (26.0, 8.0)        # visible window
OLED_WIN_OFF = -3.0           # window centre offset along X (away from the pin header)
OLED_CENTER = (95.0, 62.0)

# Speaker 40 mm (2 W 4 ohm)
SPK_D = 40.0
SPK_RING_H = 7.0           # speaker rim + clearance (user)
SPK_CENTER = (95.0, 24.0)
GRILLE_HOLE_D = 2.6
GRILLE_PITCH = 4.2
GRILLE_R = 16.5

# Posts (columns)
POST_SIZE = 7.0
POST_PIN_D = 4.0
POST_PIN_L = 4.0
POSTS = [(1.5, -20.5), (71.0, -20.5), (114.5, -20.5), (1.5, 76.5), (71.0, 76.5), (114.5, 76.5)]
POST_COUNT = len(POSTS)
POST_L = DECK_UNDER_Z - BASE_T - 2.0      # base bosses are 2 mm taller than the frame

LED_HOLE_D = 7.0
MIC_HOLE_D = 6.0


def _pin(d: float, length: float) -> cq.Workplane:
    """Cylinder pin with a 0.4 mm lead-in chamfer at the free end."""
    return cq.Workplane("XY").circle(d / 2).extrude(length).faces(">Z").chamfer(0.4)


def make_base() -> cq.Workplane:
    """Frame with board standoffs, post sockets and an antenna keep-out on the left."""
    base = cq.Workplane("XY")
    bars = [
        # perimeter (left bar split around the antenna keep-out)
        ((X0, Y0), (X1, Y0 + BAR_W)), ((X0, Y1 - BAR_W), (X1, Y1)),
        ((X1 - BAR_W, Y0), (X1, Y1)),
        ((X0, Y0), (X0 + BAR_W, ANTENNA_Y[0] - 6.0)), ((X0, ANTENNA_Y[1] + 6.0), (X0 + BAR_W, Y1)),
        # rails under the board holes and a middle rail under the post line
        ((BOARD_HOLES[0][0] - BAR_W / 2, Y0), (BOARD_HOLES[0][0] + BAR_W / 2, Y1)),
        ((BOARD_HOLES[1][0] - BAR_W / 2, Y0), (BOARD_HOLES[1][0] + BAR_W / 2, Y1)),
        ((POSTS[1][0] - BAR_W / 2, Y0), (POSTS[1][0] + BAR_W / 2, Y1)),
    ]
    for (ax, ay), (bx, by) in bars:
        base = base.union(cq.Workplane("XY").box(bx - ax, by - ay, BASE_T, centered=False)
                          .translate((ax, ay, 0)))
    for x, y in BOARD_HOLES:
        so = (cq.Workplane("XY").circle(STANDOFF_D / 2).extrude(STANDOFF_H)
              .translate((x, y, BASE_T)))
        pin = _pin(BOARD_HOLE_D - 0.3, BOARD_T + 0.8).translate((x, y, BASE_T + STANDOFF_H))
        base = base.union(so).union(pin)
    for x, y in POSTS:
        boss = cq.Workplane("XY").circle(5.5).extrude(BASE_T + 2.0).translate((x, y, 0))
        sock = (cq.Workplane("XY").circle(POST_PIN_D / 2 - PRESS).extrude(POST_PIN_L + 0.5)
                .translate((x, y, BASE_T + 2.0 - POST_PIN_L - 0.5)))
        base = base.union(boss).cut(sock)
    return base


def make_post() -> cq.Workplane:
    """Square column with a press-fit pin on both ends (printed standing up)."""
    body = cq.Workplane("XY").rect(POST_SIZE, POST_SIZE).extrude(POST_L).edges("|Z").fillet(1.0)
    top = _pin(POST_PIN_D, POST_PIN_L).translate((0, 0, POST_L))
    bot = _pin(POST_PIN_D, POST_PIN_L).mirror("XY")
    return body.union(top).union(bot)


def _grille() -> cq.Workplane:
    """Hex pattern of holes inside a circle of radius GRILLE_R around the origin."""
    pts = []
    row = 0
    y = -GRILLE_R
    while y <= GRILLE_R:
        x = -GRILLE_R + (GRILLE_PITCH / 2 if row % 2 else 0.0)
        while x <= GRILLE_R:
            if (x * x + y * y) ** 0.5 + GRILLE_HOLE_D / 2 <= GRILLE_R:
                pts.append((x, y))
            x += GRILLE_PITCH
        y += GRILLE_PITCH * 0.866
        row += 1
    return cq.Workplane("XY").pushPoints(pts).circle(GRILLE_HOLE_D / 2).extrude(DECK_T * 3)


def make_deck() -> cq.Workplane:
    """Top plate in assembly position (underside at DECK_UNDER_Z)."""
    z = DECK_UNDER_Z
    deck = (cq.Workplane("XY").box(X1 - X0, Y1 - Y0, DECK_T, centered=False)
            .edges("|Z").fillet(3.0).translate((X0, Y0, z)))
    # stiffening rib around the edge
    rib = (cq.Workplane("XY").rect(X1 - X0, Y1 - Y0).rect(X1 - X0 - 5.0, Y1 - Y0 - 5.0)
           .extrude(RIB_H).translate(((X0 + X1) / 2, (Y0 + Y1) / 2, z - RIB_H)))
    deck = deck.union(rib)

    # TFT: window over the glass + standoffs with pins into the PCB holes
    tx, ty = TFT_POS
    gx, gy = tx + TFT_GLASS_OFF[0], ty + TFT_GLASS_OFF[1]
    win = (cq.Workplane("XY")
           .box(TFT_GLASS_W - 2 * TFT_WIN_MARGIN, TFT_GLASS_H - 2 * TFT_WIN_MARGIN, DECK_T * 3)
           .translate((gx + TFT_GLASS_W / 2, gy + TFT_GLASS_H / 2, z)))
    deck = deck.cut(win)
    so_h = TFT_GLASS_T + 0.3
    for hx, hy in TFT_HOLES:
        so = cq.Workplane("XY").circle(3.0).extrude(so_h).translate((tx + hx, ty + hy, z - so_h))
        pin = _pin(3.2 - 0.3, TFT_PCB_T + 0.8).mirror("XY").translate((tx + hx, ty + hy, z - so_h))
        deck = deck.union(so).union(pin)

    # OLED pocket with retaining lips
    ox, oy = OLED_CENTER
    pw, ph = OLED_W + 2 * CLEAR, OLED_H + 2 * CLEAR
    wall = (cq.Workplane("XY").rect(pw + 3.2, ph + 3.2).rect(pw, ph)
            .extrude(OLED_T + 1.2).translate((ox, oy, z - OLED_T - 1.2)))
    lips = (cq.Workplane("XY").rect(pw, ph).rect(pw - 1.2, ph - 1.2).extrude(0.8)
            .translate((ox, oy, z - OLED_T - 1.2)))
    owin = cq.Workplane("XY").box(OLED_WIN[0], OLED_WIN[1], DECK_T * 3).translate((ox + OLED_WIN_OFF, oy, z))
    deck = deck.union(wall).union(lips).cut(owin)

    # Speaker: friction ring with three crush ribs + grille
    sx, sy = SPK_CENTER
    ring = (cq.Workplane("XY").circle(SPK_D / 2 + CLEAR + 2.0).circle(SPK_D / 2 + CLEAR)
            .extrude(SPK_RING_H).translate((sx, sy, z - SPK_RING_H)))
    deck = deck.union(ring)
    for ang in (0, 120, 240):
        rib_c = (cq.Workplane("XY").circle(0.6).extrude(SPK_RING_H)
                 .translate((SPK_D / 2 + CLEAR, 0, z - SPK_RING_H)).rotate((0, 0, 0), (0, 0, 1), ang)
                 .translate((sx, sy, 0)))
        deck = deck.union(rib_c)
    deck = deck.cut(_grille().translate((sx, sy, z - DECK_T)))

    # LED and microphone holes, post sockets
    for (x, y), d in ((LED_XY, LED_HOLE_D), (MIC_XY, MIC_HOLE_D)):
        deck = deck.cut(cq.Workplane("XY").circle(d / 2).extrude(DECK_T * 3).translate((x, y, z - DECK_T)))
    for x, y in POSTS:
        boss = cq.Workplane("XY").circle(5.5).extrude(POST_PIN_L + 0.5).translate((x, y, z - POST_PIN_L - 0.5))
        sock = cq.Workplane("XY").circle(POST_PIN_D / 2 - PRESS).extrude(POST_PIN_L + 0.5).translate(
            (x, y, z - POST_PIN_L - 0.5))
        deck = deck.union(boss).cut(sock)
    return deck


def make_dummies() -> cq.Assembly:
    """Placeholder boxes for the hardware (assembly preview only)."""
    a = cq.Assembly()
    zb = BASE_T + STANDOFF_H
    a.add(cq.Workplane("XY").box(BOARD_W, BOARD_H, BOARD_T, centered=False).translate((0, 0, zb)),
          name="coreboard", color=cq.Color(0.1, 0.1, 0.1))
    a.add(cq.Workplane("XY").box(6, ANTENNA_Y[1] - ANTENNA_Y[0], 3.5, centered=False)
          .translate((-6, ANTENNA_Y[0], zb + BOARD_T)), name="antenna", color=cq.Color(0.6, 0.6, 0.6))
    a.add(cq.Workplane("XY").box(18.4, 18.8, 13.5, centered=False).translate((54, 19.6, zb + BOARD_T)),
          name="rj45", color=cq.Color(0.75, 0.75, 0.75))
    a.add(cq.Workplane("XY").box(48.3, 5.1, 22.0, centered=False).translate((8.4 - 1.3, 49.5, zb + BOARD_T)),
          name="j2_dupont", color=cq.Color(0.2, 0.2, 0.2))
    tz = DECK_UNDER_Z - TFT_GLASS_T - 0.3 - TFT_PCB_T
    tx, ty = TFT_POS
    a.add(cq.Workplane("XY").box(TFT_W, TFT_H, TFT_PCB_T, centered=False).translate((tx, ty, tz)),
          name="tft_pcb", color=cq.Color(0.05, 0.05, 0.3))
    a.add(cq.Workplane("XY").box(20.3, 5.1, 22.0, centered=False)
          .translate((tx + TFT_W - 35.7, ty + 77.2, tz - 22.0)), name="tft_p1_dupont",
          color=cq.Color(0.2, 0.2, 0.2))
    a.add(cq.Workplane("XY").circle(SPK_D / 2).extrude(6.0)
          .translate((SPK_CENTER[0], SPK_CENTER[1], DECK_UNDER_Z - 6.0)), name="speaker",
          color=cq.Color(0.15, 0.15, 0.15))
    return a


def main() -> None:
    out = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).parent / "out")
    out.mkdir(parents=True, exist_ok=True)
    base, deck, post = make_base(), make_deck(), make_post()

    cq.exporters.export(base, str(out / "base.stl"), tolerance=0.05, angularTolerance=0.1)
    # deck printed face down: flip so the display face is on the bed
    deck_print = deck.translate((0, 0, -DECK_UNDER_Z - DECK_T)).mirror("XY")
    cq.exporters.export(deck_print, str(out / "deck.stl"), tolerance=0.05, angularTolerance=0.1)
    cq.exporters.export(post.translate((0, 0, POST_PIN_L)), str(out / "post.stl"),
                        tolerance=0.05, angularTolerance=0.1)

    asm = make_dummies()
    asm.add(base, name="base", color=cq.Color(1.0, 0.55, 0.1))
    asm.add(deck, name="deck", color=cq.Color(1.0, 0.55, 0.1, 0.85))
    for i, (x, y) in enumerate(POSTS):
        asm.add(post.translate((x, y, BASE_T + 2.0)), name=f"post{i}", color=cq.Color(0.9, 0.5, 0.1))
    asm.export(str(out / "enclosure_assembly.step"))
    print(f"OK enclosure -> {out} (base, deck, post x{POST_COUNT}, assembly)")


if __name__ == "__main__":
    main()
