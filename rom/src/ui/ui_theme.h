/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#pragma once

#include <stdint.h>

#define UI_VWIDTH       320
#define UI_VHEIGHT      240
#define UI_FONT_W       8
#define UI_FONT_H       8
#define UI_LINE_H       10

#define UI_RGBA(r, g, b, a) \
    (((uint32_t)(r) << 24) | ((uint32_t)(g) << 16) | ((uint32_t)(b) << 8) | (uint32_t)(a))

#define UI_COL_TRANSPARENT   0x00000000u
#define UI_COL_SCREEN_BG     UI_RGBA(16, 22, 34, 255)
#define UI_COL_DIM_OVERLAY   UI_RGBA(0, 0, 0, 128)
#define UI_COL_WIN_SHADOW    UI_RGBA(0, 0, 0, 128)
#define UI_COL_WIN_BORDER    UI_RGBA(104, 160, 228, 255)
#define UI_COL_WIN_BG        UI_RGBA(14, 20, 34, 192)
#define UI_COL_TITLE_BG      UI_RGBA(28, 52, 92, 224)
#define UI_COL_FOOTER_BG     UI_RGBA(12, 18, 30, 224)
#define UI_COL_DIVIDER       UI_RGBA(74, 112, 164, 255)
#define UI_COL_SEL_BG        UI_RGBA(44, 102, 180, 224)
#define UI_COL_KEY_BG        UI_RGBA(32, 44, 68, 224)
#define UI_COL_KEY_SEL_BG    UI_RGBA(60, 132, 218, 255)
#define UI_COL_INPUT_BG      UI_RGBA(10, 14, 24, 255)
#define UI_COL_BAR_BG        UI_RGBA(34, 44, 64, 255)
#define UI_COL_BAR_FILL      UI_RGBA(84, 174, 250, 255)

#define UI_COL_TEXT          UI_RGBA(240, 244, 250, 255)
#define UI_COL_TEXT_DIM      UI_RGBA(175, 190, 212, 255)
#define UI_COL_TEXT_ACCENT   UI_RGBA(255, 222, 108, 255)
#define UI_COL_TEXT_DIR      UI_RGBA(130, 212, 255, 255)
#define UI_COL_TEXT_IMG      UI_RGBA(148, 236, 172, 255)
#define UI_COL_TEXT_DOC      UI_RGBA(218, 198, 255, 255)
#define UI_COL_TEXT_MPK      UI_RGBA(255, 192, 128, 255)
#define UI_COL_TEXT_ERR      UI_RGBA(255, 116, 116, 255)
#define UI_COL_TEXT_OK       UI_RGBA(116, 236, 148, 255)
