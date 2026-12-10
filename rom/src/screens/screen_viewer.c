/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <libdragon.h>
#include <string.h>

#include "syslog.h"
#include "core/config.h"
#include "core/romfs_mgr.h"
#include "screens/screen_viewer.h"
#include "ui/ui_core.h"
#include "ui/ui_msgbox.h"
#include "ui/ui_popup.h"
#include "ui/ui_theme.h"

static bool apply_as_background(const char *image_path)
{
    config_set_background(image_path);
    ui_msgbox_status_show("Background", "Saving settings...");
    bool saved = config_save();

    if (saved) {
        ui_msgbox_info("Background", "Background updated!", romfs_mgr_basename(image_path));
    } else {
        ui_msgbox_error("Background", "Applied, but failed to save config", CONFIG_FILE_PATH);
    }
    return true;
}

void screen_viewer_open(const char *image_path)
{
    if (!image_path || image_path[0] == '\0') {
        return;
    }

    syslog(LOG_INFO, "viewer: open '%s'", image_path);
    ui_msgbox_status_show("Image Viewer", "Loading image...");

    if (!ui_bg_load_temp(image_path)) {
        ui_bg_reload();
        ui_msgbox_error("Image Viewer", "Can't open or decode image!", romfs_mgr_basename(image_path));
        return;
    }

    bool applied_as_bg = false;
    bool show_hint = true;
    uint32_t hint_hide_tick = TICKS_READ() + TICKS_FROM_MS(2500);
    bool hint_auto = true;

    ui_dirty_all();

    while (1) {
        ui_input_t in;
        bool reloaded = false;
        ui_poll_events(&in, &reloaded);

        if (reloaded) {
            bool is_dir = false;
            if (!romfs_mgr_exists(image_path, &is_dir) || is_dir) {
                applied_as_bg = true; /* ui_bg_reload already ran during USB reload */
                break;
            }
            if (!ui_bg_load_temp(image_path)) {
                break;
            }
            ui_dirty_all();
        }

        if (show_hint && hint_auto && !TICKS_BEFORE(TICKS_READ(), hint_hide_tick)) {
            show_hint = false;
            hint_auto = false;
            ui_dirty_all();
        }

        if (in.pressed.b || in.mouse.right_pressed) {
            break;
        }
        if (in.pressed.c_left || in.pressed.z || in.mouse.middle_pressed) {
            show_hint = !show_hint;
            hint_auto = false;
            ui_dirty_all();
        }
        if ((in.pressed.a || in.pressed.start || in.mouse.left_pressed) && !config_get()->protect_files) {
            static const char *const items[] = {
                "Set as Background",
                "Back to Image",
                "Close Viewer",
            };
            int sel = ui_popup_run("Image Options", items, 3);
            if (sel == 0) {
                applied_as_bg = apply_as_background(image_path);
            } else if (sel == 2) {
                break;
            }
            ui_dirty_all();
            continue;
        }

        if (ui_dirty_is_view_pending()) {
            ui_frame_t frame;
            if (ui_render_begin(&frame)) {
                if (frame.full_redraw) {
                    ui_draw_bg(frame.disp);

                    if (show_hint) {
                        const char *hint = config_get()->protect_files
                            ? "[C-L]/[Z] Hide Hint   [B] Back"
                            : "[A]/[Start] Options   [B] Back";
                        ui_draw_box(frame.disp, 0, UI_VHEIGHT - 14, UI_VWIDTH, 14, UI_COL_FOOTER_BG);
                        ui_draw_text_centered(frame.disp, 0, UI_VWIDTH, UI_VHEIGHT - 11,
                                              hint, UI_COL_TEXT);
                    }
                }

                ui_render_end(&frame);
            }
        }
    }

    if (!applied_as_bg) {
        ui_bg_reload();
    }
    ui_dirty_all();
}
