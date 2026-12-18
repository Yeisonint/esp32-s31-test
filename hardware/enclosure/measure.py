"""Measure vendor CAD files: plot a DXF with a millimetre grid, or list the solids of a STEP file.

Usage: python measure.py board.dxf [out.png]
       python measure.py module.step
"""

import sys
from pathlib import Path


def measure_dxf(path: Path, png: Path) -> None:
    """Print the dimension entities and plot every other entity with a millimetre grid."""
    import ezdxf
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from ezdxf.disassemble import recursive_decompose
    from ezdxf.path import make_path

    space = ezdxf.readfile(path).modelspace()
    for dim in space.query("DIMENSION"):
        print(f"dimension {dim.get_measurement():.2f} from {dim.dxf.defpoint2} to {dim.dxf.defpoint3}")
    _, ax = plt.subplots(figsize=(15, 12))
    for ent in recursive_decompose(e for e in space if e.dxftype() != "DIMENSION"):
        try:
            pts = (ent.wcs_vertices() if ent.dxftype() in ("SOLID", "TRACE")
                   else list(make_path(ent).flattening(0.05)))
        except (TypeError, ValueError):
            continue    # texts and other entities without a path
        ax.plot([p[0] for p in pts], [p[1] for p in pts], "k", lw=0.4)
    ax.set_aspect("equal")
    ax.minorticks_on()
    ax.grid(which="both", lw=0.2)
    plt.tight_layout()
    plt.savefig(png, dpi=110)
    print(f"OK plot -> {png}")


def measure_step(path: Path) -> None:
    """Print size and minimum corner of the largest solids."""
    import cadquery as cq

    boxes = [s.BoundingBox() for s in cq.importers.importStep(str(path)).solids().vals()]
    boxes.sort(key=lambda b: -b.xlen * b.ylen)
    for b in boxes[:20]:
        print(f"size {b.xlen:7.2f} {b.ylen:7.2f} {b.zlen:7.2f}   min {b.xmin:8.2f} {b.ymin:8.2f} {b.zmin:8.2f}")
    print(f"OK {len(boxes)} solids")


def main() -> None:
    """Dispatch on the file extension."""
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    path = Path(sys.argv[1])
    if path.suffix.lower() == ".dxf":
        measure_dxf(path, Path(sys.argv[2]) if len(sys.argv) > 2 else path.with_suffix(".png"))
    else:
        measure_step(path)


if __name__ == "__main__":
    main()
