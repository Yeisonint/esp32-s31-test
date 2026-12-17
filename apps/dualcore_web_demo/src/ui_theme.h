/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file ui_theme.h
 * @brief Shared UI palette (24-bit RGB) used by the TFT UI and mirrored in web/index.html.
 */

#ifndef DUALCORE_WEB_DEMO_UI_THEME_H_
#define DUALCORE_WEB_DEMO_UI_THEME_H_

#define UI_COL_BG       0x0B1528U /* page / screen background */
#define UI_COL_CARD     0x132440U /* card / tab panel */
#define UI_COL_BORDER   0x2B4C7EU
#define UI_COL_INSET    0x070E1AU /* FFT box / touch canvas background */
#define UI_COL_ACCENT   0x00E5FFU /* titles, FFT bars low, primary text accent */
#define UI_COL_ACTIVE   0x00A8C8U /* selected tab / active toggle background */
#define UI_COL_TEXT     0xE2ECFFU
#define UI_COL_MUTED    0x94A3B8U
#define UI_COL_OK       0x4ADE80U
#define UI_COL_WARN     0xFFD166U
#define UI_COL_BAD      0xF87171U
#define UI_COL_BTN      0x1B3156U /* neutral button */
#define UI_COL_BTN_PRI  0x1D4ED8U /* primary action (Ping, Scan, V+, G+, B+) */
#define UI_COL_BTN_GO   0x0F766EU /* PLAY */
#define UI_COL_BTN_HOLD 0xB45309U /* PAUSE / AMB preset */
#define UI_COL_BTN_DNG  0xB91C1CU /* REC / DISCONN */

#endif /* DUALCORE_WEB_DEMO_UI_THEME_H_ */
