"""Render PNG previews of the model with VTK off-screen (VTK is installed with cadquery).

Usage: python preview.py [out_dir]
"""

import sys
from pathlib import Path

import vtk

import enclosure as e

PLA, DARK, METAL = (1.0, 0.55, 0.1), (0.12, 0.13, 0.16), (0.7, 0.7, 0.72)
COLORS = {"tft_glass": (0.1, 0.25, 0.6), "oled_glass": (0.1, 0.25, 0.6), "coreboard": (0.05, 0.3, 0.15),
          "rj45": METAL, "usb_a": METAL, "usb_c_uart": METAL, "usb_c_dbg": METAL, "module": METAL}


def actor(shape, color, opacity=1.0) -> vtk.vtkActor:
    """Tessellate a CadQuery shape into a VTK actor."""
    mapper = vtk.vtkPolyDataMapper()
    mapper.SetInputData(shape.val().toVtkPolyData(0.01, 0.1, True))
    mapper.ScalarVisibilityOff()
    act = vtk.vtkActor()
    act.SetMapper(mapper)
    act.GetProperty().SetColor(color)
    act.GetProperty().SetOpacity(opacity)
    return act


def render(actors, direction, up, path) -> None:
    """Render actors with a parallel camera placed along `direction` from the model centre."""
    ren, win = vtk.vtkRenderer(), vtk.vtkRenderWindow()
    ren.SetBackground(1, 1, 1)
    for act in actors:
        ren.AddActor(act)
    win.SetOffScreenRendering(1)
    win.SetMultiSamples(8)
    win.SetSize(1400, 1000)
    win.AddRenderer(ren)
    cam = ren.GetActiveCamera()
    cam.SetFocalPoint(0, 0, 0)
    cam.SetPosition(*direction)
    cam.SetViewUp(*up)
    cam.ParallelProjectionOn()
    ren.ResetCamera()
    cam.Zoom(1.25)
    win.Render()
    grab, png = vtk.vtkWindowToImageFilter(), vtk.vtkPNGWriter()
    grab.SetInput(win)
    png.SetInputConnection(grab.GetOutputPort())
    png.SetFileName(str(path))
    png.Write()


def main() -> None:
    """Write top, isometric, base and underside views."""
    out = Path(sys.argv[1] if len(sys.argv) > 1 else Path(__file__).parent / "out")
    out.mkdir(parents=True, exist_ok=True)
    parts, hardware = e.make_parts(), e.make_hardware()
    plastic = [actor(p, PLA) for p in parts.values()]
    hw = [actor(h, COLORS.get(n, DARK)) for n, h in hardware.items()]
    base = [a for n, a in zip(parts, plastic) if n == "base"]
    deck = [a for n, a in zip(parts, plastic) if n == "deck"]
    low = [a for n, a in zip(hardware, hw) if not n.startswith(("tft", "oled", "speaker"))]
    high = [a for n, a in zip(hardware, hw) if n.startswith(("tft", "oled", "speaker"))]
    render(plastic + hw, (0, 0, 1), (0, 1, 0), out / "preview_top.png")
    render(plastic + hw, (1, 1.1, 0.9), (0, 0, 1), out / "preview_iso.png")
    render(base + low, (-0.6, -1, 1.2), (0, 0, 1), out / "preview_base.png")
    render(deck + high, (-0.4, -0.8, -1.2), (0, 1, 0), out / "preview_deck_under.png")
    print(f"OK preview -> {out} (top, iso, base, deck_under)")


if __name__ == "__main__":
    main()
