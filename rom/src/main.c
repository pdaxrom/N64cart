/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <ctype.h>
#include <stdbool.h>
#include <libdragon.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <dir.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../fw/romfs/romfs.h"
#include "../../fw/romfs/romfs_flash.h"
#include "../../fw/romfs/newlib-romfs.h"
#include "ext/shell_utils.h"
#include "n64cart.h"
#ifdef WITH_FONT_FILE
#include WITH_FONT_FILE
#else
#include "../build/wy700font-regular.h"
#endif
#ifdef WITH_USB_ICON_FILE
#include WITH_USB_ICON_FILE
#endif
#include "main.h"
#include "usb/usbd.h"

#include "syslog.h"
#include "md5.h"
#include "imgviewer.h"

#define FILE_NAME_SCROLL_DELAY  (5)
#define KEYS_DELAY (3)
#define USB_ROMFS_RELOAD_DELAY_FRAMES 30
#define USB_DISPLAY_ACTIVITY_HOLD_MS 1000

static void update_romfs_free_text(void);
static void update_path_text(void);
static bool reload_romfs_view(void);
static bool usb_romfs_reload_pending(void);
static bool handle_usb_romfs_reload(display_context_t disp);
static bool allocate_manager_buffers(bool is_hires);
static void load_background_image(void);
static bool ensure_image_decode_arena(void);
static bool allocate_image_decode_arena(bool is_hires);

enum {
    STEP_LOGO = 0,
    STEP_ROMFS_INIT,
    STEP_LOAD_BACKGROUND,
    STEP_SAVE_GAMESAVE,
    //STEP_USB_INIT,
    STEP_FINISH
};

static const struct flash_chip flash_chip[] = {
    { 0xc2, 0x201b, 128, "MX66L1G45G" },
    { 0xef, 0x4020, 64, "W25Q512" },
    { 0xef, 0x4019, 32, "W25Q256" },
    { 0xef, 0x4018, 16, "W25Q128" },
    { 0xef, 0x4017, 8, "W25Q64" },
    { 0xef, 0x4016, 4, "W25Q32" },
    { 0xef, 0x4015, 2, "W25Q16" }
};

static const struct flash_chip *used_flash_chip = NULL;

static int scr_width;
static int scr_height;
static int scr_scale;

static volatile int usb_display_mode_request = -1;
static volatile bool usb_display_mode_session = false;
static volatile bool usb_display_activity_active = false;
static volatile uint32_t usb_display_activity_deadline = 0;
static volatile bool usb_romfs_modified = false;
static volatile bool usb_romfs_reload_request = false;
static volatile int usb_romfs_reload_delay = 0;
static bool usb_display_mode_active = false;
static bool usb_display_splash_drawn = false;
#ifdef WITH_USB_ICON_FILE
static struct {
    sprite_t sprite;
    uint32_t data[USB_ICON_WIDTH * USB_ICON_HEIGHT];
} usb_icon_sprite_storage;
static bool usb_icon_sprite_ready = false;
#endif

#define ROMFS_PATH_MAX 256

static struct File_Rec {
    char name[ROMFS_MAX_NAME_LEN]; // base entry name (no path)
    char path[ROMFS_PATH_MAX];     // full path from root (no trailing slash)
    size_t size;
    int scroll_pos;
    int scroll_dir;
    int scroll_delay;
    bool is_dir;
    bool is_parent;
} files[128];

static int num_files = 0;
static int menu_sel = 0;

static int dir_depth = 0; // 0 == root
static char current_path[ROMFS_PATH_MAX];
static char txt_romfs_free[64];
static char txt_current_path[ROMFS_PATH_MAX];

static uint8_t __attribute__((aligned(16))) save_data[131072];

static sprite_t *bg_img = NULL;
static sprite_t *bg_img_buffer = NULL;
static size_t bg_img_buffer_size = 0;
static uint8_t *image_decode_arena = NULL;
static size_t image_decode_arena_size = 0;
static uint16_t *romfs_flash_map = NULL;
static uint8_t *romfs_flash_list = NULL;
static uint32_t romfs_flash_map_size = 0;
static uint32_t romfs_flash_list_size = 0;
static bool romfs_ready = false;

static int do_step = STEP_LOGO;

static const uint8_t default_save_types[] = {
    1, /* SRAM 256K */
    6, /* SRAM 768K */
    2, /* SRAM 1M */
    5, /* FRAM 1M */
    3, /* EEP 4K */
    4, /* EEP 16K */
    0, /* NONE */
};

static const char *const default_save_names[] = {
    "SRAM 256K",
    "SRAM 768K",
    "SRAM 1M",
    "FRAM 1M",
    "EEP 4K",
    "EEP 16K",
    "NONE",
};

static int default_save_idx = 0;

static int flash_access_lock_depth;
static bool flash_access_restore_cart;
static bool flash_access_restore_usb_irq;

static void flash_access_lock(void)
{
    if (flash_access_lock_depth++ == 0) {
        disable_interrupts();
        flash_access_restore_cart = (C0_STATUS() & C0_INTERRUPT_CART) != 0;
        flash_access_restore_usb_irq = usbd_can_mask_irq();
        if (flash_access_restore_usb_irq) {
            pi_io_write(N64CART_USBCFG, 0);
        }
        set_CART_interrupt(0);
        enable_interrupts();
    }
}

static void flash_access_unlock(void)
{
    if (flash_access_lock_depth <= 0) {
        flash_access_lock_depth = 0;
        return;
    }

    if (--flash_access_lock_depth == 0) {
        disable_interrupts();
        set_CART_interrupt(flash_access_restore_cart);
        if (flash_access_restore_usb_irq) {
            flash_access_restore_usb_irq = false;
            pi_io_write(N64CART_USBCFG, N64CART_USB_IRQ_ENABLE);
        }
        enable_interrupts();
    }
}

uint32_t get_romfs_start_offset(void)
{
    return romfs_align_flash_start(n64cart_fw_size());
}

bool romfs_flash_sector_writable(uint32_t offset)
{
    return used_flash_chip && romfs_flash_sector_in_range(offset, get_romfs_start_offset(),
                                                         used_flash_chip->rom_size * ROMFS_MB);
}

bool romfs_flash_sector_erase(uint32_t offset)
{
#ifdef DEBUG_FS
    syslog(LOG_DEBUG, "%s: offset %08X", __func__, offset);
#endif
    if (!romfs_flash_sector_writable(offset)) {
        return false;
    }
    flash_access_lock();
    flash_mode(0);
    bool result = flash_erase_sector(offset);
    flash_mode(1);
    flash_access_unlock();

    return result;
}

bool romfs_flash_sector_write(uint32_t offset, uint8_t *buffer)
{
#ifdef DEBUG_FS
    syslog(LOG_DEBUG, "%s: offset %08X", __func__, offset);
#endif
    if (!buffer || !romfs_flash_sector_writable(offset)) {
        return false;
    }
    flash_access_lock();
    flash_mode(0);
    bool result = flash_write_sector(offset, buffer);
    flash_mode(1);
    flash_access_unlock();

    return result;
}

bool romfs_flash_sector_read(uint32_t offset, uint8_t *buffer, uint32_t need)
{
#ifdef DEBUG_FS
    syslog(LOG_DEBUG, "%s: offset %08lX, need %ld", __func__, offset, need);
#endif
    flash_access_lock();
    flash_mode(0);
    flash_read(offset, buffer, need);
    flash_mode(1);
    flash_access_unlock();

    return true;
}

static int valign(const char *s)
{
    return (scr_width >> 1) - strlen(s) * 4 * scr_scale;
}

static void detect_flash_chip()
{
    uint8_t rxbuf[4];

    flash_access_lock();
    flash_mode(0);
    flash_do_cmd(0x9f, NULL, rxbuf, 4);
    flash_mode(1);
    flash_access_unlock();

    syslog(LOG_INFO, "Flash jedec id %02X %02X %02X", rxbuf[0], rxbuf[1], rxbuf[2]);

    uint8_t mf = rxbuf[0];
    uint16_t id = (rxbuf[1] << 8) | rxbuf[2];

    used_flash_chip = NULL;
    for (int i = 0; i < sizeof(flash_chip) / sizeof(struct flash_chip); i++) {
        if (flash_chip[i].mf == mf && flash_chip[i].id == id) {
            used_flash_chip = &flash_chip[i];
            break;
        }
    }
}

const struct flash_chip *get_flash_info()
{
    return used_flash_chip;
}

void n64cart_set_usb_display_mode(bool active)
{
    if (active) {
        syslog(LOG_INFO, "USB display mode: SPI session begin");
        usb_display_mode_session = true;
    } else if (usb_display_mode_session) {
        usb_display_mode_session = false;
        if (usb_romfs_modified) {
            syslog(LOG_INFO, "USB display mode: SPI session end, schedule ROMFS reload");
            usb_romfs_modified = false;
            usb_romfs_reload_request = true;
            usb_romfs_reload_delay = USB_ROMFS_RELOAD_DELAY_FRAMES;
        } else {
            syslog(LOG_INFO, "USB display mode: SPI session end, no ROMFS changes");
        }
    }
    usb_display_mode_request = (active || usb_display_activity_active) ? 1 : 0;
}

void n64cart_note_usb_activity(void)
{
    usb_display_activity_active = true;
    usb_display_activity_deadline = TICKS_READ() + TICKS_FROM_MS(USB_DISPLAY_ACTIVITY_HOLD_MS);
    usb_display_mode_request = 1;
}

void n64cart_note_usb_romfs_modified(void)
{
    if (!usb_romfs_modified) {
        syslog(LOG_INFO, "USB ROMFS modified");
    }
    usb_romfs_modified = true;
}

static void init_manager_display(bool is_hires)
{
    display_init(is_hires ? RESOLUTION_640x480 : RESOLUTION_320x240, DEPTH_32_BPP, 2, GAMMA_NONE, FILTERS_RESAMPLE);

    if (is_hires) {
        graphics_set_font_sprite((sprite_t *) wy700font_regular_sprite);
        scr_scale = 2;
    } else {
        scr_scale = 1;
    }

    scr_width = display_get_width();
    scr_height = display_get_height();
}

static void stabilize_display_pairs(display_context_t disp)
{
    if (!disp || disp->height <= 240 || surface_get_format(disp) != FMT_RGBA32) {
        return;
    }

    uint8_t *buffer = disp->buffer;
    for (int y = 0; y + 1 < disp->height; y += 2) {
        memmove(buffer + (size_t)(y + 1) * disp->stride, buffer + (size_t)y * disp->stride, disp->stride);
    }
}

static void draw_usb_display_splash(display_context_t disp)
{
    graphics_fill_screen(disp, 0);

#ifdef WITH_USB_ICON_FILE
    if (!usb_icon_sprite_ready) {
        usb_icon_sprite_storage.sprite.width = USB_ICON_WIDTH;
        usb_icon_sprite_storage.sprite.height = USB_ICON_HEIGHT;
        usb_icon_sprite_storage.sprite.flags = FMT_RGBA32;
        usb_icon_sprite_storage.sprite.hslices = 1;
        usb_icon_sprite_storage.sprite.vslices = 1;
        memmove(usb_icon_sprite_storage.data, n64cart_icon_rgba, sizeof(usb_icon_sprite_storage.data));
        usb_icon_sprite_ready = true;
    }

    sprite_t *icon = &usb_icon_sprite_storage.sprite;
    int x = (scr_width - icon->width) / 2;
    int y = (scr_height - icon->height) / 2;
    y &= ~1;
    graphics_draw_sprite(disp, x < 0 ? 0 : x, y < 0 ? 0 : y, icon);
#endif
}

static void show_usb_display_splash(display_context_t disp)
{
    draw_usb_display_splash(disp);
    stabilize_display_pairs(disp);
    display_show(disp);
    usb_display_splash_drawn = true;
    usbd_complete_pending_spi_mode();
}

static void apply_usb_display_mode_request(void)
{
    int request = usb_display_mode_request;
    if (request < 0) {
        return;
    }

    bool active = request != 0;
    usb_display_mode_request = -1;
    if (usb_display_mode_active == active) {
        return;
    }

    syslog(LOG_INFO, "USB display mode: active=%d, keep display %dx%d", active, scr_width, scr_height);

    usb_display_mode_active = active;
    usb_display_splash_drawn = false;
}

static void update_usb_display_activity(void)
{
    if (!usb_display_activity_active || usb_display_mode_session) {
        return;
    }

    if (TICKS_BEFORE(TICKS_READ(), usb_display_activity_deadline)) {
        return;
    }

    usb_display_activity_active = false;
    usb_display_mode_request = 0;
}

static bool ensure_image_decode_arena(void)
{
    if (image_decode_arena) {
        image_set_decode_arena(image_decode_arena, image_decode_arena_size);
        return true;
    }

    const size_t hires_sizes[] = {
        2 * 1024 * 1024,
        1792 * 1024,
        1536 * 1024,
    };
    const size_t lores_sizes[] = {
        768 * 1024,
        512 * 1024,
    };

    const size_t *sizes = scr_width > 320 ? hires_sizes : lores_sizes;
    int num_sizes = scr_width > 320 ? (int)(sizeof(hires_sizes) / sizeof(hires_sizes[0])) :
                    (int)(sizeof(lores_sizes) / sizeof(lores_sizes[0]));

    for (int i = 0; i < num_sizes; i++) {
        image_decode_arena_size = sizes[i];
        image_decode_arena = malloc(image_decode_arena_size);
        if (image_decode_arena) {
            image_set_decode_arena(image_decode_arena, image_decode_arena_size);
            return true;
        }
        syslog(LOG_INFO, "image decode arena size unavailable: %lu", (unsigned long)image_decode_arena_size);
    }

    syslog(LOG_ERR, "Cannot allocate image decode arena");
    image_decode_arena_size = 0;
    image_set_decode_arena(NULL, 0);
    return false;
}

static bool allocate_image_decode_arena(bool is_hires)
{
    if (image_decode_arena) {
        return true;
    }

    const size_t hires_sizes[] = {
        2 * 1024 * 1024,
        1920 * 1024,
        1792 * 1024,
        1536 * 1024,
    };
    const size_t lores_sizes[] = {
        512 * 1024,
    };

    const size_t *sizes = is_hires ? hires_sizes : lores_sizes;
    int num_sizes = is_hires ? (int)(sizeof(hires_sizes) / sizeof(hires_sizes[0])) :
                    (int)(sizeof(lores_sizes) / sizeof(lores_sizes[0]));

    for (int i = 0; i < num_sizes; i++) {
        image_decode_arena_size = sizes[i];
        image_decode_arena = malloc(image_decode_arena_size);
        if (image_decode_arena) {
            image_set_decode_arena(image_decode_arena, image_decode_arena_size);
            syslog(LOG_INFO, "image decode arena allocated");
            return true;
        }

        syslog(LOG_INFO, "image decode arena size unavailable: %lu", (unsigned long)sizes[i]);
    }

    image_decode_arena_size = 0;
    image_set_decode_arena(NULL, 0);
    return false;
}

static bool allocate_manager_buffers(bool is_hires)
{
    int max_width = is_hires ? 640 : 320;
    int max_height = is_hires ? 480 : 240;

    allocate_image_decode_arena(is_hires);

    bg_img_buffer_size = sizeof(sprite_t) + (size_t)max_width * max_height * 4;
    bg_img_buffer = malloc(bg_img_buffer_size);
    if (!bg_img_buffer) {
        syslog(LOG_ERR, "Cannot allocate background buffer");
        return false;
    }

    if (used_flash_chip) {
        romfs_get_buffers_sizes(used_flash_chip->rom_size * 1024 * 1024, &romfs_flash_map_size, &romfs_flash_list_size);

        romfs_flash_map = malloc(romfs_flash_map_size);
        romfs_flash_list = malloc(romfs_flash_list_size);

        if (!romfs_flash_map || !romfs_flash_list) {
            syslog(LOG_ERR, "Cannot allocate ROMFS buffers");
            return false;
        }
    }

    return true;
}

static void load_background_image(void)
{
    if (bg_img || !bg_img_buffer) {
        return;
    }

    if (!ensure_image_decode_arena()) {
        return;
    }

    if (image_load_into("background.jpg", scr_width, scr_height, bg_img_buffer, bg_img_buffer_size)) {
        bg_img = bg_img_buffer;
    }
}

static bool get_rom_name(char *name, int size, bool *adv, uint8_t *opts)
{
    n64cart_sram_unlock();
    uint32_t rom_start = (pi_io_read(N64CART_ROM_LOOKUP) >> 16) << 12;
    n64cart_sram_lock();

    flash_access_lock();
    flash_mode(0);
    flash_read(rom_start + 0x3b, (void *)name, 5);
    flash_mode(1);
    flash_access_unlock();

    for (int i = 0; i < 4; i++) {
        if (!isalnum((int)name[i])) {
            return false;
        }
    }

    if (adv) {
        if (!strncmp(name + 1, "ED", 2)) {
            *adv = true;
            if (opts) {
                *opts = name[4];
            }
        } else {
            *adv = false;
        }
    }

    snprintf(&name[4], size - 4, "-%d", name[4]);

    return true;
}

static int check_file_extension(char *file, char *ext)
{
    char str_file[strlen(file) + 1];
    char str_ext[strlen(ext) + 2];

    str_ext[0] = '.';

    for (int i = 0; i <= strlen(ext); i++) {
        str_ext[1 + i] = toupper(ext[i]);
    }

    for (int i = 0; i <= strlen(file); i++) {
        str_file[i] = toupper(file[i]);
    }

    return strcasecmp(&str_file[strlen(str_file) - strlen(str_ext)], str_ext);
}

static void print_bytes(uint8_t bytes[16], char *title)
{
    char hex[33] = { 0 };
    for (int i = 0; i < 16; i++) {
        snprintf(&hex[i * 2], 3, "%02X", bytes[i]);
    }
    syslog(LOG_INFO, "%s md5: %s", title, hex);

    // if (strcmp(hex, "EA9E1832EFAB0CF7303273128A79DB5E")) {
    //     syslog(LOG_ERR, "ERROR MD5! (EA9E1832EFAB0CF7303273128A79DB5E)");
    //     while (true) {}
    // }
}

static void calc_md5(uint8_t *buf, size_t size, uint8_t md5_out[16])
{
    md5_context ctx;
    md5_init(&ctx);
    md5_digest(&ctx, buf, size);

    memset(md5_out, 0, 16);
    md5_output(&ctx, md5_out);
}

static void show_md5(uint8_t *buf, size_t size)
{
    uint8_t md5_actual[16] = {0};
    calc_md5(buf, size, md5_actual);

    print_bytes(md5_actual, "file map");
}

static void safe_copy(char *dst, size_t dst_size, const char *src)
{
    if (!dst || dst_size == 0) {
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_size) {
        len = dst_size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static void safe_append(char *dst, size_t dst_size, const char *suffix)
{
    if (!dst || dst_size == 0) {
        return;
    }

    size_t dst_len = strlen(dst);
    if (dst_len >= dst_size - 1) {
        return;
    }

    size_t avail = dst_size - dst_len - 1;
    size_t suf_len = strlen(suffix);
    if (suf_len > avail) {
        suf_len = avail;
    }
    memcpy(dst + dst_len, suffix, suf_len);
    dst[dst_len + suf_len] = '\0';
}

static const char *human_readable_size(double bytes, char *buf, size_t bufsize)
{
    const char *units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    int unit_index = 0;

    while (bytes >= 1024 && unit_index < 5) {
        bytes /= 1024.0;
        unit_index++;
    }

    snprintf(buf, bufsize, "%.2f %s", bytes, units[unit_index]);
    return buf;
}

static void reset_directory_stack(void)
{
    dir_depth = 0;
    current_path[0] = '\0';
    update_path_text();
}

static bool push_directory(const char *name)
{
    if (!name || name[0] == '\0') {
        return false;
    }
    if (dir_depth + 1 >= ROMFS_MAX_DIRS) {
        syslog(LOG_ERR, "Too many directory levels, cannot enter %s", name);
        return false;
    }

    if (current_path[0] != '\0') {
        safe_append(current_path, sizeof(current_path), "/");
    }
    safe_append(current_path, sizeof(current_path), name);
    dir_depth++;

    return true;
}

static bool pop_directory(void)
{
    if (dir_depth == 0) {
        return false;
    }
    dir_depth--;
    char *slash = strrchr(current_path, '/');
    if (slash) {
        *slash = '\0';
    } else {
        current_path[0] = '\0';
    }
    return true;
}

static void build_entry_path(const char *name, char *out, size_t out_size)
{
    if (!name || !out_size) {
        if (out_size) {
            out[0] = '\0';
        }
        return;
    }
    if (current_path[0] == '\0') {
        safe_copy(out, out_size, name);
    } else if (name[0] == '\0') {
        safe_copy(out, out_size, current_path);
    } else {
        safe_copy(out, out_size, current_path);
        safe_append(out, out_size, "/");
        safe_append(out, out_size, name);
    }
}

#define ROMFS_POSIX_PREFIX "romfs:/"

static void build_romfs_prefixed_path(const char *path, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }

    if (!path || path[0] == '\0') {
        safe_copy(out, out_size, ROMFS_POSIX_PREFIX);
        return;
    }

    if (path[0] == '/') {
        snprintf(out, out_size, "romfs:%s", path);
    } else {
        snprintf(out, out_size, ROMFS_POSIX_PREFIX "%s", path);
    }
}

static void build_romfs_api_path(const char *path, char *out, size_t out_size)
{
    if (!out || out_size == 0) {
        return;
    }

    if (!path || path[0] == '\0') {
        safe_copy(out, out_size, "/");
    } else if (path[0] == '/') {
        safe_copy(out, out_size, path);
    } else {
        safe_copy(out, out_size, "/");
        safe_append(out, out_size, path);
    }
}

static int ensure_parent_directory(const char *path)
{
    if (!path) {
        return -1;
    }

    char api_path[ROMFS_PATH_MAX];
    build_romfs_api_path(path, api_path, sizeof(api_path));

    char *last_sep = strrchr(api_path, '/');
    if (!last_sep || last_sep == api_path) {
        return 0;
    }

    *last_sep = '\0';
    if (api_path[0] == '\0') {
        return 0;
    }

    char partial[ROMFS_PATH_MAX];
    partial[0] = '\0';

    const char *cursor = api_path + 1;
    while (*cursor) {
        const char *next = strchr(cursor, '/');
        size_t seg_len = next ? (size_t)(next - cursor) : strlen(cursor);
        if (seg_len == 0) {
            break;
        }

        if (partial[0] != '\0') {
            safe_append(partial, sizeof(partial), "/");
        }

        size_t copy_len = seg_len >= ROMFS_MAX_NAME_LEN ? ROMFS_MAX_NAME_LEN - 1 : seg_len;
        char segment[ROMFS_MAX_NAME_LEN];
        memcpy(segment, cursor, copy_len);
        segment[copy_len] = '\0';

        safe_append(partial, sizeof(partial), segment);

        char prefixed[ROMFS_PATH_MAX + 8];
        build_romfs_prefixed_path(partial, prefixed, sizeof(prefixed));
        if (mkdir(prefixed, 0777) != 0 && errno != EEXIST) {
            return -1;
        }

        if (!next) {
            break;
        }
        cursor = next + 1;
    }

    return 0;
}

static void clear_file_list(void)
{
    for (int i = 0; i < num_files; i++) {
        files[i].name[0] = '\0';
        files[i].path[0] = '\0';
    }
    num_files = 0;
}

static void add_parent_entry(void)
{
    if (num_files >= (int)(sizeof(files) / sizeof(files[0]))) {
        return;
    }
    safe_copy(files[num_files].name, sizeof(files[num_files].name), "..");
    files[num_files].path[0] = '\0';
    files[num_files].size = 0;
    files[num_files].scroll_pos = 0;
    files[num_files].scroll_dir = 1;
    files[num_files].scroll_delay = FILE_NAME_SCROLL_DELAY;
    files[num_files].is_dir = true;
    files[num_files].is_parent = true;
    num_files++;
}

static int file_entry_cmp(const void *lhs, const void *rhs)
{
    const struct File_Rec *a = (const struct File_Rec *)lhs;
    const struct File_Rec *b = (const struct File_Rec *)rhs;

    if (a->is_dir != b->is_dir) {
        return a->is_dir ? -1 : 1;
    }

    return strcasecmp(a->name, b->name);
}

static void refresh_file_list(void)
{
    clear_file_list();

    if (dir_depth > 0) {
        add_parent_entry();
    }

    char dir_path[ROMFS_PATH_MAX + 8];
    build_romfs_prefixed_path(current_path, dir_path, sizeof(dir_path));

    dir_t dir_entry;
    errno = 0;
    int res = dir_findfirst(dir_path, &dir_entry);
    if (res < 0) {
        if (errno && errno != ENOENT) {
            syslog(LOG_ERR, "dir_findfirst failed for %s (errno %d)", dir_path, errno);
        }
        return;
    }

    bool stopped_early = false;
    while (res == 0) {
        const char *base_name = dir_entry.d_name;
        if (base_name && base_name[0] != '\0' && strcmp(base_name, ".") != 0 && strcmp(base_name, "..") != 0) {
            if (num_files >= (int)(sizeof(files) / sizeof(files[0]))) {
                stopped_early = true;
                break;
            }

            char path_buf[ROMFS_PATH_MAX];
            build_entry_path(base_name, path_buf, sizeof(path_buf));

            char api_path[ROMFS_PATH_MAX];
            build_romfs_api_path(path_buf, api_path, sizeof(api_path));

            romfs_entry entry_info;
            bool have_entry = (romfs_get_entry_path(api_path, &entry_info) == ROMFS_NOERR);

            bool is_dir = (dir_entry.d_type == DT_DIR);
            bool is_system = false;
            size_t file_size = (dir_entry.d_size >= 0) ? (size_t)dir_entry.d_size : 0;

            if (have_entry) {
                is_dir = (entry_info.attr.names.type == ROMFS_TYPE_DIR);
                is_system = (entry_info.attr.names.mode & ROMFS_MODE_SYSTEM) != 0;
                if (!is_dir && entry_info.attr.names.type <= ROMFS_TYPE_FLASHMAP) {
                    is_system = true;
                }
                file_size = entry_info.size;
            } else if (!is_system) {
                char posix_path[ROMFS_PATH_MAX + 8];
                build_romfs_prefixed_path(path_buf, posix_path, sizeof(posix_path));
                struct stat st;
                if (stat(posix_path, &st) == 0) {
                    is_dir = S_ISDIR(st.st_mode);
                    file_size = (size_t)st.st_size;
                }
            }

            if (!is_system) {
                safe_copy(files[num_files].name, sizeof(files[num_files].name), base_name);
                safe_copy(files[num_files].path, sizeof(files[num_files].path), path_buf);
                files[num_files].size = file_size;
                files[num_files].scroll_pos = 0;
                files[num_files].scroll_dir = 1;
                files[num_files].scroll_delay = FILE_NAME_SCROLL_DELAY;
                files[num_files].is_dir = is_dir;
                files[num_files].is_parent = false;
                num_files++;
            }
        }

        res = dir_findnext(dir_path, &dir_entry);
    }

    if (res == 0 && stopped_early) {
        do {
            res = dir_findnext(dir_path, &dir_entry);
        } while (res == 0);
    }

    if (res < 0 && errno && errno != ENOENT) {
        syslog(LOG_ERR, "dir_findnext failed for %s (errno %d)", dir_path, errno);
    }

    int sort_start = (dir_depth > 0) ? 1 : 0;
    if (num_files - sort_start > 1) {
        qsort(&files[sort_start], (size_t)(num_files - sort_start), sizeof(files[0]), file_entry_cmp);
    }
}

static void update_romfs_free_text(void)
{
    char txt_hum_size[32];
    human_readable_size(romfs_free(), txt_hum_size, sizeof(txt_hum_size));
    snprintf(txt_romfs_free, sizeof(txt_romfs_free), "ROMFS: %s free", txt_hum_size);
}

static void update_path_text(void)
{
    if (current_path[0] == '\0') {
        safe_copy(txt_current_path, sizeof(txt_current_path), "Path: /");
    } else {
        size_t max_content = sizeof(txt_current_path) - strlen("Path: /") - 1;
        const char *display = current_path;
        size_t len = strlen(current_path);
        char temp[ROMFS_PATH_MAX];

        if (len > max_content) {
            size_t keep = max_content;
            if (keep > 4) {
                keep -= 3; // room for leading "..."
                display = current_path + (len - keep);
                snprintf(temp, sizeof(temp), "...%s", display);
                display = temp;
            } else {
                display = current_path + (len - keep);
            }
        }

        safe_copy(txt_current_path, sizeof(txt_current_path), "Path: /");
        safe_append(txt_current_path, sizeof(txt_current_path), display);
    }
}

static bool current_directory_exists(void)
{
    if (current_path[0] == '\0') {
        return true;
    }

    char api_path[ROMFS_PATH_MAX];
    build_romfs_api_path(current_path, api_path, sizeof(api_path));

    romfs_entry entry;
    if (romfs_get_entry_path(api_path, &entry) != ROMFS_NOERR) {
        return false;
    }

    return entry.attr.names.type == ROMFS_TYPE_DIR;
}

static bool reload_romfs_view(void)
{
    if (!used_flash_chip || !romfs_flash_map || !romfs_flash_list) {
        syslog(LOG_ERR, "Cannot reload romfs: buffers are not ready");
        return false;
    }

    uint32_t flash_map_size;
    uint32_t flash_list_size;
    romfs_get_buffers_sizes(used_flash_chip->rom_size * 1024 * 1024, &flash_map_size, &flash_list_size);

    if (flash_map_size != romfs_flash_map_size || flash_list_size != romfs_flash_list_size) {
        syslog(LOG_ERR, "Cannot reload romfs: buffer size changed");
        return false;
    }

    uint32_t fw_size = n64cart_fw_size();
    if (!romfs_start(fw_size, used_flash_chip->rom_size * 1024 * 1024, romfs_flash_map, romfs_flash_list)) {
        syslog(LOG_ERR, "Cannot reload romfs!");
        romfs_ready = false;
        return false;
    }

    syslog(LOG_INFO, "ROMFS reload: romfs_start ok fw_size=%lu flash_size=%lu", (unsigned long)fw_size,
           (unsigned long)used_flash_chip->rom_size * 1024 * 1024);

    romfs_ready = true;
    if (!current_directory_exists()) {
        syslog(LOG_INFO, "ROMFS reload: current path '%s' disappeared, reset to root", current_path);
        reset_directory_stack();
    } else {
        update_path_text();
    }
    refresh_file_list();
    update_romfs_free_text();
    if (menu_sel >= num_files) {
        menu_sel = num_files > 0 ? num_files - 1 : 0;
    }

    show_md5((uint8_t *)romfs_flash_map, romfs_flash_map_size);
    syslog(LOG_INFO, "ROMFS reload: path='%s' files=%d menu=%d free=%lu", current_path, num_files, menu_sel,
           (unsigned long)romfs_free());
    for (int i = 0; i < num_files && i < 16; i++) {
        syslog(LOG_INFO, "ROMFS reload entry[%d]: name='%s' path='%s' size=%lu dir=%d parent=%d", i,
               files[i].name, files[i].path, (unsigned long)files[i].size, files[i].is_dir,
               files[i].is_parent);
    }
    return true;
}

static bool usb_romfs_reload_pending(void)
{
    return usb_romfs_reload_request && romfs_ready && do_step == STEP_FINISH;
}

static bool handle_usb_romfs_reload(display_context_t disp)
{
    if (!usb_romfs_reload_pending()) {
        return false;
    }

    const char *refresh_text = usb_romfs_reload_delay > 0 ? "Finishing USB..." : "Refreshing ROMFS...";
    if (bg_img) {
        graphics_draw_sprite(disp, 0, 0, bg_img);
    } else {
        graphics_fill_screen(disp, 0);
    }
    graphics_set_color(0xeeeeee00, 0x00000000);
    graphics_draw_text(disp, valign(refresh_text), 120 * scr_scale, refresh_text);
    display_show(disp);

    if (usb_romfs_reload_delay > 0) {
        usb_romfs_reload_delay--;
        return true;
    }

    usb_romfs_reload_request = false;
    reload_romfs_view();
    return true;
}

static void run_rom(display_context_t disp, const char *path, const char *addon_path, const int addon_offset,
                    int addon_save_type)
{
    romfs_file file;

    const char *rom_name = strrchr(path, '/');
    rom_name = rom_name ? (rom_name + 1) : path;

    if (romfs_open_path(path, &file, NULL) == ROMFS_NOERR) {
        uint16_t rom_lookup[ROMFS_FLASH_SECTOR * 4];

        memset(rom_lookup, 0, sizeof(rom_lookup));
        uint32_t map_size = romfs_read_map_table(rom_lookup, sizeof(rom_lookup) / 2, &file);
        romfs_close_file(&file);

        //syslog(LOG_INFO, "map size: %d (%08X)\n", map_size, map_size);

        n64cart_sram_unlock();
        for (int i = 0; i < map_size; i += 2) {
            uint32_t data = (rom_lookup[i] << 16) | rom_lookup[i + 1];
            //syslog(LOG_INFO, "%08X: %08X", i, data);
            io_write(N64CART_ROM_LOOKUP + (i << 1), data);
        }
        n64cart_sram_lock();

        static const char *saves_dir = "/saves/";
        char save_name[64];
        int cic_id = 2;
        int save_type = 0;
        int rom_detected = 0;
        bool adv = false;

        if (addon_path) {
            const char *addon_name = strrchr(addon_path, '/');
            addon_name = addon_name ? (addon_name + 1) : addon_path;

            if (romfs_open_path(addon_path, &file, NULL) == ROMFS_NOERR) {
                memset(rom_lookup, 0, sizeof(rom_lookup));
                uint32_t map_size = romfs_read_map_table(rom_lookup, sizeof(rom_lookup) / 2, &file);
                romfs_close_file(&file);

                uint32_t offset = addon_offset >> 12;

                n64cart_sram_unlock();
                for (int i = 0; i < map_size; i += 2) {
                    uint32_t data = (rom_lookup[i] << 16) | rom_lookup[i + 1];
                    //syslog(LOG_INFO, "%08X: %08X", i, data);
                    io_write(N64CART_ROM_LOOKUP + ((i + offset) << 1), data);
                }
                n64cart_sram_lock();
            } else {
                syslog(LOG_ERR, "Can't open addon file %s!", addon_path);
                return;
            }
            rom_detected = 1;
            save_type = addon_save_type;
            memset(save_name, 0, sizeof(save_name));
            snprintf(save_name, sizeof(save_name), "%s%s", saves_dir, rom_name);
            save_name[sizeof(save_name) - 1] = '\0';
            char *tmp = strrchr(save_name, '.');
            if (tmp) {
                *tmp = '\0';
            }
            strcat(save_name, "-");
            strncat(save_name, addon_name, sizeof(save_name) - strlen(save_name) - 4);
            if ((tmp = strrchr(save_name, '.'))) {
                *tmp = '\0';
            }
        } else {
            uint8_t opts;
            snprintf(save_name, sizeof(save_name), "%s", saves_dir);
            if (get_rom_name(&save_name[strlen(saves_dir)], sizeof(save_name) - strlen(saves_dir), &adv, &opts)) {
                if (adv) {
                    static const uint8_t save_type_conv[16] = { 0, 3, 4, 1, 6, 5, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
                    rom_detected = true;
                    save_type = save_type_conv[opts >> 4];
                } else {
                    rom_detected = get_cic_save(&save_name[strlen(saves_dir) + 1], &cic_id, &save_type);
                }
            }
        }

        int default_save = default_save_types[default_save_idx];

        if ((!rom_detected || (adv && save_type == 0)) && default_save != 0) {
            memset(save_name, 0, sizeof(save_name));
            snprintf(save_name, sizeof(save_name) - 5, "%s%s", saves_dir, rom_name);
            char *tmp = strrchr(save_name, '.');
            if (tmp) {
                *tmp = '\0';
            }
            save_type = default_save;
            rom_detected = 1;
        }

        syslog(LOG_INFO, "rom detected %d, cic_id %d, save_type %d", rom_detected, cic_id, save_type);

        if (rom_detected) {
            syslog(LOG_INFO, "eeprom save name: %s", save_name);
            uint8_t erase_byte = 0xff;

            int save_file_size = 0;
            uint32_t pi_addr = 0;
            switch (save_type) {
            case 1:
                strcat(save_name, ".sra");
                save_file_size = 32768;
                pi_addr = N64CART_SRAM;
                erase_byte = 0;
                break;
            case 2:
                strcat(save_name, ".sra");
                save_file_size = 131072;
                pi_addr = N64CART_SRAM;
                erase_byte = 0;
                break;
            case 3:
                strcat(save_name, ".eep");
                save_file_size = 512;
                n64cart_eeprom_16kbit(false);
                pi_addr = N64CART_EEPROM;
                break;
            case 4:
                strcat(save_name, ".eep");
                save_file_size = 2048;
                n64cart_eeprom_16kbit(true);
                pi_addr = N64CART_EEPROM;
                break;
            case 5:
                strcat(save_name, ".fla");
                save_file_size = 131072;
                pi_addr = N64CART_SRAM;
                break;
            case 6:
                strcat(save_name, ".sra");
                save_file_size = 98304;
                pi_addr = N64CART_SRAM;
                erase_byte = 0;
                break;
            default:
                save_name[0] = '\0';
                save_file_size = 0;
                pi_addr = 0;
            }

            n64cart_sram_unlock();
            io_write(N64CART_RMRAM, pi_addr);
            io_write(N64CART_RMRAM + 4, save_file_size);

            if (strlen(save_name) > 0) {
                syslog(LOG_INFO, "save name: %s, pi_addr %08lX, size %d", save_name, pi_addr, save_file_size);

                for (int i = 0; i < sizeof(save_name); i += 4) {
                    io_write(N64CART_RMRAM + 8 + i, *((uint32_t *) &save_name[i]));
                }
                n64cart_sram_lock();

                char save_full_path[ROMFS_PATH_MAX + 8];
                build_romfs_prefixed_path(save_name, save_full_path, sizeof(save_full_path));

                FILE *save_file = fopen(save_full_path, "rb");
                if (save_file) {
                    syslog(LOG_INFO, "Reading save file...");

                    static const char *load_data_txt = "Reading save file...";
                    graphics_draw_text(disp, valign(load_data_txt), 120 * scr_scale, load_data_txt);
                    display_show(disp);

                    int rbytes = 0;
                    while (rbytes < save_file_size) {
                        size_t chunk = save_file_size - rbytes;
                        if (chunk > 4096) {
                            chunk = 4096;
                        }
                        size_t read = fread(&save_data[rbytes], 1, chunk, save_file);
                        if (read == 0) {
                            break;
                        }
                        rbytes += (int)read;
                    }
                    bool read_error = ferror(save_file) || rbytes != save_file_size;
                    if (fclose(save_file) != 0) {
                        read_error = true;
                    }
                    if (read_error) {
                        syslog(LOG_ERR, "save read failed (%d/%d bytes), abort ROM launch", rbytes, save_file_size);
                        n64cart_sram_unlock();
                        io_write(N64CART_RMRAM, 0);
                        io_write(N64CART_RMRAM + 4, 0);
                        n64cart_sram_lock();
                        return;
                    }

                    syslog(LOG_INFO, "read %d bytes", rbytes);

                    if (rbytes <= 2048) {
                        // eeprom byte swap
                        for (int i = 0; i < rbytes; i += 2) {
                            uint8_t tmp = save_data[i];
                            save_data[i] = save_data[i + 1];
                            save_data[i + 1] = tmp;
                        }
                    } else {
                        // sram word swap
                        for (int i = 0; i < rbytes; i += 4) {
                            uint8_t tmp = save_data[i];
                            save_data[i] = save_data[i + 3];
                            save_data[i + 3] = tmp;
                            tmp = save_data[i + 2];
                            save_data[i + 2] = save_data[i + 1];
                            save_data[i + 1] = tmp;
                        }
                    }

                    uint8_t md5_actual[16] = {0};
                    calc_md5(save_data, save_file_size, md5_actual);
                    print_bytes(md5_actual, "save file");

                    n64cart_sram_unlock();
                    for (int i = 0; i < 16; i += 4) {
                        io_write(N64CART_RMRAM + 8 + sizeof(save_name) + i, *((uint32_t *) &md5_actual[i]));
                    }

                    // dma_wait();
                    // data_cache_hit_writeback(save_data, sizeof(save_data));
                    // dma_write(save_data, N64CART_EEPROM, sizeof(save_data));
                    for (int i = 0; i < save_file_size; i += 4) {
                        io_write(pi_addr + i, *((uint32_t *) & save_data[i]));
                    }
                } else {
                    if (errno != ENOENT) {
                        syslog(LOG_ERR, "save open failed (errno %d), abort ROM launch", errno);
                        n64cart_sram_unlock();
                        io_write(N64CART_RMRAM, 0);
                        io_write(N64CART_RMRAM + 4, 0);
                        n64cart_sram_lock();
                        return;
                    }
                    syslog(LOG_INFO, "No valid eeprom dump, clean eeprom data");
                    memset(save_data, erase_byte, sizeof(save_data));

                    uint8_t md5_actual[16] = {0};
                    calc_md5(save_data, save_file_size, md5_actual);
                    print_bytes(md5_actual, "save file");

                    n64cart_sram_unlock();
                    for (int i = 0; i < 16; i += 4) {
                        io_write(N64CART_RMRAM + 8 + sizeof(save_name) + i, *((uint32_t *) &md5_actual[i]));
                    }

                    for (int i = 0; i < save_file_size; i += 4) {
                        io_write(pi_addr + i, *((uint32_t *) & save_data[i]));
                    }
                }
            }
            n64cart_sram_lock();
        } else {
            n64cart_sram_unlock();
            io_write(N64CART_RMRAM, 0);
            n64cart_sram_lock();
        }

        if (save_type == 5 || (save_type == 0 && default_save == 5)) {
            syslog(LOG_INFO, "switch to Flash RAM mode");
            n64cart_fram_mode();
        } else if (save_type == 0 && default_save == 3) {
            n64cart_eeprom_16kbit(false);
        } else if (save_type == 0 && default_save == 4) {
            n64cart_eeprom_16kbit(true);
        }

        OS_INFO->tv_type = get_tv_type();
        OS_INFO->reset_type = RESET_COLD;
        OS_INFO->mem_size = get_memory_size();

        syslog(LOG_INFO, "cic_id %d", cic_id);
        syslog(LOG_INFO, "tv_type %ld", OS_INFO->tv_type);
        syslog(LOG_INFO, "device_type %ld", OS_INFO->device_type);
        syslog(LOG_INFO, "device_base %8lX", OS_INFO->device_base);
        syslog(LOG_INFO, "reset_type %ld", OS_INFO->reset_type);
        syslog(LOG_INFO, "cic_id %ld", OS_INFO->cic_id);
        syslog(LOG_INFO, "version %ld", OS_INFO->version);
        syslog(LOG_INFO, "mem_size %ld", OS_INFO->mem_size);

        joypad_close();
        display_close();

        usbd_finish();

        disable_interrupts();

        simulate_boot(cic_id, 2);
    }
}

struct manager_rtc_tm {
    int year;
    int month;
    int day;
    int hour;
    int min;
    int sec;
};

static int manager_rtc_days_in_month(int year, int month)
{
    static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    if (month < 1 || month > 12) {
        return 31;
    }
    if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || (year % 400 == 0))) {
        return 29;
    }
    return days[month - 1];
}

static void manager_epoch_to_tm(uint32_t epoch, struct manager_rtc_tm *tm)
{
    uint32_t days = epoch / 86400u;
    uint32_t rem = epoch - days * 86400u;
    tm->hour = (int)(rem / 3600u);
    rem -= (uint32_t)tm->hour * 3600u;
    tm->min = (int)(rem / 60u);
    tm->sec = (int)(rem - (uint32_t)tm->min * 60u);

    int32_t z = (int32_t)days + 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    uint32_t doe = (uint32_t)(z - era * 146097);
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    int32_t y = (int32_t)yoe + era * 400;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    uint32_t d = doy - (153u * mp + 2u) / 5u + 1u;
    uint32_t m = mp + (mp < 10u ? 3u : (uint32_t)-9);
    if (m <= 2u) {
        y++;
    }

    tm->year = (int)y;
    tm->month = (int)m;
    tm->day = (int)d;
}

static uint32_t manager_tm_to_epoch(const struct manager_rtc_tm *tm)
{
    int32_t y = tm->year - (tm->month <= 2 ? 1 : 0);
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    uint32_t yoe = (uint32_t)(y - era * 400);
    uint32_t doy = (153u * (uint32_t)(tm->month + (tm->month > 2 ? -3 : 9)) + 2u) / 5u + (uint32_t)tm->day - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int32_t days = era * 146097 + (int32_t)doe - 719468;
    if (days < 0) {
        days = 0;
    }
    return (uint32_t)days * 86400u + (uint32_t)tm->hour * 3600u + (uint32_t)tm->min * 60u + (uint32_t)tm->sec;
}

static void edit_rtc_dialog(bool is_hires)
{
    struct manager_rtc_tm tm;
    manager_epoch_to_tm(n64cart_rtc_get(), &tm);
    if (tm.year < 2000) {
        tm.year = 2000;
    } else if (tm.year > 2099) {
        tm.year = 2099;
    }

    int field = 0; /* 0=Y, 1=M, 2=D, 3=h, 4=m, 5=s */
    int delay_cnt = 0;

    while (1) {
        display_context_t disp = display_get();
        if (bg_img) {
            graphics_draw_sprite(disp, 0, 0, bg_img);
        } else {
            graphics_fill_screen(disp, 0);
        }

        graphics_draw_box(disp, 16 * scr_scale, 76 * scr_scale, (320 - 32) * scr_scale, 90 * scr_scale, 0x000000c0);
        graphics_draw_box(disp, 20 * scr_scale, 80 * scr_scale, (320 - 40) * scr_scale, 82 * scr_scale, 0x333333c0);
        graphics_set_color(0xeeeeee00, 0x00000000);

        static const char *title = "Set RTC Date & Time";
        static const char *help1 = "[LEFT/RIGHT]-Field [UP/DOWN]-Change";
        static const char *help2 = "[A]-Save   [B]-Cancel";

        char dt_line[48];
        switch (field) {
        case 0:
            snprintf(dt_line, sizeof(dt_line), "[%04d]-%02d-%02d  %02d:%02d:%02d",
                     tm.year, tm.month, tm.day, tm.hour, tm.min, tm.sec);
            break;
        case 1:
            snprintf(dt_line, sizeof(dt_line), "%04d-[%02d]-%02d  %02d:%02d:%02d",
                     tm.year, tm.month, tm.day, tm.hour, tm.min, tm.sec);
            break;
        case 2:
            snprintf(dt_line, sizeof(dt_line), "%04d-%02d-[%02d]  %02d:%02d:%02d",
                     tm.year, tm.month, tm.day, tm.hour, tm.min, tm.sec);
            break;
        case 3:
            snprintf(dt_line, sizeof(dt_line), "%04d-%02d-%02d  [%02d]:%02d:%02d",
                     tm.year, tm.month, tm.day, tm.hour, tm.min, tm.sec);
            break;
        case 4:
            snprintf(dt_line, sizeof(dt_line), "%04d-%02d-%02d  %02d:[%02d]:%02d",
                     tm.year, tm.month, tm.day, tm.hour, tm.min, tm.sec);
            break;
        default:
            snprintf(dt_line, sizeof(dt_line), "%04d-%02d-%02d  %02d:%02d:[%02d]",
                     tm.year, tm.month, tm.day, tm.hour, tm.min, tm.sec);
            break;
        }

        graphics_draw_text(disp, valign(title), 88 * scr_scale, title);
        graphics_draw_text(disp, valign(dt_line), 110 * scr_scale, dt_line);
        graphics_draw_text(disp, valign(help1), 132 * scr_scale, help1);
        graphics_draw_text(disp, valign(help2), 146 * scr_scale, help2);
        display_show(disp);

        joypad_poll();
        joypad_buttons_t p = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        joypad_buttons_t h = joypad_get_buttons_held(JOYPAD_PORT_1);

        if (delay_cnt > 0) {
            delay_cnt--;
        }

        if (p.b) {
            break;
        }
        if (p.a || p.start) {
            n64cart_rtc_set(manager_tm_to_epoch(&tm));
            break;
        }
        if (p.d_left) {
            field = (field + 5) % 6;
        } else if (p.d_right) {
            field = (field + 1) % 6;
        } else if (p.d_up || (h.d_up && !delay_cnt)) {
            delay_cnt = KEYS_DELAY * (is_hires ? 1 : 4);
            switch (field) {
            case 0:
                tm.year = (tm.year >= 2099) ? 2000 : (tm.year + 1);
                break;
            case 1:
                tm.month = (tm.month >= 12) ? 1 : (tm.month + 1);
                break;
            case 2: {
                int maxd = manager_rtc_days_in_month(tm.year, tm.month);
                tm.day = (tm.day >= maxd) ? 1 : (tm.day + 1);
                break;
            }
            case 3:
                tm.hour = (tm.hour >= 23) ? 0 : (tm.hour + 1);
                break;
            case 4:
                tm.min = (tm.min >= 59) ? 0 : (tm.min + 1);
                break;
            case 5:
                tm.sec = (tm.sec >= 59) ? 0 : (tm.sec + 1);
                break;
            }
            int maxd = manager_rtc_days_in_month(tm.year, tm.month);
            if (tm.day > maxd) {
                tm.day = maxd;
            }
        } else if (p.d_down || (h.d_down && !delay_cnt)) {
            delay_cnt = KEYS_DELAY * (is_hires ? 1 : 4);
            switch (field) {
            case 0:
                tm.year = (tm.year <= 2000) ? 2099 : (tm.year - 1);
                break;
            case 1:
                tm.month = (tm.month <= 1) ? 12 : (tm.month - 1);
                break;
            case 2: {
                int maxd = manager_rtc_days_in_month(tm.year, tm.month);
                tm.day = (tm.day <= 1) ? maxd : (tm.day - 1);
                break;
            }
            case 3:
                tm.hour = (tm.hour <= 0) ? 23 : (tm.hour - 1);
                break;
            case 4:
                tm.min = (tm.min <= 0) ? 59 : (tm.min - 1);
                break;
            case 5:
                tm.sec = (tm.sec <= 0) ? 59 : (tm.sec - 1);
                break;
            }
            int maxd = manager_rtc_days_in_month(tm.year, tm.month);
            if (tm.day > maxd) {
                tm.day = maxd;
            }
        }
    }
}

int main(void)
{
    syslog(LOG_INFO, "N64cart manager fw v%d.%d (" GIT_HASH ") by pdaXrom!", FIRMWARE_VERSION / 256,
           FIRMWARE_VERSION % 256);
    io_write(N64CART_USBCFG, N64CART_USB_RESET);

    bool is_hires = is_memory_expanded();

    int font_width = 8;

    joypad_init();

    dma_wait();
    /* Reset Domain 2 PI timings in case a previous game left fast SRAM/FlashRAM timings across warm reset */
    *(volatile uint32_t *)0xa4600024 = 0x40;
    *(volatile uint32_t *)0xa4600028 = 0x12;
    *(volatile uint32_t *)0xa460002c = 0x07;
    *(volatile uint32_t *)0xa4600030 = 0x03;

    io_write(N64CART_LED_CTRL, 0);

    detect_flash_chip();

    allocate_manager_buffers(is_hires);
    init_manager_display(is_hires);

    if (used_flash_chip) {
        syslog(LOG_INFO, "Flash chip: %s (%d MB)", used_flash_chip->name, used_flash_chip->rom_size);
    }

    syslog(LOG_INFO, "N64Cart fw size: %ld", n64cart_fw_size());

    static const char *txt_title_1 = "N64CART MANAGER";
    static const char *txt_title_2 = "(c) sashz /pdaXrom.org/, 2022-2026";
    static char txt_rom_info[128];
    static const char *txt_menu_info_1 = "[UP]/[DOWN]-Select, [L]/[R]-Page";
#ifdef NO_FILE_DELETION
    static const char *txt_menu_info_2 = "[A]-Run [C-U]-Save [C-R]-RTC";
#else
    static const char *txt_menu_info_2 = "[A]-Run [C-U]-Save [C-R]-RTC [C-L]-Del";
#endif

    if (used_flash_chip) {
        snprintf(txt_rom_info, sizeof(txt_rom_info) - 1, "Flash chip: %s (%d MB)", used_flash_chip->name,
                 used_flash_chip->rom_size);
    } else {
        strncpy(txt_rom_info, "Unknown flash chip", sizeof(txt_rom_info) - 1);
    }

    static const char *tv_type_str[] = { "PAL", "NTSC", "M-PAL" };
    static char txt_tv_type_msg[64];
    static char txt_rtc_time[48];

    static display_context_t disp = 0;

    bool hide_menu = false;

    do_step = STEP_LOGO;

    int keys_delay_counter = 0;

    /* Main loop test */
    while (1) {
        update_usb_display_activity();
        apply_usb_display_mode_request();

        if (usb_display_mode_active) {
            if (!usb_display_splash_drawn) {
                disp = display_get();
                show_usb_display_splash(disp);
            } else {
                usbd_complete_pending_spi_mode();
            }
            continue;
        }

        disp = display_get();
        apply_usb_display_mode_request();
        if (usb_display_mode_active) {
            show_usb_display_splash(disp);
            continue;
        }

        if (handle_usb_romfs_reload(disp)) {
            continue;
        }

        /* Create Place for Text */
        char tStr[256];

        if (bg_img) {
            /* Logo */
            graphics_draw_sprite(disp, 0, 0, bg_img);
        } else {
            /* Fill the screen */
            graphics_fill_screen(disp, 0);
        }

        graphics_set_color(0xeeeeee00, 0x00000000);


        if (do_step == STEP_LOGO) {
            static int i = 0;
            if (++i < 30) {
                static char *logo_text = "pdaXrom";
                char text[strlen(logo_text) + 1];
                memset(text, 0, sizeof(text));

                strncpy(text, logo_text, (i + 1) / 2);
                graphics_draw_text(disp, valign(text), 120 * scr_scale, text);
                display_show(disp);

                continue;
            }

            do_step = STEP_ROMFS_INIT;
            display_show(disp);
            continue;
        }

        if (do_step == STEP_ROMFS_INIT) {
            static const char *save_data_txt = "ROM FS starting...";
            graphics_draw_text(disp, valign(save_data_txt), 120 * scr_scale, save_data_txt);
            display_show(disp);

            uint32_t fw_size = n64cart_fw_size();
            syslog(LOG_INFO, "flash_map: %d, flash_list: %d, fw_size: %d", romfs_flash_map_size, romfs_flash_list_size, fw_size);
            syslog(LOG_INFO, "flash_map  ptr %p", romfs_flash_map);
            syslog(LOG_INFO, "flash_list ptr %p", romfs_flash_list);

            if (!used_flash_chip || !romfs_flash_map || !romfs_flash_list ||
                    !romfs_start(fw_size, used_flash_chip->rom_size * 1024 * 1024, romfs_flash_map, romfs_flash_list)) {
                syslog(LOG_ERR, "Cannot start romfs!");
                romfs_ready = false;
            } else {
                if (newlib_romfs_init()) {
                    romfs_ready = true;
                    reset_directory_stack();
                    refresh_file_list();
                } else {
                    syslog(LOG_ERR, "Can't init newlib filesystem support!");
                    romfs_ready = false;
                }
                menu_sel = 0;
            }

            show_md5((uint8_t *)romfs_flash_map, romfs_flash_map_size);

            update_romfs_free_text();
            update_path_text();

            do_step = STEP_LOAD_BACKGROUND;
            continue;
        }

        if (do_step == STEP_LOAD_BACKGROUND) {
            static const char *save_data_txt = "Loading background...";
            graphics_draw_text(disp, valign(save_data_txt), 120 * scr_scale, save_data_txt);
            display_show(disp);

            load_background_image();

            do_step = STEP_SAVE_GAMESAVE;
            continue;
        }

        if (do_step == STEP_SAVE_GAMESAVE) {
            char save_name[64] = { 0 };
            uint32_t save_addr = 0;
            int save_size = 0;
            uint8_t md5_old[16];

            do_step = STEP_FINISH;

            // copy save data from cartridge on reset button and set default save data configuration
            syslog(LOG_INFO, "reset type %d", sys_reset_type());
            syslog(LOG_INFO, "switch to SRAM mode");
            n64cart_sram_mode();
            n64cart_sram_unlock();
            if (sys_reset_type() == RESET_WARM) {
                syslog(LOG_INFO, "get eeprom data");

                save_addr = io_read(N64CART_RMRAM);
                save_size = io_read(N64CART_RMRAM + 4);
                if (save_addr && save_size) {
                    for (int i = 0; i < sizeof(save_name); i += 4) {
                        *((uint32_t *) &save_name[i]) = io_read(N64CART_RMRAM + 8 + i);
                    }

                    for (int i = 0; i < 16; i += 4) {
                        *((uint32_t *) &md5_old[i]) = io_read(N64CART_RMRAM + 8 + sizeof(save_name) + i);
                    }

                    if (save_addr && save_size && save_name[0]) {
                        //              dma_wait();
                        //              data_cache_hit_writeback_invalidate(save_data, sizeof(save_data));
                        //              dma_read(save_data, N64CART_EEPROM, sizeof(save_data));
                        for (int i = 0; i < save_size; i += 4) {
                            *((uint32_t *) &save_data[i]) = io_read(save_addr + i);
                        }
                    }
                }
            }
            io_write(N64CART_RMRAM, 0);
            n64cart_sram_lock();
            n64cart_eeprom_16kbit(true);

            if (save_addr && save_size && save_name[0]) {
                graphics_draw_box(disp, 40 * scr_scale, 110 * scr_scale, (320 - 40 * 2) * scr_scale, 50 * scr_scale, 0x00000080);
                graphics_draw_box(disp, 45 * scr_scale, 115 * scr_scale, (320 - 45 * 2) * scr_scale, 40 * scr_scale, 0x77777780);

                static const char *save_data_txt = "Writing save file...";
                graphics_draw_text(disp, valign(save_data_txt), 120 * scr_scale, save_data_txt);
                display_show(disp);

                syslog(LOG_INFO, "save name: %s, pi_addr %08lX, size %d", save_name, save_addr, save_size);

                uint8_t md5_actual[16] = {0};
                calc_md5(save_data, save_size, md5_actual);
                print_bytes(md5_old, "old save file");
                print_bytes(md5_actual, "new save file");

                if (memcmp(md5_old, md5_actual, 16)) {
                    char save_full_path[ROMFS_PATH_MAX + 8];
                    build_romfs_prefixed_path(save_name, save_full_path, sizeof(save_full_path));

                    remove(save_full_path);
                    if (save_size <= 2048) {
                        // eeprom byte swap
                        for (int i = 0; i < save_size; i += 2) {
                            uint8_t tmp = save_data[i];
                            save_data[i] = save_data[i + 1];
                            save_data[i + 1] = tmp;
                        }
                    } else {
                        // sram word swap
                        for (int i = 0; i < save_size; i += 4) {
                            uint8_t tmp = save_data[i];
                            save_data[i] = save_data[i + 3];
                            save_data[i + 3] = tmp;
                            tmp = save_data[i + 2];
                            save_data[i + 2] = save_data[i + 1];
                            save_data[i + 1] = tmp;
                        }
                    }

                    if (ensure_parent_directory(save_name) == 0) {
                        FILE *save_file = fopen(save_full_path, "wb");
                        if (save_file) {
                            size_t remaining = (size_t)save_size;
                            size_t offset = 0;
                            bool error = false;

                            while (remaining > 0) {
                                size_t chunk = remaining > 4096 ? 4096 : remaining;
                                size_t wrote = fwrite(&save_data[offset], 1, chunk, save_file);
                                if (wrote != chunk) {
                                    error = true;
                                    break;
                                }
                                remaining -= wrote;
                                offset += wrote;
                            }

                            if (fflush(save_file) != 0) {
                                error = true;
                            }

                            if (fclose(save_file) != 0) {
                                error = true;
                            }

                            if (error) {
                                syslog(LOG_ERR, "error write save file, delete");
                                remove(save_full_path);
                            } else {
                                syslog(LOG_INFO, "save file created");
                            }
                        } else {
                            syslog(LOG_ERR, "unable to open %s for writing (errno %d)", save_full_path, errno);
                        }
                    } else {
                        syslog(LOG_ERR, "unable to create parent directories for %s", save_name);
                    }
                    refresh_file_list();
                }

                save_addr = 0;
                save_size = 0;
                save_name[0] = 0;
                usbd_start();
                continue;
            }
            usbd_start();
        }

        /* Scan for User input */
        joypad_poll();
        joypad_buttons_t pressed = joypad_get_buttons_pressed(JOYPAD_PORT_1);
        joypad_buttons_t held = joypad_get_buttons_held(JOYPAD_PORT_1);

        if (pressed.z) {
            hide_menu = !hide_menu;
        }

        if (hide_menu) {
            display_show(disp);
            continue;
        }

        snprintf(txt_tv_type_msg, sizeof(txt_tv_type_msg), "%s mode, default %s save",
                 tv_type_str[get_tv_type()], default_save_names[default_save_idx]);

        {
            struct manager_rtc_tm rtc_tm;
            manager_epoch_to_tm(n64cart_rtc_get(), &rtc_tm);
            snprintf(txt_rtc_time, sizeof(txt_rtc_time), "RTC: %04d-%02d-%02d %02d:%02d:%02d",
                     rtc_tm.year, rtc_tm.month, rtc_tm.day, rtc_tm.hour, rtc_tm.min, rtc_tm.sec);
        }

        /* Text */
        graphics_draw_text(disp, valign(txt_title_1), 10 * scr_scale, txt_title_1);
        graphics_draw_text(disp, valign(txt_title_2), 20 * scr_scale, txt_title_2);

        graphics_draw_text(disp, valign(txt_tv_type_msg), 30 * scr_scale, txt_tv_type_msg);
        graphics_draw_text(disp, valign(txt_rom_info), 40 * scr_scale, txt_rom_info);
        graphics_draw_text(disp, valign(txt_romfs_free), 50 * scr_scale, txt_romfs_free);
        graphics_draw_text(disp, valign(txt_current_path), 60 * scr_scale, txt_current_path);
        graphics_draw_text(disp, valign(txt_rtc_time), 70 * scr_scale, txt_rtc_time);

        graphics_draw_text(disp, valign(txt_menu_info_1), 90 * scr_scale, txt_menu_info_1);
        graphics_draw_text(disp, valign(txt_menu_info_2), 100 * scr_scale, txt_menu_info_2);

        if (pressed.a) {
            graphics_draw_box(disp, 40 * scr_scale, 110 * scr_scale, (320 - 40 * 2) * scr_scale, 50 * scr_scale, 0x00000080);
            graphics_draw_box(disp, 45 * scr_scale, 115 * scr_scale, (320 - 45 * 2) * scr_scale, 40 * scr_scale, 0x77777780);

            if (files[menu_sel].is_parent) {
                if (pop_directory()) {
                    refresh_file_list();
                    update_path_text();
                    update_romfs_free_text();
                    menu_sel = 0;
                }
                display_show(disp);
                continue;
            } else if (files[menu_sel].is_dir) {
                if (push_directory(files[menu_sel].name)) {
                    refresh_file_list();
                    update_path_text();
                    update_romfs_free_text();
                    menu_sel = 0;
                }
                display_show(disp);
                continue;
            } else if (!check_file_extension(files[menu_sel].name, "JPG") || !check_file_extension(files[menu_sel].name, "JPEG") ||
                       !check_file_extension(files[menu_sel].name, "PNG") || !check_file_extension(files[menu_sel].name, "TGA") ||
                       !check_file_extension(files[menu_sel].name, "BMP") || !check_file_extension(files[menu_sel].name, "GIF") ||
                       !check_file_extension(files[menu_sel].name, "PIC") || !check_file_extension(files[menu_sel].name, "PNM") ||
                       !check_file_extension(files[menu_sel].name, "PPM") || !check_file_extension(files[menu_sel].name, "PGM")) {

                syslog(LOG_INFO, "Menu image open: sel=%d/%d name='%s' path='%s' size=%lu", menu_sel, num_files,
                       files[menu_sel].name, files[menu_sel].path, (unsigned long)files[menu_sel].size);

                static const char *text = "Loading image...";
                graphics_draw_text(disp, valign(text), 120 * scr_scale, text);

                display_show(disp);

                if (ensure_image_decode_arena()) {
                    image_view(files[menu_sel].path, scr_width, scr_height, scr_scale);
                }

                continue;
            } else if (!check_file_extension(files[menu_sel].name, "Z64") || !check_file_extension(files[menu_sel].name, "V64") ||
                       !check_file_extension(files[menu_sel].name, "N64")) {
                run_rom(disp, files[menu_sel].path, NULL, 0, 0);
                static const char *fopen_error_1 = "Can't open ROM file!";
                graphics_draw_text(disp, valign(fopen_error_1), 120 * scr_scale, fopen_error_1);
            } else if (!check_file_extension(files[menu_sel].name, "NES")) {
                run_rom(disp, "/emuls/neon64bu.rom", files[menu_sel].path, 0x200000, 6);
                static const char *fopen_error_1 = "NES emulation error!";
                graphics_draw_text(disp, valign(fopen_error_1), 120 * scr_scale, fopen_error_1);
            } else if (!check_file_extension(files[menu_sel].name, "SFC") || !check_file_extension(files[menu_sel].name, "SMC")) {
                run_rom(disp, "/emuls/sodium64.z64", files[menu_sel].path, 0x200000, 2);
                static const char *fopen_error_1 = "SNES emulation error!";
                graphics_draw_text(disp, valign(fopen_error_1), 120 * scr_scale, fopen_error_1);
            } else if (!check_file_extension(files[menu_sel].name, "GB")) {
                run_rom(disp, "/emuls/gb.v64", files[menu_sel].path, 0x200000, 5);
                static const char *fopen_error_1 = "GB emulation error!";
                graphics_draw_text(disp, valign(fopen_error_1), 120 * scr_scale, fopen_error_1);
            } else if (!check_file_extension(files[menu_sel].name, "GBC")) {
                run_rom(disp, "/emuls/gbc.v64", files[menu_sel].path, 0x200000, 5);
                static const char *fopen_error_1 = "GBC emulation error!";
                graphics_draw_text(disp, valign(fopen_error_1), 120 * scr_scale, fopen_error_1);
            } else if (!check_file_extension(files[menu_sel].name, "SMS") || !check_file_extension(files[menu_sel].name, "GG") ||
                       !check_file_extension(files[menu_sel].name, "SG")) {
                run_rom(disp, "/emuls/TotalSMS.z64", files[menu_sel].path, 0x200000, 6);
                static const char *fopen_error_1 = "SEGA 8bit emulation error!";
                graphics_draw_text(disp, valign(fopen_error_1), 120 * scr_scale, fopen_error_1);
            } else {
                static const char *fopen_error_1 = "Wrong ROM file extension!";
                graphics_draw_text(disp, valign(fopen_error_1), 120 * scr_scale, fopen_error_1);
            }

            static const char *fopen_error_2 = "Press (B) to continue";
            graphics_draw_text(disp, valign(fopen_error_2), 130 * scr_scale, fopen_error_2);
            display_show(disp);

            while (1) {
                joypad_poll();
                joypad_buttons_t pressed = joypad_get_buttons_pressed(JOYPAD_PORT_1);

                if (pressed.b) {
                    break;
                }
            }

            continue;
        } else if (pressed.c_up) {
            default_save_idx = (default_save_idx + 1) % (int)(sizeof(default_save_types) / sizeof(default_save_types[0]));
        } else if (pressed.c_right) {
            display_show(disp);
            edit_rtc_dialog(is_hires);
            continue;
        }
#ifndef NO_FILE_DELETION
        else if (pressed.c_left) {
            if (files[menu_sel].is_parent && files[menu_sel].is_dir) {
                display_show(disp);
                continue;
            }
            static const char *txt_file_del = "Delete file? (A) Yes (B) No";
            static const char *txt_dir_del = "Delete directory? (A) Yes (B) No";
            const char *txt_ask = files[menu_sel].is_dir ? txt_dir_del : txt_file_del;
            graphics_draw_text(disp, valign(txt_ask), 120 * scr_scale, txt_ask);

            display_show(disp);

            while (1) {
                joypad_poll();
                joypad_buttons_t pressed = joypad_get_buttons_pressed(JOYPAD_PORT_1);

                if (pressed.a) {
                    char delete_path[ROMFS_PATH_MAX + 8];
                    build_romfs_prefixed_path(files[menu_sel].path, delete_path, sizeof(delete_path));

                    if (files[menu_sel].is_dir) {
                        if (rmdir(delete_path) != 0) {
                            if (errno == ENOTEMPTY) {
                                /*
                                 * FIXME: surface a user-visible warning when the directory is not empty.
                                 */
                            } else {
                                syslog(LOG_ERR, "failed to remove directory %s (errno %d)", delete_path, errno);
                            }
                        }
                    } else {
                        if (remove(delete_path) != 0) {
                            syslog(LOG_ERR, "failed to remove file %s (errno %d)", delete_path, errno);
                        }
                    }
                    refresh_file_list();
                    update_path_text();
                    update_romfs_free_text();
                    if (menu_sel >= num_files) {
                        menu_sel = num_files - 1;
                    }
                    break;
                } else if (pressed.b) {
                    break;
                }
            }

            continue;
        }
#endif
        int menu_page_size = 10;

        if (keys_delay_counter > 0) {
            keys_delay_counter--;
        }

        if (menu_sel > 0 && (pressed.d_up || (held.d_up && !keys_delay_counter))) {
            menu_sel--;
            keys_delay_counter = KEYS_DELAY * (is_hires ? 1 : 4);
        } else if (menu_sel < (num_files - 1) && (pressed.d_down || (held.d_down && !keys_delay_counter))) {
            menu_sel++;
            keys_delay_counter = KEYS_DELAY * (is_hires ? 1 : 4);
        } else if (menu_sel >= menu_page_size && (pressed.l || (held.l && !keys_delay_counter))) {
            menu_sel -= menu_page_size;
            keys_delay_counter = KEYS_DELAY * (is_hires ? 1 : 4);
        } else if ((menu_sel - menu_sel % menu_page_size) + menu_page_size < num_files && (pressed.r || (held.r
                   && !keys_delay_counter))) {
            menu_sel += menu_page_size;
            menu_sel = (menu_sel < num_files) ? menu_sel : (num_files - 1);
            keys_delay_counter = KEYS_DELAY * (is_hires ? 1 : 4);
        }

        int first_file = menu_sel - menu_sel % menu_page_size;
        int total_files_to_show = first_file + menu_page_size;
        total_files_to_show = (total_files_to_show > num_files) ? num_files : total_files_to_show;

        for (int i = first_file; i < total_files_to_show; i++) {
            const char *label = files[i].name[0] ? files[i].name : "";
            char display_buf[ROMFS_MAX_NAME_LEN + 4];
            if (files[i].is_parent) {
                label = "..";
            } else if (files[i].is_dir) {
                snprintf(display_buf, sizeof(display_buf), "%s/", files[i].name);
                label = display_buf;
            }

            if (i == menu_sel) {
                int str_px_max_with = 26 * font_width * scr_scale;
                int str_px_width = strlen(label) * font_width * scr_scale;

                if (str_px_width > str_px_max_with) {
                    files[i].scroll_pos -= files[i].scroll_dir;
                    if (files[i].scroll_dir > 0) {
                        if (str_px_width + files[i].scroll_pos == str_px_max_with) {
                            files[i].scroll_dir = -1;
                        }
                    } else {
                        if (files[i].scroll_pos == 0) {
                            files[i].scroll_dir = 1;
                        }
                    }
                }
                sprintf(tStr, "%02d:*", i);
            } else {
                if (files[i].scroll_pos != 0) {
                    files[i].scroll_pos += (files[i].scroll_pos > 0) ? -1 : 1;

                } else {
                    files[i].scroll_dir = 1;
                    files[i].scroll_delay = FILE_NAME_SCROLL_DELAY;
                }
                sprintf(tStr, "%02d: ", i);
            }
            graphics_draw_text(disp, 40 * scr_scale, (120 + (i - first_file) * 10) * scr_scale, tStr);
            surface_t text_fb = surface_make_sub(disp, (40 + 4 * font_width) * scr_scale, (120 + (i - first_file) * 10) * scr_scale,
                                                 font_width * 26 * scr_scale, 10 * scr_scale);
            graphics_draw_text(&text_fb, files[i].scroll_pos, 0, label);
        }

        if (pressed.start) {
#ifdef DISABLE_RGB_LED
            static int led_on = 0;
            led_on = !led_on;
            if (led_on) {
                syslog(LOG_INFO, "led on");
            } else {
                syslog(LOG_INGO, "led off");
            }
            io_write(N64CART_LED_CTRL, led_on);
#else
            static int led_cnt = 0;
            static uint32_t led_colors[] = { 0xff0000, 0x00ff00, 0x0000ff, 0x000000 };
            syslog(LOG_INFO, "led");
            io_write(N64CART_LED_CTRL, led_colors[led_cnt++]);
            led_cnt &= 0x03;
#endif
        }

        display_show(disp);
    }
}
