"""Parametric press-fit skeleton enclosure for the ESP32-S31 bench setup (CadQuery).

Layout (top view, +Y = back). The CoreBoard is rotated 90 deg counter-clockwise and sits in the
back-right corner; the TFT is beside it, over a solid floor that is free for a battery:

      back:  RJ45 / USB-A
    +-----------------+--------------------+
    |                 | J2  |              |
    |  TFT 2.8"       | pins|  speaker     |  right: USB-C x2
    |  (solid floor   | btns|              |
    |   underneath)   | mic, LED           |
    |                 |    OLED 0.91"      |
    +-----------------+--------------------+

Parts (PLA, no supports):
  - base.stl      frame with four board pins (M3) and a solid floor outside the board
  - deck.stl      top plate with TFT, OLED, speaker and the open access window (exported face down)
  - post.stl      column with a tapered pin on each end (print POST_COUNT of them, standing up)
  - fit_test.stl  small coupon to tune the pin/socket fit before printing the large parts
  - oled_test.stl the OLED holder alone, to check the module before printing the deck
  - enclosure_assembly.step  everything assembled, with placeholder solids for the hardware

Coordinates: millimetres, Z up from the bed. Board features are written in the board frame of the
Espressif dimension DXF (origin bottom-left, USB-C edge at y=0, J2 edge at y=55) and converted
with b2e(). Sources, tuning and verification steps: README.md.

Usage: python enclosure.py [out_dir]
"""

import sys
from pathlib import Path

import cadquery as cq

# ---------------------------------------------------------------- fits (PLA, Ender 3 V3)
CLEAR = 0.3                   # clearance per side for pockets around purchased parts
POST_SOCKET_D = 4.0           # M4 sockets in base and deck
POST_PIN_D = 3.9              # post pin diameter at the shoulder (3.7 was slightly loose)
POST_PIN_TIP_D = 3.6          # post pin diameter at the free end
POST_PIN_L = 4.0
BOARD_PIN_D = 3.2             # pins for the M3 board holes, light press fit (2.8 was loose)
BOARD_PIN_TIP_D = 2.8

# ---------------------------------------------------------------- CoreBoard (board frame, from the DXF)
BOARD_W, BOARD_H, BOARD_T = 65.0, 55.0, 1.6
BOARD_HOLES = [(3.5, 3.5), (61.5, 3.5), (3.5, 51.5), (61.5, 51.5)]
# component outlines: name -> (x0, y0, x1, y1, height above the PCB)
BOARD_PARTS = {
    "antenna": (-6.0, 9.2, 0.0, 31.2, 3.5),
    "module": (0.0, 9.2, 24.0, 31.2, 3.5),
    "j2_dupont": (6.35, 49.2, 58.65, 54.8, 22.0),      # header with dupont plugs fitted
    "rj45": (49.2, 20.0, 71.6, 36.5, 13.5),
    "usb_a": (46.0, 11.8, 72.8, 18.2, 15.0),
    "usb_c_uart": (27.0, -0.8, 36.0, 7.4, 3.3),
    "usb_c_dbg": (39.3, -0.8, 48.2, 7.4, 3.3),
    "spk_conn": (0.0, 38.0, 3.7, 47.0, 6.0),
}
# must stay reachable / visible from above: name -> (x0, y0, x1, y1)
TOP_ACCESS = {
    "j2": (6.35, 49.2, 58.65, 54.8),
    "boot": (18.4, 43.4, 22.6, 46.6),
    "rst": (18.4, 38.4, 22.6, 41.6),
    "mic": (12.95, 33.96, 16.95, 37.96),
    "led": (0.6, 32.2, 4.1, 35.7),
    "spk_conn": (0.0, 38.0, 3.7, 47.0),
}
# cable plug envelopes outside the board: name -> (x0, y0, x1, y1, z0, z1 above the PCB top)
PLUGS = {
    "rj45_plug": (65.0, 20.0, 100.0, 36.5, 0.0, 13.5),
    "usb_a_plug": (72.8, 7.0, 100.0, 23.0, 0.0, 16.0),
    "usb_c_uart_plug": (25.5, -35.0, 37.5, -0.8, -2.0, 5.5),
    "usb_c_dbg_plug": (37.8, -35.0, 49.8, -0.8, -2.0, 5.5),
}

# ---------------------------------------------------------------- outline and posts
X0, X1 = -73.0, 65.5
Y0, Y1 = -22.7, 67.5
CORNER_R = 3.0
POST_SIZE = 7.0
POST_BOSS_R = 5.0
POSTS = [(x, y) for y in (-17.2, 62.0) for x in (-67.5, -4.5, 60.0)]
POST_COUNT = len(POSTS)

# ---------------------------------------------------------------- base
BASE_T = 3.0                  # frame bar thickness
FLOOR_T = 2.0                 # solid floor (1 mm recess inside the frame)
FLOOR_FRONT_Y = -8.0          # front floor strip ends here: keeps the antenna (y -6..0) clear
BAR_W = 7.0
STANDOFF_H = 5.0              # board bottom sits at BASE_T + STANDOFF_H
STANDOFF_D = 7.0
BASE_BOSS_H = BASE_T + 2.0    # post seat height

# ---------------------------------------------------------------- deck
POST_L = 41.0                 # shoulder to shoulder, same as the first print
DECK_BOSS_H = POST_PIN_L + 0.4  # post seat below the deck
DECK_UNDER_Z = BASE_BOSS_H + POST_L + DECK_BOSS_H    # underside height, 50.4 mm
DECK_T = 2.5
RIB_H, RIB_W = 4.0, 2.5       # stiffening rib below the deck edge

# Open window over J2, BOOT/RST, microphone, RGB LED and speaker connector (x0, y0, x1, y1)
ACCESS_WINDOWS = [(-3.0, -1.8, 23.5, 25.0), (-3.0, -1.8, 15.0, 59.5)]

# TFT (portrait, P1 header towards +Y)
TFT_W, TFT_H, TFT_PCB_T = 51.0, 83.2, 1.69
TFT_GLASS_W, TFT_GLASS_H, TFT_GLASS_T = 50.0, 69.2, 3.8
TFT_GLASS_OFF = (0.5, 7.0)    # glass corner offset on the PCB
TFT_HOLES = [(3.0, 3.0), (48.0, 3.0), (3.0, 80.2), (48.0, 80.2)]
TFT_PIN_D = 2.9               # the module holes are 3.2 mm (M3), an M4 pin does not fit
TFT_POS = (-62.0, -19.2)      # PCB front-left corner
TFT_WIN_MARGIN = 1.5          # window = glass minus this per side

# OLED 0.91" 128x32 I2C, 4-pin header on one short end. The holder is symmetric, so the module
# fits with the header on either side (pick the one that shows the text upright).
OLED_W, OLED_H, OLED_PCB_T = 38.0, 12.0, 1.2
OLED_T = 4.0                  # glass face to the parts behind the PCB (user)
OLED_FACE_T = 1.4             # glass face to PCB front
OLED_CLEAR = 0.4              # pocket clearance per side
OLED_WIN = (27.0, 10.0)       # lit area is 22.4 x 5.6; the 30 x 11.5 glass rests on the edges
OLED_CENTER = (31.0, -11.6)
OLED_RIB_R = 0.5              # crush ribs on the long sides
OLED_RELIEF = (16.2, 5.4, 1.0)  # recess for the solder joints: from |x|, half width, depth

# Speaker 40 mm (2 W 4 ohm)
SPK_D = 40.0
SPK_RING_H = 7.0
SPK_CENTER = (42.0, 39.0)
GRILLE_HOLE_D, GRILLE_PITCH, GRILLE_R = 2.6, 4.2, 16.5


def b2e(x: float, y: float) -> tuple[float, float]:
    """Board frame -> enclosure frame (90 deg counter-clockwise, board at x 0..55, y 0..65)."""
    return BOARD_H - y, x


def _box(x0: float, y0: float, x1: float, y1: float, z0: float, z1: float) -> cq.Workplane:
    """Axis-aligned box from two corners (any corner order in X/Y)."""
    xa, xb, ya, yb = min(x0, x1), max(x0, x1), min(y0, y1), max(y0, y1)
    return cq.Workplane("XY").box(xb - xa, yb - ya, z1 - z0, centered=False).translate((xa, ya, z0))


def _board_box(x0: float, y0: float, x1: float, y1: float, z0: float, z1: float) -> cq.Workplane:
    """Box given in board-frame X/Y, returned in the enclosure frame."""
    return _box(*b2e(x0, y0), *b2e(x1, y1), z0, z1)


def _cyl(d: float, x: float, y: float, z0: float, z1: float) -> cq.Workplane:
    """Vertical cylinder."""
    return cq.Workplane("XY").circle(d / 2).extrude(z1 - z0).translate((x, y, z0))


def _pin(d: float, tip_d: float, length: float) -> cq.Workplane:
    """Pin pointing to +Z, tapered from d to tip_d, with a 0.4 mm lead-in chamfer."""
    pin = cq.Workplane("XY").circle(d / 2).workplane(offset=length).circle(tip_d / 2).loft()
    return pin.faces(">Z").chamfer(0.4)


def _plate(z0: float, z1: float) -> cq.Workplane:
    """Full outline plate with rounded corners."""
    return _box(X0, Y0, X1, Y1, z0, z1).edges("|Z").fillet(CORNER_R)


def make_base() -> cq.Workplane:
    """Frame, solid floor outside the board, board standoffs with pins, and post sockets."""
    hx = sorted({b2e(*h)[0] for h in BOARD_HOLES})
    hy_back = max(b2e(*h)[1] for h in BOARD_HOLES)
    base = _box(X0, Y0, 0, Y1, 0, FLOOR_T).union(_box(X0, Y0, X1, FLOOR_FRONT_Y, 0, FLOOR_T))
    bars = [
        (X0, Y0, X1, Y0 + BAR_W), (X0, Y0, X0 + BAR_W, Y1), (X1 - BAR_W, Y0, X1, Y1),
        (X0, Y1 - BAR_W, X1, Y1), (hx[0], hy_back - STANDOFF_D / 2, X1, Y1),
        (hx[0] - BAR_W / 2, Y0, hx[0] + BAR_W / 2, Y1),
        (hx[1] - BAR_W / 2, Y0, hx[1] + BAR_W / 2, Y1),
    ]
    for bar in bars:
        base = base.union(_box(*bar, 0, BASE_T))
    base = base.intersect(_plate(0, BASE_T))
    zb = BASE_T + STANDOFF_H
    for hole in BOARD_HOLES:
        x, y = b2e(*hole)
        base = base.union(_cyl(STANDOFF_D, x, y, 0, zb))
        base = base.union(_pin(BOARD_PIN_D, BOARD_PIN_TIP_D, BOARD_T + 0.8).translate((x, y, zb)))
    for x, y in POSTS:
        base = base.union(_cyl(2 * POST_BOSS_R, x, y, 0, BASE_BOSS_H))
        base = base.cut(_cyl(POST_SOCKET_D, x, y, BASE_BOSS_H - POST_PIN_L - 0.4, BASE_BOSS_H))
    return base


def make_post(length: float = POST_L) -> cq.Workplane:
    """Square column with a tapered pin on both ends; the shoulder sits at Z=0."""
    body = cq.Workplane("XY").rect(POST_SIZE, POST_SIZE).extrude(length).edges("|Z").fillet(1.0)
    pin = _pin(POST_PIN_D, POST_PIN_TIP_D, POST_PIN_L)
    return body.union(pin.translate((0, 0, length))).union(pin.mirror("XY"))


def _grille() -> cq.Workplane:
    """Hex pattern of holes inside a circle of radius GRILLE_R around the origin."""
    pts = []
    n = int(GRILLE_R / GRILLE_PITCH) + 2
    for row in range(-n, n + 1):
        for col in range(-n, n + 1):
            x = (col + (0.5 if row % 2 else 0.0)) * GRILLE_PITCH
            y = row * GRILLE_PITCH * 0.866
            if (x * x + y * y) ** 0.5 + GRILLE_HOLE_D / 2 <= GRILLE_R:
                pts.append((x, y))
    return cq.Workplane("XY").pushPoints(pts).circle(GRILLE_HOLE_D / 2).extrude(DECK_T * 3)


def make_deck() -> cq.Workplane:
    """Top plate in assembly position (underside at DECK_UNDER_Z)."""
    z, top = DECK_UNDER_Z, DECK_UNDER_Z + DECK_T
    rib = _plate(z - RIB_H, z).cut(_box(X0 + RIB_W, Y0 + RIB_W, X1 - RIB_W, Y1 - RIB_W, z - RIB_H, z))
    deck = _plate(z, top).union(rib)

    # access window over the headers and buttons
    for win in ACCESS_WINDOWS:
        deck = deck.cut(_box(*win, z - 1, top + 1))

    # TFT: window over the glass + standoffs with pins into the PCB holes
    tx, ty = TFT_POS
    gx, gy, m = tx + TFT_GLASS_OFF[0], ty + TFT_GLASS_OFF[1], TFT_WIN_MARGIN
    deck = deck.cut(_box(gx + m, gy + m, gx + TFT_GLASS_W - m, gy + TFT_GLASS_H - m, z - 1, top + 1))
    so_h = TFT_GLASS_T + 0.3
    for hx, hy in TFT_HOLES:
        pin = _pin(TFT_PIN_D, TFT_PIN_D, TFT_PCB_T + 0.8).mirror("XY")
        deck = deck.union(_cyl(6.0, tx + hx, ty + hy, z - so_h, z))
        deck = deck.union(pin.translate((tx + hx, ty + hy, z - so_h)))

    # OLED: pocket with crush ribs on the long sides, window and solder recess at both ends
    ox, oy = OLED_CENTER
    pw, ph, wall_h = OLED_W + 2 * OLED_CLEAR, OLED_H + 2 * OLED_CLEAR, OLED_T + 1.2
    deck = deck.union(cq.Workplane("XY").rect(pw + 3.2, ph + 3.2).rect(pw, ph).extrude(wall_h)
                      .translate((ox, oy, z - wall_h)))
    for dx in (-12.0, 12.0):
        for side in (-1, 1):
            # ribs stop at the PCB: they must not press on the glass edge
            deck = deck.union(_cyl(2 * OLED_RIB_R, ox + dx, oy + side * ph / 2,
                                   z - wall_h, z - OLED_FACE_T))
    deck = deck.cut(_box(ox - OLED_WIN[0] / 2, oy - OLED_WIN[1] / 2,
                         ox + OLED_WIN[0] / 2, oy + OLED_WIN[1] / 2, z - 0.01, top + 1))
    rx, ry, depth = OLED_RELIEF
    for side in (-1, 1):
        deck = deck.cut(_box(ox + side * rx, oy - ry, ox + side * pw / 2, oy + ry, z - 0.01, z + depth))

    # speaker: friction ring with three crush ribs + grille
    sx, sy = SPK_CENTER
    r_in = SPK_D / 2 + CLEAR
    ring = cq.Workplane("XY").circle(r_in + 2.0).circle(r_in).extrude(SPK_RING_H)
    for ang in (0, 120, 240):
        ring = ring.union(_cyl(1.2, r_in, 0, 0, SPK_RING_H).rotate((0, 0, 0), (0, 0, 1), ang))
    deck = deck.union(ring.translate((sx, sy, z - SPK_RING_H)))
    deck = deck.cut(_grille().translate((sx, sy, z - 1)))

    # post sockets
    for x, y in POSTS:
        deck = deck.union(_cyl(2 * POST_BOSS_R, x, y, z - DECK_BOSS_H, z))
        deck = deck.cut(_cyl(POST_SOCKET_D, x, y, z - DECK_BOSS_H, z))
    return deck


def make_fit_test() -> cq.Workplane:
    """Coupon: post sockets and board pins in several sizes (count the notches) + a post stub.

    Sockets, 1-4 notches: POST_SOCKET_D -0.1 / 0 / +0.1 / +0.2. Board pins, 1-3 notches:
    BOARD_PIN_D -0.2 / -0.1 / 0. The loose stub carries the real post pin, for the sockets only.
    """
    h = POST_PIN_L + 1.4
    plate = _box(0, 0, 86, 12, 0, h)
    xs = [7.0 + 12.0 * i for i in range(7)]
    for x, delta in zip(xs[:4], (-0.1, 0.0, 0.1, 0.2)):
        plate = plate.cut(_cyl(POST_SOCKET_D + delta, x, 6, 1.0, h))
    for x, delta in zip(xs[4:], (-0.2, -0.1, 0.0)):
        pin = _pin(BOARD_PIN_D + delta, BOARD_PIN_TIP_D, BOARD_T + 0.8)
        plate = plate.union(pin.translate((x, 6, h)))
    for x, notches in zip(xs, (1, 2, 3, 4, 1, 2, 3)):
        for n in range(notches):
            plate = plate.cut(_box(x - 3 + 2 * n, 0, x - 2 + 2 * n, 1, 0, h))
    stub = (cq.Workplane("XY").rect(POST_SIZE, POST_SIZE).extrude(10.0).edges("|Z").fillet(1.0)
            .union(_pin(POST_PIN_D, POST_PIN_TIP_D, POST_PIN_L).translate((0, 0, 10.0))))
    return plate.union(stub.translate((6, 22, 0)))


def make_oled(flipped: bool = False) -> dict[str, cq.Workplane]:
    """OLED module placeholders, header on the left (or on the right when flipped)."""
    z, (ox, oy) = DECK_UNDER_Z, OLED_CENTER
    front, back = z - OLED_FACE_T, z - OLED_FACE_T - OLED_PCB_T
    solids = {
        "oled_pcb": _box(-19.0, -6.0, 19.0, 6.0, back, front),
        "oled_glass": _box(-14.0, -6.0, 16.0, 5.5, front, z),
        "oled_flex": _box(16.0, -5.0, 18.35, 4.0, front, z),
        "oled_solder": _box(-18.7, -4.8, -16.8, 4.8, front, z + 0.6),
        "oled_parts": _box(-11.3, -5.6, 4.5, 5.4, z - OLED_T, back),
        "oled_dupont": _box(-19.0, -5.1, -16.4, 5.1, back - 17.0, back),    # header + plugs
    }
    if flipped:
        solids = {n: s.rotate((0, 0, 0), (0, 0, 1), 180) for n, s in solids.items()}
    return {n: s.translate((ox, oy, 0)) for n, s in solids.items()}


def make_hardware() -> dict[str, cq.Workplane]:
    """Placeholder solids for the purchased parts, in assembly position."""
    zb = BASE_T + STANDOFF_H
    zt = zb + BOARD_T
    board = _board_box(0, 0, BOARD_W, BOARD_H, zb, zt)
    for hole in BOARD_HOLES:
        board = board.cut(_cyl(3.2, *b2e(*hole), zb - 1, zt + 1))
    hw = {"coreboard": board}
    for name, (x0, y0, x1, y1, h) in BOARD_PARTS.items():
        hw[name] = _board_box(x0, y0, x1, y1, zt, zt + h)

    z = DECK_UNDER_Z
    tx, ty = TFT_POS
    tz = z - TFT_GLASS_T - 0.3 - TFT_PCB_T
    tft = _box(tx, ty, tx + TFT_W, ty + TFT_H, tz, tz + TFT_PCB_T)
    for hx, hy in TFT_HOLES:
        tft = tft.cut(_cyl(3.2, tx + hx, ty + hy, tz - 1, tz + TFT_PCB_T + 1))
    hw["tft_pcb"] = tft
    gx, gy = tx + TFT_GLASS_OFF[0], ty + TFT_GLASS_OFF[1]
    hw["tft_glass"] = _box(gx, gy, gx + TFT_GLASS_W, gy + TFT_GLASS_H, z - 0.3 - TFT_GLASS_T, z - 0.3)
    hw["tft_p1_dupont"] = _box(tx + 15.3, ty + 77.2, tx + 35.6, ty + 82.3, tz - 22.0, tz)
    hw.update(make_oled())
    hw["speaker"] = _cyl(SPK_D, *SPK_CENTER, z - 6.0, z)
    return hw


def make_parts() -> dict[str, cq.Workplane]:
    """Printed parts in assembly position."""
    parts = {"base": make_base(), "deck": make_deck()}
    post = make_post()
    for i, (x, y) in enumerate(POSTS):
        parts[f"post{i}"] = post.translate((x, y, BASE_BOSS_H))
    return parts


def make_oled_test(deck: cq.Workplane) -> cq.Workplane:
    """Piece of the deck around the OLED holder, to check the module before printing the deck."""
    ox, oy = OLED_CENTER
    hw, hh = OLED_W / 2 + OLED_CLEAR + 1.6, OLED_H / 2 + OLED_CLEAR + 1.6
    return deck.intersect(_box(ox - hw, oy - hh, ox + hw, oy + hh, 0, DECK_UNDER_Z + DECK_T))


def _face_down(shape: cq.Workplane) -> cq.Workplane:
    """Turn a deck part over for printing: display face on the bed, rotated and not mirrored."""
    return shape.translate((0, 0, -DECK_UNDER_Z - DECK_T)).rotate((0, 0, 0), (1, 0, 0), 180)


def main() -> None:
    """Export the STL files and the assembly STEP."""
    out = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).parent / "out")
    out.mkdir(parents=True, exist_ok=True)
    parts = make_parts()

    stl = {"base": parts["base"], "deck": _face_down(parts["deck"]), "fit_test": make_fit_test(),
           "oled_test": _face_down(make_oled_test(parts["deck"])),
           "post": make_post().translate((0, 0, POST_PIN_L))}
    for name, shape in stl.items():
        cq.exporters.export(shape, str(out / f"{name}.stl"), tolerance=0.05, angularTolerance=0.1)

    asm = cq.Assembly()
    for name, shape in parts.items():
        asm.add(shape, name=name, color=cq.Color(1.0, 0.55, 0.1))
    for name, shape in make_hardware().items():
        asm.add(shape, name=name, color=cq.Color(0.2, 0.2, 0.25))
    asm.export(str(out / "enclosure_assembly.step"))
    print(f"OK enclosure -> {out} (base, deck, post x{POST_COUNT}, fit_test, oled_test, assembly)")


if __name__ == "__main__":
    main()
