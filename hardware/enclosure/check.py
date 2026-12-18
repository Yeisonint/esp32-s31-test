"""Verify the enclosure model: solids, collisions, top access, plug clearance and layout.

Usage: python check.py     (prints one OK line, or FAIL lines and a non-zero exit code)
"""

import sys

import enclosure as e

# Overlaps that are the press fit itself: (hardware, part) -> maximum mm3
PRESS_FIT = {("speaker", "deck"): 8.0, ("oled_pcb", "deck"): 2.0}
BED = (220.0, 220.0, 240.0)    # Ender 3 V3 build volume


def volume(a, b) -> float:
    """Common volume of two shapes in mm3."""
    return sum(s.Volume() for s in a.intersect(b).solids().vals())


def main() -> int:
    """Run every check and return the exit code."""
    errors = []
    parts, hardware = e.make_parts(), e.make_hardware()

    coupons = {"fit_test": e.make_fit_test(), "oled_test": e.make_oled_test(parts["deck"])}
    for name, part in {**parts, **coupons}.items():
        n, bb = part.solids().size(), part.val().BoundingBox()
        if n != (2 if name == "fit_test" else 1) or not part.val().isValid():
            errors.append(f"{name}: {n} solids, valid={part.val().isValid()}")
        if bb.xlen > BED[0] or bb.ylen > BED[1] or bb.zlen > BED[2]:
            errors.append(f"{name}: does not fit the bed")

    flipped = e.make_oled(flipped=True).items()
    for hn, hw in [*hardware.items(), *flipped]:
        for pn, part in parts.items():
            v = volume(hw, part)
            if v > PRESS_FIT.get((hn, pn), 0.01):
                errors.append(f"collision {hn} x {pn}: {v:.2f} mm3")
    names = list(parts)
    for i, a in enumerate(names):
        for b in names[i + 1:]:
            if volume(parts[a], parts[b]) > 0.01:
                errors.append(f"collision {a} x {b}")

    top = e.DECK_UNDER_Z + 20
    zt = e.BASE_T + e.STANDOFF_H + e.BOARD_T
    for name, box in e.TOP_ACCESS.items():
        column = e._board_box(*box, zt + 0.5, top)
        for other, shape in {"deck": parts["deck"], **{k: hardware[k] for k in
                             ("tft_pcb", "oled_pcb", "oled_dupont", "speaker")}}.items():
            if volume(column, shape) > 0.01:
                errors.append(f"top access {name} blocked by {other}")

    for name, (x0, y0, x1, y1, z0, z1) in e.PLUGS.items():
        plug = e._board_box(x0, y0, x1, y1, zt + z0, zt + z1)
        for pn, part in parts.items():
            if volume(plug, part) > 0.01:
                errors.append(f"cable plug {name} blocked by {pn}")

    if e.TFT_POS[0] + e.TFT_W > 0:
        errors.append("TFT is above the board")

    for err in errors:
        print("FAIL", err)
    if not errors:
        bb = parts["deck"].val().BoundingBox()
        print(f"OK check: {len(hardware)} hardware solids, {len(parts)} parts, "
              f"outline {bb.xlen:.1f} x {bb.ylen:.1f} mm")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
