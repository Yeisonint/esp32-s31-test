# Press-fit skeleton enclosure

Parametric CadQuery model for the bench setup: ESP32-S31-Function-CoreBoard-1 on a base frame,
WeAct 2.8" TFT (portrait), 0.91" SSD1306 OLED and a 40 mm 2 W speaker on the same top face.
Open sides give access to both USB-C ports, the RJ45 and the USB-A port; the deck has holes over
the RGB LED and the microphone. No screws: every joint is a press-fit pin.

## Generate

```bash
python3 -m venv /tmp/cadenv && /tmp/cadenv/bin/pip install cadquery
/tmp/cadenv/bin/python hardware/enclosure/enclosure.py      # -> hardware/enclosure/out/ (git-ignored)
```

Outputs: `base.stl`, `deck.stl` (already flipped face-down), `post.stl` (print 6),
`enclosure_assembly.step` (parts + placeholder boxes for the hardware).

## Print (PLA, Ender 3 V3)

- 0.2 mm layers, 3 walls, 20 % infill, no supports.
- `deck.stl` face down on the bed, `base.stl` flat, `post.stl` standing up.
- Print one post and the base first: if pins are too tight or loose, change `PRESS`
  (post sockets) or `BOARD_HOLE_D` (board pins) and regenerate.

## Assumptions to verify (edit the constants at the top of `enclosure.py`)

| Constant | Value | Source |
|---|---|---|
| Board outline / holes | 65 x 55 mm, holes 3.5 mm from edges | Espressif dimension DXF |
| `BOARD_HOLE_D` | 3.2 mm (M3) | user |
| `LED_XY`, `MIC_XY` | (1.7, 34.7), (14.3, 36.8) | board photo, +-2 mm |
| TFT PCB / glass / holes | 51 x 83.2, glass 50 x 69.2 x 3.8, holes 3 mm in | WeAct STEP |
| `OLED_W/H/T`, `OLED_WIN*` | 36 x 12.5 mm PCB, 2.8 mm thick | user (PCB); thickness and window typical |
| `SPK_D`, `SPK_RING_H` | 40 mm, 7 mm | user |
| `DECK_UNDER_Z` | 46 mm | clears J2 dupont plugs and the TFT P1 dupont plugs |
