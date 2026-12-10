/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <malloc.h>
#include <string.h>

#ifdef WITH_FONT_FILE
#include WITH_FONT_FILE
#else
#include "../../build/wy700font-regular.h"
#endif

#include "imgviewer.h"
#include "syslog.h"
#include "core/config.h"
#include "core/keyboard.h"
#include "core/mouse.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/usb_mgr.h"
#include "ui/ui_core.h"
#include "ui/ui_theme.h"

/* Standard keyboard-like auto-repeat timing */
#define UI_REPEAT_INITIAL_MS         450
#define UI_REPEAT_RATE_MS            55
#define UI_IDLE_POLL_MS              6
#define UI_SCREENSAVER_SLEEP_POLL_MS 25
#define UI_SCREENSAVER_STICK_THRESH  16

static bool ui_hires_mode = false;
static int scr_width = 320;
static int scr_height = 240;
static int scr_scale = 1;

static sprite_t *bg_img = NULL;
static sprite_t *bg_img_buffer = NULL;
static size_t bg_img_buffer_size = 0;
static uint8_t *image_decode_arena = NULL;
static size_t image_decode_arena_size = 0;

static uint16_t hires_font_bits[256][16];
static bool hires_font_ready = false;
static uint8_t lores_font_bits[256][8];
static bool lores_font_ready = false;

static bool repeat_active = false;
static uint32_t repeat_start_tick = 0;
static uint32_t repeat_next_tick = 0;
static int repeat_count = 0;
static uint32_t last_poll_tick = 0;

static uint32_t ss_last_tick = 0;
static bool ss_tick_valid = false;
static uint32_t ss_idle_ms = 0;
static uint32_t ss_rem_ticks = 0;
static bool ss_wake_suppress = false;
static int8_t ss_prev_sx[JOYPAD_PORT_COUNT];
static int8_t ss_prev_sy[JOYPAD_PORT_COUNT];
static bool ss_stick_valid[JOYPAD_PORT_COUNT];

typedef struct {
    bool full;
    int count;
    ui_rect_t rects[UI_MAX_DIRTY_RECTS];
} ui_fb_dirty_t;

static void *fb_slot_addrs[2] = { NULL, NULL };
static ui_fb_dirty_t fb_dirty[2];
static bool view_dirty = true;

#define MOUSE_CURSOR_W  11
#define MOUSE_CURSOR_H  16

typedef struct {
    bool saved;
    int px;
    int py;
    int pw;
    int ph;
    uint32_t pixels[(MOUSE_CURSOR_W * 2) * (MOUSE_CURSOR_H * 2)];
} ui_cursor_save_t;

static const char *const mouse_cursor_bmp[MOUSE_CURSOR_H] = {
    "X..........",
    "XX.........",
    "XOX........",
    "XOOX.......",
    "XOOOX......",
    "XOOOOX.....",
    "XOOOOOX....",
    "XOOOOOOX...",
    "XOOOOOOOX..",
    "XOOOOOOOOX.",
    "XOOOOOXXXXX",
    "XOOXOOX....",
    "XOX.XOOX...",
    "XX..XOOX...",
    "X....XOOX..",
    ".....XXXX..",
};

static ui_cursor_save_t cursor_save[2];
static bool cursor_last_visible = false;
static int cursor_last_x = -1;
static int cursor_last_y = -1;
static bool cursor_dirty = false;
static bool cursor_suppressed = false;

static void build_hires_font_cache(void)
{
    if (hires_font_ready) {
        return;
    }

    const sprite_t *sp = (const sprite_t *)wy700font_regular_sprite;
    const uint8_t *pixels = (const uint8_t *)sp->data;
    int sp_w = sp->width;
    int cols = sp->hslices ? sp->hslices : 32;
    int rows = sp->vslices ? sp->vslices : 8;
    int glyph_w = sp->width / cols;
    int glyph_h = sp->height / rows;

    if (glyph_w > 16) {
        glyph_w = 16;
    }
    if (glyph_h > 16) {
        glyph_h = 16;
    }

    memset(hires_font_bits, 0, sizeof(hires_font_bits));

    for (int ch = 0; ch < 256; ch++) {
        int gx = (ch % cols) * glyph_w;
        int gy = (ch / cols) * glyph_h;
        for (int row = 0; row < glyph_h; row++) {
            uint16_t mask = 0;
            const uint8_t *src = pixels + ((size_t)(gy + row) * sp_w + gx) * 4;
            for (int col = 0; col < glyph_w; col++) {
                if (src[col * 4 + 3] != 0 || src[col * 4 + 0] != 0) {
                    mask |= (uint16_t)(0x8000 >> col);
                }
            }
            hires_font_bits[ch][row] = mask;
        }
    }

    hires_font_ready = true;
}

static void build_lores_font_cache(void)
{
    if (lores_font_ready) {
        return;
    }

    uint32_t cell[8 * 8];
    surface_t surf = surface_make(cell, FMT_RGBA32, 8, 8, 8 * 4);
    graphics_set_default_font();
    graphics_set_color(0xffffffff, 0x00000000);

    memset(lores_font_bits, 0, sizeof(lores_font_bits));
    for (int ch = 0; ch < 256; ch++) {
        memset(cell, 0, sizeof(cell));
        graphics_draw_character(&surf, 0, 0, (char)ch);
        for (int row = 0; row < 8; row++) {
            uint8_t mask = 0;
            for (int col = 0; col < 8; col++) {
                if (cell[row * 8 + col] != 0) {
                    mask |= (uint8_t)(0x80 >> col);
                }
            }
            lores_font_bits[ch][row] = mask;
        }
    }

    lores_font_ready = true;
}

static bool allocate_image_decode_arena(void)
{
    if (image_decode_arena) {
        return true;
    }

    static const size_t expanded_sizes[] = {
        2 * 1024 * 1024,
        1792 * 1024,
        1536 * 1024,
    };
    static const size_t base_sizes[] = {
        1600 * 1024,
        1536 * 1024,
        1280 * 1024,
        1024 * 1024,
        768 * 1024,
        512 * 1024,
    };

    bool expanded = is_memory_expanded();
    const size_t *sizes = expanded ? expanded_sizes : base_sizes;
    size_t count = expanded ? (sizeof(expanded_sizes) / sizeof(expanded_sizes[0])) :
                   (sizeof(base_sizes) / sizeof(base_sizes[0]));

    for (size_t i = 0; i < count; i++) {
        image_decode_arena_size = sizes[i];
        image_decode_arena = malloc(image_decode_arena_size);
        if (image_decode_arena) {
            image_set_decode_arena(image_decode_arena, image_decode_arena_size);
            syslog(LOG_INFO, "ui: image decode arena allocated (%lu bytes)",
                   (unsigned long)image_decode_arena_size);
            return true;
        }
    }

    image_decode_arena_size = 0;
    image_set_decode_arena(NULL, 0);
    return false;
}

void ui_dirty_all(void)
{
    for (int s = 0; s < 2; s++) {
        fb_dirty[s].full = true;
        fb_dirty[s].count = 0;
    }
    view_dirty = true;
}

void ui_dirty_add(int vx, int vy, int vw, int vh)
{
    if (vw <= 0 || vh <= 0) {
        return;
    }
    view_dirty = true;

    for (int s = 0; s < 2; s++) {
        ui_fb_dirty_t *d = &fb_dirty[s];
        if (d->full) {
            continue;
        }

        bool duplicate = false;
        for (int i = 0; i < d->count; i++) {
            ui_rect_t *r = &d->rects[i];
            if (vx >= r->x && vy >= r->y &&
                    vx + vw <= r->x + r->w && vy + vh <= r->y + r->h) {
                duplicate = true;
                break;
            }
            if (r->x >= vx && r->y >= vy &&
                    r->x + r->w <= vx + vw && r->y + r->h <= vy + vh) {
                r->x = vx;
                r->y = vy;
                r->w = vw;
                r->h = vh;
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }

        if (d->count >= UI_MAX_DIRTY_RECTS) {
            d->full = true;
            d->count = 0;
        } else {
            d->rects[d->count].x = vx;
            d->rects[d->count].y = vy;
            d->rects[d->count].w = vw;
            d->rects[d->count].h = vh;
            d->count++;
        }
    }
}

bool ui_dirty_is_view_pending(void)
{
    return view_dirty || cursor_dirty || fb_dirty[0].full || fb_dirty[1].full;
}

static int find_fb_slot(void *buf_addr)
{
    if (fb_slot_addrs[0] == buf_addr) {
        return 0;
    }
    if (fb_slot_addrs[1] == buf_addr) {
        return 1;
    }
    return -1;
}

static int get_fb_slot(void *buf_addr)
{
    if (fb_slot_addrs[0] == buf_addr) {
        return 0;
    }
    if (fb_slot_addrs[1] == buf_addr) {
        return 1;
    }
    if (fb_slot_addrs[0] == NULL) {
        fb_slot_addrs[0] = buf_addr;
        fb_dirty[0].full = true;
        fb_dirty[0].count = 0;
        cursor_save[0].saved = false;
        return 0;
    }
    if (fb_slot_addrs[1] == NULL) {
        fb_slot_addrs[1] = buf_addr;
        fb_dirty[1].full = true;
        fb_dirty[1].count = 0;
        cursor_save[1].saved = false;
        return 1;
    }
    fb_slot_addrs[0] = buf_addr;
    fb_dirty[0].full = true;
    fb_dirty[0].count = 0;
    cursor_save[0].saved = false;
    return 0;
}

static void cursor_restore_slot(surface_t *surf, int slot)
{
    if (!surf || !surf->buffer || slot < 0 || slot > 1 || !cursor_save[slot].saved) {
        return;
    }

    const ui_cursor_save_t *cs = &cursor_save[slot];
    int stride_px = (int)(surf->stride >> 2);
    uint32_t *dst_base = (uint32_t *)surf->buffer;
    const uint32_t *src = cs->pixels;

    for (int row = 0; row < cs->ph; row++) {
        memcpy(&dst_base[(cs->py + row) * stride_px + cs->px], src, (size_t)cs->pw * 4);
        src += cs->pw;
    }
    cursor_save[slot].saved = false;
}

static void cursor_draw_slot(surface_t *surf, int slot)
{
    if (!surf || !surf->buffer || slot < 0 || slot > 1) {
        return;
    }
    if (cursor_suppressed || !mouse_is_visible()) {
        return;
    }

    int mx = 0;
    int my = 0;
    mouse_get_pos(&mx, &my);

    int scale = scr_scale > 0 ? scr_scale : 1;
    if (scale > 2) {
        scale = 2;
    }

    int px = mx * scale;
    int py = my * scale;
    int sw = (int)surf->width;
    int sh = (int)surf->height;
    if (px < 0 || py < 0 || px >= sw || py >= sh) {
        return;
    }

    int pw = MOUSE_CURSOR_W * scale;
    int ph = MOUSE_CURSOR_H * scale;
    if (px + pw > sw) {
        pw = sw - px;
    }
    if (py + ph > sh) {
        ph = sh - py;
    }
    if (pw <= 0 || ph <= 0) {
        return;
    }

    int stride_px = (int)(surf->stride >> 2);
    uint32_t *fb = (uint32_t *)surf->buffer;

    ui_cursor_save_t *cs = &cursor_save[slot];
    cs->px = px;
    cs->py = py;
    cs->pw = pw;
    cs->ph = ph;
    uint32_t *dst = cs->pixels;
    for (int row = 0; row < ph; row++) {
        memcpy(dst, &fb[(py + row) * stride_px + px], (size_t)pw * 4);
        dst += pw;
    }
    cs->saved = true;

    const uint32_t col_outline = UI_RGBA(12, 16, 24, 255);
    const uint32_t col_fill = UI_RGBA(248, 250, 255, 255);

    for (int by = 0; by < MOUSE_CURSOR_H; by++) {
        const char *line = mouse_cursor_bmp[by];
        for (int bx = 0; bx < MOUSE_CURSOR_W; bx++) {
            char c = line[bx];
            if (c == '.') {
                continue;
            }
            uint32_t col = (c == 'X') ? col_outline : col_fill;
            int dy0 = py + by * scale;
            int dx0 = px + bx * scale;
            for (int sy = 0; sy < scale; sy++) {
                int y = dy0 + sy;
                if (y >= sh) {
                    break;
                }
                uint32_t *row_ptr = &fb[y * stride_px];
                for (int sx = 0; sx < scale; sx++) {
                    int x = dx0 + sx;
                    if (x >= sw) {
                        break;
                    }
                    row_ptr[x] = col;
                }
            }
        }
    }
}

bool ui_init(bool is_hires)
{
    if (!is_memory_expanded()) {
        is_hires = false;
    }

    ui_hires_mode = is_hires;
    fb_slot_addrs[0] = NULL;
    fb_slot_addrs[1] = NULL;
    cursor_save[0].saved = false;
    cursor_save[1].saved = false;
    cursor_last_visible = false;
    cursor_dirty = false;
    ui_dirty_all();

    int max_width = is_hires ? 640 : 320;
    int max_height = is_hires ? 480 : 240;

    allocate_image_decode_arena();

    bg_img_buffer_size = sizeof(sprite_t) + (size_t)max_width * max_height * 4;
    bg_img_buffer = malloc(bg_img_buffer_size);
    if (!bg_img_buffer) {
        syslog(LOG_ERR, "ui: cannot allocate background buffer");
    }

    display_init(is_hires ? RESOLUTION_640x480 : RESOLUTION_320x240,
                 DEPTH_32_BPP, 2, GAMMA_NONE, FILTERS_RESAMPLE);

    if (is_hires) {
        build_hires_font_cache();
        scr_scale = 2;
    } else {
        build_lores_font_cache();
        scr_scale = 1;
    }

    scr_width = display_get_width();
    scr_height = display_get_height();
    mouse_init();
    ui_screensaver_reset();
    syslog(LOG_INFO, "ui: display %dx%d scale=%d", scr_width, scr_height, scr_scale);
    return bg_img_buffer != NULL;
}

bool ui_is_hires(void)
{
    return ui_hires_mode;
}

int ui_scale(void)
{
    return scr_scale;
}

int ui_width(void)
{
    return scr_width;
}

int ui_height(void)
{
    return scr_height;
}

bool ui_ensure_image_arena(void)
{
    if (image_decode_arena) {
        image_set_decode_arena(image_decode_arena, image_decode_arena_size);
        return true;
    }
    return allocate_image_decode_arena();
}

void ui_bg_reload(void)
{
    bg_img = NULL;
    ui_dirty_all();

    if (!bg_img_buffer || !romfs_mgr_is_ready()) {
        return;
    }

    const char *cfg_bg = config_get()->background;
    if (strcasecmp(cfg_bg, "none") == 0) {
        syslog(LOG_INFO, "ui: background disabled by config");
        return;
    }

    if (!ui_ensure_image_arena()) {
        return;
    }

    const char *path = (cfg_bg[0] != '\0') ? cfg_bg : "/background.jpg";
    if (image_load_into(path, scr_width, scr_height, bg_img_buffer, bg_img_buffer_size)) {
        bg_img = bg_img_buffer;
        syslog(LOG_INFO, "ui: loaded background '%s'", path);
    } else if (cfg_bg[0] != '\0' && strcmp(cfg_bg, "/background.jpg") != 0) {
        syslog(LOG_INFO, "ui: custom background '%s' failed, trying /background.jpg", cfg_bg);
        if (image_load_into("/background.jpg", scr_width, scr_height, bg_img_buffer, bg_img_buffer_size)) {
            bg_img = bg_img_buffer;
        }
    }
}

bool ui_bg_load_temp(const char *image_path)
{
    bg_img = NULL;
    ui_dirty_all();

    if (!image_path || image_path[0] == '\0' || !bg_img_buffer || !romfs_mgr_is_ready()) {
        return false;
    }
    if (!ui_ensure_image_arena()) {
        return false;
    }

    if (image_load_into(image_path, scr_width, scr_height, bg_img_buffer, bg_img_buffer_size)) {
        bg_img = bg_img_buffer;
        return true;
    }
    return false;
}

bool ui_bg_is_loaded(void)
{
    return bg_img != NULL;
}

display_context_t ui_surface_begin_cached(display_context_t raw_disp, surface_t *cached_out)
{
    *cached_out = *raw_disp;
    cached_out->buffer = CachedAddr(raw_disp->buffer);
    int slot = find_fb_slot(raw_disp->buffer);
    if (slot >= 0) {
        cursor_restore_slot(cached_out, slot);
    }
    return cached_out;
}

void ui_surface_show_cached(display_context_t raw_disp, const surface_t *cached_surf)
{
    if (!raw_disp) {
        return;
    }
    if (cached_surf) {
        int slot = get_fb_slot(raw_disp->buffer);
        cursor_draw_slot((surface_t *)cached_surf, slot);
    }
    cursor_dirty = false;
    data_cache_writeback_invalidate_all();
    display_show(raw_disp);
}

static inline uint32_t blend_px_swar(uint32_t dst, uint32_t inv_a, uint64_t fg_pre16)
{
    uint64_t bg = ((uint64_t)(dst >> 24) << 32) |
                  ((uint64_t)((dst >> 16) & 0xff) << 16) |
                  ((uint64_t)((dst >> 8) & 0xff));
    uint64_t res = ((bg * inv_a) >> 8) + fg_pre16;
    return ((uint32_t)(res >> 32) << 24) |
           (((uint32_t)res & 0x00ff0000)) |
           (((uint32_t)res & 0xff) << 8) | 0xff;
}

static void fast_blend_row(uint32_t *dst, const uint32_t *src, int pw, uint32_t color)
{
    uint32_t a = color & 0xff;
    if (a == 0) {
        if (dst != src) {
            memcpy(dst, src, (size_t)pw * 4);
        }
        return;
    }

    uint32_t r = (color >> 24) & 0xff;
    uint32_t g = (color >> 16) & 0xff;
    uint32_t b = (color >> 8) & 0xff;

    if (a >= 250) {
        uint32_t solid = color | 0xff;
        uint64_t solid64 = ((uint64_t)solid << 32) | solid;
        int rem = pw;
        if (((uintptr_t)dst & 7) && rem > 0) {
            *dst++ = solid;
            rem--;
        }
        uint64_t *d64 = (uint64_t *)dst;
        while (rem >= 8) {
            d64[0] = solid64;
            d64[1] = solid64;
            d64[2] = solid64;
            d64[3] = solid64;
            d64 += 4;
            rem -= 8;
        }
        while (rem >= 2) {
            *d64++ = solid64;
            rem -= 2;
        }
        dst = (uint32_t *)d64;
        if (rem > 0) {
            *dst = solid;
        }
        return;
    }

    if (a == 128) {
        uint32_t fg = ((r >> 1) << 24) | ((g >> 1) << 16) | ((b >> 1) << 8) | 0xff;
        uint64_t fg64 = ((uint64_t)fg << 32) | fg;
        const uint64_t mask64 = 0x7f7f7f007f7f7f00ull;
        int rem = pw;
        if ((((uintptr_t)dst & 7) == ((uintptr_t)src & 7))) {
            if (((uintptr_t)dst & 7) && rem > 0) {
                *dst++ = ((*src++ >> 1) & 0x7f7f7f00) + fg;
                rem--;
            }
            uint64_t *d64 = (uint64_t *)dst;
            const uint64_t *s64 = (const uint64_t *)src;
            while (rem >= 8) {
                d64[0] = ((s64[0] >> 1) & mask64) + fg64;
                d64[1] = ((s64[1] >> 1) & mask64) + fg64;
                d64[2] = ((s64[2] >> 1) & mask64) + fg64;
                d64[3] = ((s64[3] >> 1) & mask64) + fg64;
                d64 += 4;
                s64 += 4;
                rem -= 8;
            }
            while (rem >= 2) {
                *d64++ = ((*s64++ >> 1) & mask64) + fg64;
                rem -= 2;
            }
            dst = (uint32_t *)d64;
            src = (const uint32_t *)s64;
        }
        while (rem-- > 0) {
            *dst++ = ((*src++ >> 1) & 0x7f7f7f00) + fg;
        }
        return;
    }

    uint32_t inv_a = 255 - a;
    uint64_t fg_pre16 = (((uint64_t)((r * a) >> 8)) << 32) |
                        (((uint64_t)((g * a) >> 8)) << 16) |
                        ((uint64_t)((b * a) >> 8));
    int rem = pw;
    while (rem >= 4) {
        dst[0] = blend_px_swar(src[0], inv_a, fg_pre16);
        dst[1] = blend_px_swar(src[1], inv_a, fg_pre16);
        dst[2] = blend_px_swar(src[2], inv_a, fg_pre16);
        dst[3] = blend_px_swar(src[3], inv_a, fg_pre16);
        dst += 4;
        src += 4;
        rem -= 4;
    }
    while (rem-- > 0) {
        *dst++ = blend_px_swar(*src++, inv_a, fg_pre16);
    }
}

static void fast_fill_rect32(display_context_t disp, int px, int py, int pw, int ph, uint32_t color)
{
    if (!disp || surface_get_format(disp) != FMT_RGBA32) {
        return;
    }

    if (px < 0) {
        pw += px;
        px = 0;
    }
    if (py < 0) {
        ph += py;
        py = 0;
    }
    if (px + pw > disp->width) {
        pw = disp->width - px;
    }
    if (py + ph > disp->height) {
        ph = disp->height - py;
    }
    if (pw <= 0 || ph <= 0 || (color & 0xff) == 0) {
        return;
    }

    uint8_t *row_bytes = (uint8_t *)disp->buffer + (size_t)py * disp->stride + (size_t)px * 4;
    size_t stride = disp->stride;

    for (int y = 0; y < ph; y++) {
        uint32_t *p = (uint32_t *)row_bytes;
        fast_blend_row(p, p, pw, color);
        row_bytes += stride;
    }
}

static void copy_bg_rect(display_context_t disp, int px, int py, int pw, int ph)
{
    if (!disp || pw <= 0 || ph <= 0) {
        return;
    }
    if (px < 0) {
        pw += px;
        px = 0;
    }
    if (py < 0) {
        ph += py;
        py = 0;
    }
    if (px + pw > disp->width) {
        pw = disp->width - px;
    }
    if (py + ph > disp->height) {
        ph = disp->height - py;
    }
    if (pw <= 0 || ph <= 0) {
        return;
    }

    if (bg_img && bg_img->width == disp->width && bg_img->height == disp->height &&
            surface_get_format(disp) == FMT_RGBA32) {
        size_t bg_stride = (size_t)bg_img->width * 4;
        const uint8_t *src = (const uint8_t *)bg_img->data + (size_t)py * bg_stride + (size_t)px * 4;
        uint8_t *dst = (uint8_t *)disp->buffer + (size_t)py * disp->stride + (size_t)px * 4;
        size_t copy_bytes = (size_t)pw * 4;
        for (int y = 0; y < ph; y++) {
            memcpy(dst, src, copy_bytes);
            src += bg_stride;
            dst += disp->stride;
        }
    } else {
        fast_fill_rect32(disp, px, py, pw, ph, UI_COL_SCREEN_BG);
    }
}

void ui_draw_bg(display_context_t disp)
{
    if (!disp) {
        return;
    }
    copy_bg_rect(disp, 0, 0, disp->width, disp->height);
}

void ui_blend_bg_rect(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t overlay_color)
{
    if (!disp || surface_get_format(disp) != FMT_RGBA32) {
        return;
    }

    int rx = vx * scr_scale;
    int ry = vy * scr_scale;
    int rw = vw * scr_scale;
    int rh = vh * scr_scale;
    if (rx < 0) {
        rw += rx;
        rx = 0;
    }
    if (ry < 0) {
        rh += ry;
        ry = 0;
    }
    if (rx + rw > disp->width) {
        rw = disp->width - rx;
    }
    if (ry + rh > disp->height) {
        rh = disp->height - ry;
    }
    if (rw <= 0 || rh <= 0) {
        return;
    }

    if (bg_img && bg_img->width == disp->width && bg_img->height == disp->height) {
        size_t bg_stride = (size_t)bg_img->width * 4;
        const uint8_t *src = (const uint8_t *)bg_img->data + (size_t)ry * bg_stride + (size_t)rx * 4;
        uint8_t *dst = (uint8_t *)disp->buffer + (size_t)ry * disp->stride + (size_t)rx * 4;
        for (int y = 0; y < rh; y++) {
            fast_blend_row((uint32_t *)dst, (const uint32_t *)src, rw, overlay_color);
            src += bg_stride;
            dst += disp->stride;
        }
    } else {
        uint32_t a = overlay_color & 0xff;
        uint32_t solid_bg = UI_COL_SCREEN_BG;
        if (a > 0) {
            if (a >= 250) {
                solid_bg = overlay_color | 0xff;
            } else {
                uint32_t inv_a = 255 - a;
                uint32_t r = (overlay_color >> 24) & 0xff;
                uint32_t g = (overlay_color >> 16) & 0xff;
                uint32_t b = (overlay_color >> 8) & 0xff;
                uint64_t fg_pre16 = (((uint64_t)((r * a) >> 8)) << 32) |
                                    (((uint64_t)((g * a) >> 8)) << 16) |
                                    ((uint64_t)((b * a) >> 8));
                solid_bg = blend_px_swar(UI_COL_SCREEN_BG, inv_a, fg_pre16);
            }
        }
        fast_fill_rect32(disp, rx, ry, rw, rh, solid_bg);
    }
}

void ui_draw_bg_around_and_blend(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t overlay_color)
{
    if (!disp || surface_get_format(disp) != FMT_RGBA32) {
        return;
    }

    int rx = vx * scr_scale;
    int ry = vy * scr_scale;
    int rw = vw * scr_scale;
    int rh = vh * scr_scale;
    if (rx < 0) {
        rw += rx;
        rx = 0;
    }
    if (ry < 0) {
        rh += ry;
        ry = 0;
    }
    if (rx + rw > disp->width) {
        rw = disp->width - rx;
    }
    if (ry + rh > disp->height) {
        rh = disp->height - ry;
    }

    copy_bg_rect(disp, 0, 0, disp->width, ry);
    copy_bg_rect(disp, 0, ry + rh, disp->width, disp->height - (ry + rh));
    copy_bg_rect(disp, 0, ry, rx, rh);
    copy_bg_rect(disp, rx + rw, ry, disp->width - (rx + rw), rh);

    ui_blend_bg_rect(disp, vx, vy, vw, vh, overlay_color);
}

void ui_stabilize_surface(display_context_t disp)
{
    if (!disp || disp->height <= 240 || surface_get_format(disp) != FMT_RGBA32) {
        return;
    }

    uint8_t *buffer = disp->buffer;
    for (int y = 0; y + 1 < disp->height; y += 2) {
        memmove(buffer + (size_t)(y + 1) * disp->stride,
                buffer + (size_t)y * disp->stride, disp->stride);
    }
}

static void show_usb_splash_frame(display_context_t disp)
{
    int slot = find_fb_slot(disp->buffer);
    if (slot >= 0) {
        cursor_save[slot].saved = false;
    }
    usb_mgr_draw_splash(disp, scr_width, scr_height);
    ui_stabilize_surface(disp);
    display_show(disp);
    usb_mgr_service_spi();
    ui_dirty_all();
}

void ui_screensaver_reset(void)
{
    ss_last_tick = TICKS_READ();
    ss_tick_valid = true;
    ss_idle_ms = 0;
    ss_rem_ticks = 0;
}

static void screensaver_advance_idle(uint32_t now)
{
    if (!ss_tick_valid) {
        ss_last_tick = now;
        ss_tick_valid = true;
        return;
    }

    uint32_t delta = (uint32_t)(now - ss_last_tick);
    ss_last_tick = now;

    uint32_t ticks_per_ms = TICKS_FROM_MS(1);
    uint64_t total = (uint64_t)ss_rem_ticks + delta;
    uint32_t add_ms = (uint32_t)(total / ticks_per_ms);
    ss_rem_ticks = (uint32_t)(total % ticks_per_ms);
    if (ss_idle_ms <= UINT32_MAX - add_ms) {
        ss_idle_ms += add_ms;
    } else {
        ss_idle_ms = UINT32_MAX;
    }
}

static bool screensaver_check_stick_delta(int port, int8_t sx, int8_t sy)
{
    if (!ss_stick_valid[port]) {
        ss_prev_sx[port] = sx;
        ss_prev_sy[port] = sy;
        ss_stick_valid[port] = true;
        return false;
    }

    int dx = (int)sx - (int)ss_prev_sx[port];
    int dy = (int)sy - (int)ss_prev_sy[port];
    if (dx < 0) {
        dx = -dx;
    }
    if (dy < 0) {
        dy = -dy;
    }
    if (dx >= UI_SCREENSAVER_STICK_THRESH || dy >= UI_SCREENSAVER_STICK_THRESH) {
        ss_prev_sx[port] = sx;
        ss_prev_sy[port] = sy;
        return true;
    }
    return false;
}

static bool check_joypad_activity_normal(void)
{
    bool active = false;
    for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
        if (!joypad_is_connected((joypad_port_t)p)) {
            ss_stick_valid[p] = false;
            continue;
        }
        if (joypad_get_style((joypad_port_t)p) == JOYPAD_STYLE_MOUSE) {
            ss_stick_valid[p] = false;
            continue;
        }
        joypad_inputs_t ji = joypad_get_inputs((joypad_port_t)p);
        if (ji.btn.raw != 0) {
            active = true;
        }
        if (screensaver_check_stick_delta(p, ji.stick_x, ji.stick_y)) {
            active = true;
        }
    }
    if (keyboard_any_pressed() || mouse_any_activity()) {
        active = true;
    }
    return active;
}

/* Direct SI/Joybus poll used when VI is turned off (VBlank interrupts paused) */
static bool poll_port_joybus_activity(int port)
{
    bool is_gcn = joypad_is_connected((joypad_port_t)port) &&
                  (joypad_get_style((joypad_port_t)port) == JOYPAD_STYLE_GCN);

    uint8_t input[JOYBUS_BLOCK_SIZE] = { 0 };
    uint8_t output[JOYBUS_BLOCK_SIZE] = { 0 };
    size_t i = (size_t)port;

    if (is_gcn) {
        input[i++] = 3;
        input[i++] = 8;
        input[i++] = 0x40;
        input[i++] = 0x03;
        input[i++] = 0x00;
        size_t recv_off = i;
        i += 8;
        input[i] = 0xFE;
        input[JOYBUS_BLOCK_SIZE - 1] = 0x01;

        joybus_exec(input, output);
        if (output[port + 1] & 0xC0) {
            ss_stick_valid[port] = false;
            return false;
        }
        bool btn_pressed = ((output[recv_off] & 0x1F) != 0) ||
                           ((output[recv_off + 1] & 0x7F) != 0);
        int8_t sx = (int8_t)((int)output[recv_off + 2] - 128);
        int8_t sy = (int8_t)((int)output[recv_off + 3] - 128);
        bool stick_moved = screensaver_check_stick_delta(port, sx, sy);
        return btn_pressed || stick_moved;
    }

    input[i++] = 1;
    input[i++] = 4;
    input[i++] = 0x01;
    size_t recv_off = i;
    i += 4;
    input[i] = 0xFE;
    input[JOYBUS_BLOCK_SIZE - 1] = 0x01;

    joybus_exec(input, output);
    if (output[port + 1] & 0xC0) {
        ss_stick_valid[port] = false;
        return false;
    }

    uint16_t btns = ((uint16_t)output[recv_off] << 8) | output[recv_off + 1];
    int8_t sx = (int8_t)output[recv_off + 2];
    int8_t sy = (int8_t)output[recv_off + 3];
    if (joypad_get_style((joypad_port_t)port) == JOYPAD_STYLE_MOUSE) {
        return (btns != 0) || (sx != 0) || (sy != 0);
    }
    bool stick_moved = screensaver_check_stick_delta(port, sx, sy);
    return (btns != 0) || stick_moved;
}

static bool check_joypad_activity_joybus(void)
{
    bool active = false;
    keyboard_poll();
    if (keyboard_any_pressed()) {
        active = true;
    }
    for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
        if (joybus_get_identifier(p, NULL) == JOYBUS_IDENTIFIER_N64_RANDNET_KEYBOARD) {
            ss_stick_valid[p] = false;
            continue;
        }
        if (p != 0 && !joypad_is_connected((joypad_port_t)p)) {
            ss_stick_valid[p] = false;
            continue;
        }
        if (poll_port_joybus_activity(p)) {
            active = true;
        }
    }
    return active;
}

static void screensaver_blank_vblank_cb(void *arg)
{
    (void)arg;
    vi_blank(true);
}

static void run_screensaver_sleep(config_ss_mode_t mode)
{
    syslog(LOG_INFO, "ui: screensaver enter (%s)", config_screensaver_mode_label(mode));

    uint32_t saved_vi_ctrl = 0;
    uint32_t saved_vi_intr = 2;
    if (mode == CONFIG_SS_BLACK) {
        /* Register after display's vblank handler so blank_mode stays active
         * even though __display_callback calls vi_show() every vblank. */
        vi_install_vblank_handler(screensaver_blank_vblank_cb, NULL);
        vi_blank(true);
        vi_wait_vblank();
    } else {
        /* Wait for vblank so pending display writes settle, then turn off only
         * VI_CTRL (TYPE=0: no data, no sync) while preserving all timing and
         * interrupt registers so VI resumes cleanly without a hardware crash. */
        vi_wait_vblank();
        disable_interrupts();
        saved_vi_ctrl = *VI_CTRL;
        saved_vi_intr = *VI_V_INTR;
        if (saved_vi_intr == 0) {
            saved_vi_intr = 2;
        }
        *VI_CTRL = 0;
        *VI_V_CURRENT = 0;
        enable_interrupts();
    }

    uint32_t poll_tick = TICKS_READ();
    uint32_t poll_interval = TICKS_FROM_MS(UI_SCREENSAVER_SLEEP_POLL_MS);
    bool woke_by_input = false;

    while (1) {
        usb_mgr_poll_state();
        if (usb_mgr_is_display_active() || usb_mgr_reload_pending()) {
            break;
        }

        if ((uint32_t)(TICKS_READ() - poll_tick) >= poll_interval) {
            poll_tick = TICKS_READ();
            if (mode == CONFIG_SS_BLACK) {
                joypad_poll();
                keyboard_poll();
                mouse_poll();
                if (check_joypad_activity_normal()) {
                    woke_by_input = true;
                    break;
                }
            } else {
                if (check_joypad_activity_joybus()) {
                    woke_by_input = true;
                    break;
                }
            }
        }
    }

    if (mode == CONFIG_SS_BLACK) {
        vi_uninstall_vblank_handler(screensaver_blank_vblank_cb, NULL);
        vi_blank(false);
        vi_wait_vblank();
    } else {
        disable_interrupts();
        *VI_V_CURRENT = 0;
        *VI_V_INTR = saved_vi_intr;
        *VI_CTRL = saved_vi_ctrl;
        enable_interrupts();
        vi_wait_vblank();
        vi_wait_vblank();
        joypad_poll();
    }

    syslog(LOG_INFO, "ui: screensaver exit (%s)", woke_by_input ? "input" : "usb");

    repeat_active = false;
    repeat_count = 0;
    if (woke_by_input) {
        ss_wake_suppress = true;
        keyboard_clear_events();
        mouse_clear_edges();
    }

    ui_screensaver_reset();
    ui_dirty_all();
}

static joypad_port_t find_gamepad_port(void)
{
    for (int p = 0; p < JOYPAD_PORT_COUNT; p++) {
        if (joypad_is_connected((joypad_port_t)p) &&
                joypad_get_style((joypad_port_t)p) != JOYPAD_STYLE_MOUSE) {
            return (joypad_port_t)p;
        }
    }
    return JOYPAD_PORT_1;
}

static void sync_cursor_dirty(void)
{
    bool cur_vis = mouse_is_visible();
    int cur_mx = 0;
    int cur_my = 0;
    mouse_get_pos(&cur_mx, &cur_my);
    if (cur_vis != cursor_last_visible ||
            (cur_vis && (cur_mx != cursor_last_x || cur_my != cursor_last_y))) {
        cursor_last_visible = cur_vis;
        cursor_last_x = cur_mx;
        cursor_last_y = cur_my;
        cursor_dirty = true;
    }
}

static void poll_ui_input(ui_input_t *in)
{
    memset(in, 0, sizeof(*in));

    joypad_poll();
    keyboard_poll();
    mouse_poll();

    joypad_port_t pad_port = find_gamepad_port();
    bool pad_is_mouse = joypad_is_connected(pad_port) &&
                        (joypad_get_style(pad_port) == JOYPAD_STYLE_MOUSE);

    if (ss_wake_suppress) {
        joypad_buttons_t held_now = pad_is_mouse ? (joypad_buttons_t){ 0 } : joypad_get_buttons_held(pad_port);
        joypad_buttons_t cur_now = pad_is_mouse ? (joypad_buttons_t){ 0 } : joypad_get_buttons(pad_port);
        mouse_state_t ms_now;
        mouse_get_state(&ms_now);
        keyboard_clear_events();
        mouse_clear_edges();
        if (held_now.raw == 0 && cur_now.raw == 0 &&
                !keyboard_any_pressed() &&
                !ms_now.left_down && !ms_now.right_down && !ms_now.middle_down) {
            ss_wake_suppress = false;
        }
        repeat_active = false;
        repeat_count = 0;
        sync_cursor_dirty();
        return;
    }

    if (!pad_is_mouse) {
        in->pressed = joypad_get_buttons_pressed(pad_port);
        in->held = joypad_get_buttons_held(pad_port);
    }

    bool any_pressed = in->pressed.d_up || in->pressed.d_down ||
                       in->pressed.d_left || in->pressed.d_right ||
                       in->pressed.l || in->pressed.r;
    bool any_held = in->held.d_up || in->held.d_down ||
                    in->held.d_left || in->held.d_right ||
                    in->held.l || in->held.r;

    uint32_t now = TICKS_READ();
    bool repeat_fire = false;

    if (any_pressed) {
        repeat_active = true;
        repeat_start_tick = now;
        repeat_next_tick = now + TICKS_FROM_MS(UI_REPEAT_INITIAL_MS);
        repeat_count = 0;
        in->nav_hold_ms = 0;
        in->nav_repeat_count = 0;
    } else if (any_held) {
        if (!repeat_active) {
            repeat_active = true;
            repeat_start_tick = now;
            repeat_next_tick = now + TICKS_FROM_MS(UI_REPEAT_INITIAL_MS);
            repeat_count = 0;
        } else if (!TICKS_BEFORE(now, repeat_next_tick)) {
            repeat_fire = true;
            repeat_count++;
            repeat_next_tick = now + TICKS_FROM_MS(UI_REPEAT_RATE_MS);
            in->nav_hold_ms = (uint32_t)(TICKS_DISTANCE(repeat_start_tick, now) / TICKS_FROM_MS(1));
            in->nav_repeat_count = repeat_count;
        }
    } else {
        repeat_active = false;
        repeat_count = 0;
    }

    in->nav_up = in->pressed.d_up || (repeat_fire && in->held.d_up);
    in->nav_down = in->pressed.d_down || (repeat_fire && in->held.d_down);
    in->nav_left = in->pressed.d_left || (repeat_fire && in->held.d_left);
    in->nav_right = in->pressed.d_right || (repeat_fire && in->held.d_right);
    in->nav_page_up = in->pressed.l || (repeat_fire && in->held.l);
    in->nav_page_down = in->pressed.r || (repeat_fire && in->held.r);

    if (keyboard_poll_event(&in->kbd)) {
        switch (in->kbd.key) {
        case KBD_KEY_UP:
            in->nav_up = true;
            if (!in->kbd.repeat) {
                in->pressed.d_up = 1;
            }
            break;
        case KBD_KEY_DOWN:
            in->nav_down = true;
            if (!in->kbd.repeat) {
                in->pressed.d_down = 1;
            }
            break;
        case KBD_KEY_LEFT:
            in->nav_left = true;
            if (!in->kbd.repeat) {
                in->pressed.d_left = 1;
            }
            break;
        case KBD_KEY_RIGHT:
            in->nav_right = true;
            if (!in->kbd.repeat) {
                in->pressed.d_right = 1;
            }
            break;
        case KBD_KEY_PGUP:
        case KBD_KEY_F3:
            in->nav_page_up = true;
            if (!in->kbd.repeat) {
                in->pressed.l = 1;
            }
            break;
        case KBD_KEY_PGDN:
        case KBD_KEY_F4:
            in->nav_page_down = true;
            if (!in->kbd.repeat) {
                in->pressed.r = 1;
            }
            break;
        case KBD_KEY_ENTER:
            in->pressed.a = 1;
            break;
        case KBD_KEY_ESC:
        case KBD_KEY_BACKSPACE:
            in->pressed.b = 1;
            break;
        case KBD_KEY_TAB:
        case KBD_KEY_F2:
            in->pressed.start = 1;
            break;
        case KBD_KEY_F1:
            in->pressed.c_up = 1;
            break;
        case KBD_KEY_F10:
            in->pressed.z = 1;
            break;
        case KBD_KEY_F5:
            in->pressed.c_left = 1;
            break;
        default:
            break;
        }
        mouse_hide();
    }

    mouse_get_state(&in->mouse);
    if (in->mouse.wheel > 0) {
        in->nav_up = true;
    } else if (in->mouse.wheel < 0) {
        in->nav_down = true;
    }
    sync_cursor_dirty();
}

bool ui_point_in_rect(int px, int py, int rx, int ry, int rw, int rh)
{
    return px >= rx && py >= ry && px < (rx + rw) && py < (ry + rh);
}

int ui_accel_step(const ui_input_t *in)
{
    if (!in || in->nav_repeat_count <= 0) {
        return 1;
    }
    if (in->nav_hold_ms >= 1500) {
        return 5;
    }
    if (in->nav_hold_ms >= 900) {
        return 3;
    }
    return 1;
}

static bool service_usb_blocking(void)
{
    bool did_any_reload = false;

    while (1) {
        usb_mgr_poll_state();

        if (usb_mgr_is_display_active()) {
            if (!usb_mgr_splash_drawn()) {
                display_context_t splash_disp = display_get();
                show_usb_splash_frame(splash_disp);
            } else {
                usb_mgr_service_spi();
            }
            continue;
        }

        if (usb_mgr_reload_pending()) {
            display_context_t raw_disp = display_get();
            usb_mgr_poll_state();
            if (usb_mgr_is_display_active()) {
                show_usb_splash_frame(raw_disp);
                continue;
            }

            bool did_reload = false;
            const char *msg = usb_mgr_reload_step(&did_reload);
            if (msg) {
                surface_t cached;
                display_context_t disp = ui_surface_begin_cached(raw_disp, &cached);
                ui_draw_bg(disp);
                ui_draw_frame(disp, 48, 98, 224, 44, UI_COL_WIN_BG, UI_COL_WIN_BORDER);
                ui_draw_text_centered(disp, 48, 224, 116, msg, UI_COL_TEXT);
                cursor_suppressed = true;
                ui_surface_show_cached(raw_disp, &cached);
                cursor_suppressed = false;
                ui_dirty_all();

                if (did_reload) {
                    const manager_config_t *cfg = config_get();
                    config_apply_led(cfg->led_r, cfg->led_g, cfg->led_b);
                    if (config_effective_hires() != ui_hires_mode) {
                        rom_loader_reboot_manager();
                    }
                    ui_bg_reload();
                    did_any_reload = true;
                }
                continue;
            }
        }

        break;
    }

    return did_any_reload;
}

void ui_poll_events(ui_input_t *input_out, bool *romfs_reloaded_out)
{
    bool reloaded = service_usb_blocking();
    if (reloaded) {
        ui_screensaver_reset();
    }
    if (romfs_reloaded_out) {
        *romfs_reloaded_out = reloaded;
    }

    /* Pace idle polling to ~160 Hz so we don't spam SI bus when nothing is rendering */
    uint32_t min_interval = TICKS_FROM_MS(UI_IDLE_POLL_MS);
    while (TICKS_DISTANCE(last_poll_tick, TICKS_READ()) < min_interval) {
        usb_mgr_poll_state();
        if (usb_mgr_is_display_active() || usb_mgr_reload_pending()) {
            bool usb_rel = service_usb_blocking();
            ui_screensaver_reset();
            if (usb_rel && romfs_reloaded_out) {
                *romfs_reloaded_out = true;
            }
            break;
        }
    }
    last_poll_tick = TICKS_READ();

    if (input_out) {
        poll_ui_input(input_out);
    } else {
        joypad_poll();
        keyboard_poll();
        mouse_poll();
        keyboard_clear_events();
        mouse_clear_edges();
        sync_cursor_dirty();
    }

    uint16_t ss_min = config_get()->screensaver_min;
    if (ss_min == 0) {
        ui_screensaver_reset();
        return;
    }

    if (check_joypad_activity_normal()) {
        ui_screensaver_reset();
        return;
    }

    screensaver_advance_idle(TICKS_READ());
    if (ss_idle_ms >= (uint32_t)ss_min * 60000) {
        run_screensaver_sleep(config_get()->screensaver_mode);
        if (input_out) {
            memset(input_out, 0, sizeof(*input_out));
        }
        if (service_usb_blocking()) {
            ui_screensaver_reset();
            if (romfs_reloaded_out) {
                *romfs_reloaded_out = true;
            }
        }
    }
}

bool ui_render_begin(ui_frame_t *frame)
{
    memset(frame, 0, sizeof(*frame));

    display_context_t raw_disp = display_get();
    usb_mgr_poll_state();
    if (usb_mgr_is_display_active()) {
        show_usb_splash_frame(raw_disp);
        return false;
    }

    int slot = get_fb_slot(raw_disp->buffer);
    frame->raw_disp = raw_disp;
    frame->disp = ui_surface_begin_cached(raw_disp, &frame->cached_surf);
    frame->full_redraw = fb_dirty[slot].full;
    frame->dirty_count = fb_dirty[slot].count;
    if (frame->dirty_count > 0) {
        memcpy(frame->dirty_rects, fb_dirty[slot].rects,
               (size_t)frame->dirty_count * sizeof(ui_rect_t));
    }

    fb_dirty[slot].full = false;
    fb_dirty[slot].count = 0;
    view_dirty = false;
    return true;
}

bool ui_render_rect_dirty(const ui_frame_t *frame, int vx, int vy, int vw, int vh)
{
    if (!frame) {
        return true;
    }
    if (frame->full_redraw) {
        return true;
    }
    int x1 = vx + vw;
    int y1 = vy + vh;
    for (int i = 0; i < frame->dirty_count; i++) {
        const ui_rect_t *r = &frame->dirty_rects[i];
        if (vx < r->x + r->w && x1 > r->x && vy < r->y + r->h && y1 > r->y) {
            return true;
        }
    }
    return false;
}

void ui_render_end(ui_frame_t *frame)
{
    if (!frame || !frame->raw_disp) {
        return;
    }
    ui_surface_show_cached(frame->raw_disp, &frame->cached_surf);
    frame->disp = 0;
    frame->raw_disp = 0;
}

bool ui_frame_begin_ex(ui_frame_t *frame, bool draw_bg)
{
    memset(frame, 0, sizeof(*frame));
    bool reloaded = service_usb_blocking();
    frame->romfs_reloaded = reloaded;

    while (1) {
        display_context_t raw_disp = display_get();
        usb_mgr_poll_state();
        if (usb_mgr_is_display_active()) {
            show_usb_splash_frame(raw_disp);
            if (service_usb_blocking()) {
                frame->romfs_reloaded = true;
            }
            continue;
        }

        frame->raw_disp = raw_disp;
        frame->disp = ui_surface_begin_cached(raw_disp, &frame->cached_surf);
        frame->full_redraw = true;
        ui_dirty_all();
        if (draw_bg) {
            ui_draw_bg(frame->disp);
        }
        poll_ui_input(&frame->input);
        return true;
    }
}

bool ui_frame_begin(ui_frame_t *frame)
{
    return ui_frame_begin_ex(frame, true);
}

void ui_frame_end(ui_frame_t *frame)
{
    ui_render_end(frame);
}

void ui_draw_box(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t color)
{
    if (!disp || vw <= 0 || vh <= 0) {
        return;
    }
    fast_fill_rect32(disp, vx * scr_scale, vy * scr_scale, vw * scr_scale, vh * scr_scale, color);
}

void ui_draw_frame(display_context_t disp, int vx, int vy, int vw, int vh, uint32_t bg, uint32_t border)
{
    if ((bg & 0xff) > 0) {
        ui_draw_box(disp, vx + vw, vy + 2, 2, vh, UI_COL_WIN_SHADOW);
        ui_draw_box(disp, vx + 2, vy + vh, vw - 2, 2, UI_COL_WIN_SHADOW);
        ui_draw_box(disp, vx, vy, vw, vh, bg);
    }

    ui_draw_box(disp, vx, vy, vw, 1, border);
    ui_draw_box(disp, vx, vy + vh - 1, vw, 1, border);
    ui_draw_box(disp, vx, vy + 1, 1, vh - 2, border);
    ui_draw_box(disp, vx + vw - 1, vy + 1, 1, vh - 2, border);
}

static void draw_hires_text_clipped_px(display_context_t disp, int px, int py,
                                       int clip_x0, int clip_y0, int clip_x1, int clip_y1,
                                       const char *text, uint32_t fg)
{
    if (!disp || !text || !hires_font_ready || surface_get_format(disp) != FMT_RGBA32) {
        return;
    }

    if (clip_x0 < 0) {
        clip_x0 = 0;
    }
    if (clip_y0 < 0) {
        clip_y0 = 0;
    }
    if (clip_x1 > disp->width) {
        clip_x1 = disp->width;
    }
    if (clip_y1 > disp->height) {
        clip_y1 = disp->height;
    }
    if (clip_x0 >= clip_x1 || clip_y0 >= clip_y1) {
        return;
    }

    uint32_t color = fg | 0xff;
    int y_start = (py < clip_y0) ? (clip_y0 - py) : 0;
    int y_end = (py + 16 > clip_y1) ? (clip_y1 - py) : 16;
    if (y_start >= y_end) {
        return;
    }

    uint8_t *base = (uint8_t *)disp->buffer;
    size_t stride = disp->stride;

    int cx = px;
    for (const unsigned char *s = (const unsigned char *)text; *s != '\0'; s++, cx += 16) {
        if (cx >= clip_x1) {
            break;
        }
        if (cx + 16 <= clip_x0) {
            continue;
        }

        const uint16_t *glyph = hires_font_bits[*s];
        int x_start = (cx < clip_x0) ? (clip_x0 - cx) : 0;
        int x_end = (cx + 16 > clip_x1) ? (clip_x1 - cx) : 16;

        for (int row = y_start; row < y_end; row++) {
            uint16_t bits = glyph[row];
            if (!bits) {
                continue;
            }
            uint32_t *dst = (uint32_t *)(base + (size_t)(py + row) * stride) + cx;
            uint16_t bit = (uint16_t)(0x8000 >> x_start);
            for (int col = x_start; col < x_end; col++, bit >>= 1) {
                if (bits & bit) {
                    dst[col] = color;
                }
            }
        }
    }
}

static void draw_lores_text_clipped_px(display_context_t disp, int px, int py,
                                       int clip_x0, int clip_y0, int clip_x1, int clip_y1,
                                       const char *text, uint32_t fg)
{
    if (!disp || !text || !lores_font_ready || surface_get_format(disp) != FMT_RGBA32) {
        return;
    }

    if (clip_x0 < 0) {
        clip_x0 = 0;
    }
    if (clip_y0 < 0) {
        clip_y0 = 0;
    }
    if (clip_x1 > disp->width) {
        clip_x1 = disp->width;
    }
    if (clip_y1 > disp->height) {
        clip_y1 = disp->height;
    }
    if (clip_x0 >= clip_x1 || clip_y0 >= clip_y1) {
        return;
    }

    uint32_t color = fg | 0xff;
    int y_start = (py < clip_y0) ? (clip_y0 - py) : 0;
    int y_end = (py + 8 > clip_y1) ? (clip_y1 - py) : 8;
    if (y_start >= y_end) {
        return;
    }

    uint8_t *base = (uint8_t *)disp->buffer;
    size_t stride = disp->stride;

    int cx = px;
    for (const unsigned char *s = (const unsigned char *)text; *s != '\0'; s++, cx += 8) {
        if (cx >= clip_x1) {
            break;
        }
        if (cx + 8 <= clip_x0) {
            continue;
        }

        const uint8_t *glyph = lores_font_bits[*s];
        int x_start = (cx < clip_x0) ? (clip_x0 - cx) : 0;
        int x_end = (cx + 8 > clip_x1) ? (clip_x1 - cx) : 8;

        for (int row = y_start; row < y_end; row++) {
            uint8_t bits = glyph[row];
            if (!bits) {
                continue;
            }
            uint32_t *dst = (uint32_t *)(base + (size_t)(py + row) * stride) + cx;
            uint8_t bit = (uint8_t)(0x80 >> x_start);
            for (int col = x_start; col < x_end; col++, bit >>= 1) {
                if (bits & bit) {
                    dst[col] = color;
                }
            }
        }
    }
}

void ui_draw_text(display_context_t disp, int vx, int vy, const char *text, uint32_t fg)
{
    if (!disp || !text || text[0] == '\0') {
        return;
    }
    if (ui_hires_mode && hires_font_ready) {
        draw_hires_text_clipped_px(disp, vx * scr_scale, vy * scr_scale,
                                   0, 0, disp->width, disp->height, text, fg);
        return;
    }
    draw_lores_text_clipped_px(disp, vx * scr_scale, vy * scr_scale,
                               0, 0, disp->width, disp->height, text, fg);
}

void ui_draw_text_centered(display_context_t disp, int vx, int vw, int vy, const char *text, uint32_t fg)
{
    if (!disp || !text || text[0] == '\0' || vw <= 0) {
        return;
    }
    int text_w = (int)strlen(text) * UI_FONT_W;
    if (text_w > vw) {
        ui_draw_text_clipped(disp, vx, vy, vw, UI_FONT_H + 2, 0, text, fg);
        return;
    }
    int x = vx + (vw - text_w) / 2;
    ui_draw_text(disp, x, vy, text, fg);
}

void ui_draw_text_right(display_context_t disp, int vx_right, int vy, const char *text, uint32_t fg)
{
    if (!disp || !text || text[0] == '\0') {
        return;
    }
    int text_w = (int)strlen(text) * UI_FONT_W;
    int x = vx_right - text_w;
    if (x < 0) {
        x = 0;
    }
    ui_draw_text(disp, x, vy, text, fg);
}

void ui_draw_text_clipped(display_context_t disp, int vx, int vy, int vw, int vh, int scroll_px,
                          const char *text, uint32_t fg)
{
    if (!disp || !text || text[0] == '\0' || vw <= 0 || vh <= 0) {
        return;
    }
    int px = vx * scr_scale;
    int py = vy * scr_scale;
    int pw = vw * scr_scale;
    int ph = vh * scr_scale;

    if (ui_hires_mode && hires_font_ready) {
        draw_hires_text_clipped_px(disp, px + scroll_px * scr_scale, py,
                                   px, py, px + pw, py + ph, text, fg);
        return;
    }

    draw_lores_text_clipped_px(disp, px + scroll_px * scr_scale, py,
                               px, py, px + pw, py + ph, text, fg);
}

void ui_draw_progress_color(display_context_t disp, int vx, int vy, int vw, int vh, int percent,
                            uint32_t fill_color)
{
    if (percent < 0) {
        percent = 0;
    } else if (percent > 100) {
        percent = 100;
    }

    ui_draw_box(disp, vx, vy, vw, vh, UI_COL_BAR_BG);
    ui_draw_box(disp, vx, vy, vw, 1, UI_COL_DIVIDER);
    ui_draw_box(disp, vx, vy + vh - 1, vw, 1, UI_COL_DIVIDER);
    ui_draw_box(disp, vx, vy, 1, vh, UI_COL_DIVIDER);
    ui_draw_box(disp, vx + vw - 1, vy, 1, vh, UI_COL_DIVIDER);

    int inner_w = vw - 2;
    int fill_w = (inner_w * percent) / 100;
    if (fill_w > 0 && vh > 2) {
        ui_draw_box(disp, vx + 1, vy + 1, fill_w, vh - 2, fill_color);
    }
}

void ui_draw_progress(display_context_t disp, int vx, int vy, int vw, int vh, int percent)
{
    ui_draw_progress_color(disp, vx, vy, vw, vh, percent, UI_COL_BAR_FILL);
}
