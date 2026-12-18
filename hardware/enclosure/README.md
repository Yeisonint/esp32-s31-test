# Press-fit skeleton enclosure

Parametric [CadQuery](https://cadquery.readthedocs.io/) model for the bench setup:
ESP32-S31-Function-CoreBoard-1, WeAct 2.8" TFT, 0.91" SSD1306 OLED and a 40 mm 2 W speaker.
The whole model is Python code. There is no GUI step and no binary CAD source file.

| Top | Assembly |
|---|---|
| ![Top view](./images/preview_top.png) | ![Assembly](./images/preview_iso.png) |
| ![Base with the board](./images/preview_base.png) | ![Deck from below](./images/preview_deck_under.png) |

## Layout

- Board rotated 90 degrees counter-clockwise, in the back-right corner, next to the corner post.
  RJ45 and USB-A exit at the back, both USB-C ports at the right.
- TFT on the left, beside the board. Below it there is a solid floor (about 66 x 76 mm between the
  frame bars) for a battery or extra circuits. Free height: about 42 mm, and 20 mm under the TFT
  `P1` dupont plugs at the back edge.
- Speaker above the board and OLED in front of it.
- One open window in the deck gives access to the `J2` pins, `BOOT`, `RST`, the microphone, the
  RGB LED and the speaker connector.

## Files

| File | Purpose |
|---|---|
| `enclosure.py` | Model: all dimensions are constants at the top, one `make_*()` function per part |
| `check.py` | Automatic verification; run it after every change |
| `preview.py` | PNG renders without a display or GUI |
| `measure.py` | Reads vendor DXF/STEP files to get real dimensions |
| `requirements.txt` | Pinned Python packages |
| `out/` | Generated STL/STEP/PNG files (git-ignored) |
| `images/` | Copies of the previews for this page |

## Install

Needs Python 3.11 or 3.12 and about 2 GB of disk. Tested on Ubuntu 24.04, Python 3.12.

```bash
sudo apt install python3-venv          # only if `python3 -m venv` is missing
python3 -m venv ~/.venvs/cad           # keep it outside the repository
~/.venvs/cad/bin/pip install -r hardware/enclosure/requirements.txt
```

If the import fails with `libGL.so.1` or `libXrender.so.1`, install them:
`sudo apt install libgl1 libxrender1`.

Optional: FreeCAD to open `enclosure_assembly.step`, and a slicer (Creality Print or OrcaSlicer).

## Generate and verify

Run from the repository root:

```bash
PY=~/.venvs/cad/bin/python
$PY hardware/enclosure/enclosure.py    # OK enclosure -> .../out (base, deck, post x6, fit_test, assembly)
$PY hardware/enclosure/check.py        # OK check: ... outline 138.5 x 90.2 mm
$PY hardware/enclosure/preview.py      # OK preview -> .../out (top, iso, base, deck_under)
```

`check.py` exits non-zero and prints one `FAIL` line per problem. It checks that:

- each part is a single valid solid and fits a 220 x 220 x 240 mm bed;
- printed parts do not collide with each other or with the hardware (press-fit ribs excepted);
- nothing covers the pins, buttons, microphone, LED or speaker connector from above;
- the RJ45, USB-A and USB-C cable plugs have free space;
- the TFT is not above the board.

## Print (PLA, Ender 3 V3)

1. Print `fit_test.stl` first (a few grams). Try the post stub in the four sockets and the board
   on the small pin. Sockets with 1, 2, 3 and 4 notches are 3.9, 4.0, 4.1 and 4.2 mm.
2. Set `POST_SOCKET_D` to the socket that holds firmly by hand, without sanding. Regenerate.
3. Print `base.stl` (flat), `deck.stl` (already face down) and six `post.stl` (standing up).

Settings: 0.2 mm layers, 3 walls, 20 % infill, no supports. If the first layer flares out, set
the elephant-foot compensation of the slicer to about 0.15 mm.

Assembly order: posts in the base, board on its pins, TFT, OLED and speaker in the deck, wires,
then the deck on the posts.

## Dimensions and sources

| Constants | Value | Source |
|---|---|---|
| `BOARD_W/H`, `BOARD_HOLES` | 65 x 55 mm, holes 3.5 mm from the edges | Espressif DXF |
| `BOARD_PARTS`, `TOP_ACCESS` (X/Y) | component outlines | Espressif DXF; connector overhang from the board photo |
| `BOARD_PARTS` (heights), `PLUGS` | typical connector and plug sizes | estimate |
| `BOARD_PIN_D` | 2.8 mm for the M3 board holes | user: M3. The DXF draws 2.55 mm circles, the photo shows about 3.0 mm |
| `POST_SOCKET_D`, `POST_PIN_D`, `POST_PIN_TIP_D` | 4.0 mm (M4) socket, pin 3.7 to 3.4 mm | user: M4, looser than the first print (4.0 mm pin in a 3.7 mm socket needed sanding) |
| `TFT_*` | PCB 51 x 83.2 x 1.69, glass 50 x 69.2 x 3.8, holes 3.2 mm | WeAct STEP; fit confirmed by the first print |
| `OLED_W/H`, `OLED_WIN` | PCB 38 x 12, display 32 x 12 mm | user. The window is 10.6 mm high so its edges hold the glass |
| `OLED_T`, `OLED_WIN_OFF` | 2.8 mm thick, display 2 mm off centre | estimate from the module photo, check before printing |
| `SPK_D`, `SPK_RING_H` | 40 mm, 7 mm | user; fit confirmed by the first print |

The TFT pins stay at 2.9 mm because the holes of that module are 3.2 mm; an M4 pin does not fit.

Vendor files (not stored here):

```bash
curl -LO https://dl.espressif.com/schematics/esp32-s31-function-coreboard-1-dimensions.dxf
curl -Lo tft.step "https://raw.githubusercontent.com/WeActStudio/WeActStudio.TFT-LCD-Module/master/Hardware/WeAct-2.8InchLCDModule_V10%203D.step"
~/.venvs/cad/bin/python hardware/enclosure/measure.py esp32-s31-function-coreboard-1-dimensions.dxf board.png
~/.venvs/cad/bin/python hardware/enclosure/measure.py tft.step
```

## How to change the model (people and AI agents)

1. Read the constants of `enclosure.py` and the layout drawing in its docstring.
2. Coordinates are in millimetres, Z up, +Y = back. Write board features in the board frame of the
   DXF (USB-C edge at y=0, `J2` edge at y=55) and convert them with `b2e(x, y) = (55 - y, x)`.
   Deck features are in assembly position: the underside is at `DECK_UNDER_Z` and parts hang
   towards -Z.
3. To move a part, change its position constant: `TFT_POS`, `OLED_CENTER`, `SPK_CENTER`, `POSTS`,
   `ACCESS_WINDOWS` or the outline `X0, X1, Y0, Y1`.
4. To add hardware, measure it with `measure.py` or a caliper. Then add its constants, its solid in
   `make_hardware()` and its holder in `make_base()` or `make_deck()`. If it must be reachable from
   above, also add it to `TOP_ACCESS`.
5. Run `enclosure.py`, `check.py` and `preview.py`, and look at the four PNG files. Copy them to
   `images/` when the layout changes, and update the table above.

Pitfalls:

- Turn the deck over with `rotate()`, never with `mirror()`. `mirror("XY")` exports a left-right
  mirrored part that looks correct on the bed.
- `DECK_UNDER_Z` includes the post seats (`BASE_BOSS_H`, `DECK_BOSS_H`). Change `POST_L` to change
  the height; posts that are already printed only fit while `POST_L` stays at 41 mm.
- Keep batteries and metal away from the module antenna (enclosure X 24..46, Y -6..0).
- `POST_PIN_D` must stay below `POST_SOCKET_D`: holes print smaller than modelled.
