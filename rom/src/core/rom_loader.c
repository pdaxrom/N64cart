/**
 * Copyright (c) 2022-2026 sashz /pdaXrom.org/
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <ctype.h>
#include <errno.h>
#include <libdragon.h>
#include <stdio.h>
#include <string.h>

#include "../../../fw/romfs/romfs.h"
#include "ext/cic.h"
#include "ext/shell_utils.h"
#include "md5.h"
#include "n64cart.h"
#include "syslog.h"
#include "core/bootenv.h"
#include "core/cheats.h"
#include "core/config.h"
#include "core/rom_db.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/usb_mgr.h"

#define ROM_LOADER_SAVE_NAME_MAX      128
#define N64CART_RMRAM_FLAGS_OFF       160
#define N64CART_SKIP_AUTOBOOT_MAGIC   0x4E4F4142 /* "NOAB" */

static uint8_t __attribute__((aligned(16))) save_data[131072];
static uint16_t rom_lookup[ROMFS_FLASH_SECTOR * 4];
static cheat_list_t auto_cheats;
static uint32_t gs_boot_codes[65 * 2];
static uint32_t gs_ingame_codes[(CHEATS_MAX_LINES + 1) * 2];

uint8_t *rom_loader_save_buffer(void)
{
    return save_data;
}

int rom_loader_infer_save_type_from_file(const char *path)
{
    if (!path || path[0] == '\0') {
        return ROM_SAVE_NONE;
    }

    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return ROM_SAVE_NONE;
    }
    uint32_t sz = file.entry.size;
    romfs_close_file(&file);

    const char *base = romfs_mgr_basename(api_path);
    if (romfs_mgr_has_ext(base, "SRA")) {
        if (sz == 32768) {
            return ROM_SAVE_SRAM_256K;
        }
        if (sz == 98304) {
            return ROM_SAVE_SRAM_768K;
        }
        if (sz == 131072) {
            return ROM_SAVE_SRAM_1M;
        }
    } else if (romfs_mgr_has_ext(base, "FLA")) {
        if (sz == 131072) {
            return ROM_SAVE_FLASH_1M;
        }
    } else if (romfs_mgr_has_ext(base, "EEP")) {
        if (sz == 512) {
            return ROM_SAVE_EEPROM_4K;
        }
        if (sz == 2048) {
            return ROM_SAVE_EEPROM_16K;
        }
    }
    return ROM_SAVE_NONE;
}

static void calc_md5(uint8_t *buf, size_t size, uint8_t md5_out[16])
{
    md5_context ctx;
    md5_init(&ctx);
    md5_digest(&ctx, buf, size);
    memset(md5_out, 0, 16);
    md5_output(&ctx, md5_out);
}

static void log_md5(const uint8_t bytes[16], const char *title)
{
    char hex[33] = { 0 };
    for (int i = 0; i < 16; i++) {
        snprintf(&hex[i * 2], 3, "%02X", bytes[i]);
    }
    syslog(LOG_INFO, "%s md5: %s", title, hex);
}

static rom_format_t detect_rom_format(const uint8_t hdr[64])
{
    if (hdr[0] == 0x37 && hdr[1] == 0x80) {
        return ROM_FORMAT_V64;
    }
    if (hdr[0] == 0x40 && hdr[1] == 0x12 && hdr[2] == 0x37 && hdr[3] == 0x80) {
        return ROM_FORMAT_N64;
    }
    if (hdr[0] == 0x80) {
        return ROM_FORMAT_Z64;
    }
    return ROM_FORMAT_INVALID;
}

static const char *rom_format_error(rom_format_t fmt)
{
    switch (fmt) {
    case ROM_FORMAT_Z64:
        return NULL;
    case ROM_FORMAT_V64:
        return "Byte-swapped .v64 (need .z64)";
    case ROM_FORMAT_N64:
        return "Little-endian .n64 (need .z64)";
    default:
        return "Invalid N64 ROM header!";
    }
}

static void parse_rom_header(const uint8_t hdr[64], rom_info_t *info)
{
    memset(info, 0, sizeof(*info));
    info->format = detect_rom_format(hdr);
    info->save_type = ROM_SAVE_NONE;

    if (info->format != ROM_FORMAT_Z64) {
        return;
    }

    bool id_valid = true;
    for (int i = 0; i < 4; i++) {
        if (!isalnum((unsigned char)hdr[0x3b + i])) {
            id_valid = false;
            break;
        }
    }
    if (id_valid) {
        memcpy(info->game_id, &hdr[0x3b], 4);
        info->game_id[4] = '\0';
    }
    info->revision = hdr[0x3f];

    if (hdr[0x3c] == 'E' && hdr[0x3d] == 'D') {
        static const uint8_t save_type_conv[16] = {
            ROM_SAVE_NONE,       ROM_SAVE_EEPROM_4K, ROM_SAVE_EEPROM_16K, ROM_SAVE_SRAM_256K,
            ROM_SAVE_SRAM_768K,  ROM_SAVE_FLASH_1M,  ROM_SAVE_SRAM_1M,    ROM_SAVE_NONE,
            ROM_SAVE_NONE,       ROM_SAVE_NONE,      ROM_SAVE_NONE,       ROM_SAVE_NONE,
            ROM_SAVE_NONE,       ROM_SAVE_NONE,      ROM_SAVE_NONE,       ROM_SAVE_NONE,
        };
        info->is_ed_header = true;
        info->detected = true;
        info->save_type = save_type_conv[hdr[0x3f] >> 4];
        return;
    }

    if (id_valid) {
        info->detected = rom_db_lookup((const char *)&hdr[0x3b], (char)hdr[0x3e],
                                       hdr[0x3f], &info->save_type);
    }
}

bool rom_loader_inspect(const char *path, rom_info_t *info)
{
    if (!path || !info) {
        return false;
    }
    memset(info, 0, sizeof(*info));
    info->format = ROM_FORMAT_INVALID;

    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return false;
    }

    uint8_t hdr[64];
    bool ok = (file.entry.size >= 4096) && (romfs_read_file(hdr, sizeof(hdr), &file) == sizeof(hdr));
    romfs_close_file(&file);

    if (!ok) {
        return true;
    }

    parse_rom_header(hdr, info);
    return true;
}

static int detect_rom_cic_id(uint16_t first_sector, int fallback_cic_id, bool *out_official_cic)
{
    uint32_t rom_start = (uint32_t)first_sector << 12;

    romfs_mgr_flash_lock();
    flash_mode(0);
    flash_read(rom_start + 0x40, save_data, IPL3_LENGTH);
    flash_mode(1);
    romfs_mgr_flash_unlock();

    cic_type_t type = cic_detect(save_data);
    if (out_official_cic) {
        *out_official_cic = true;
    }
    switch (type) {
    case CIC_6101:
        return 1;
    case CIC_6102_7101:
    case CIC_7102:
        return 2;
    case CIC_x103:
        return 3;
    case CIC_x105:
        return 5;
    case CIC_x106:
        return 6;
    default:
        if (out_official_cic) {
            *out_official_cic = false;
        }
        return fallback_cic_id;
    }
}

static void append_filename_stem(char *dst, size_t dst_size, const char *filename)
{
    const char *dot = strrchr(filename, '.');
    size_t stem_len = dot ? (size_t)(dot - filename) : strlen(filename);
    size_t cur = strlen(dst);

    if (cur + 1 >= dst_size) {
        return;
    }

    size_t avail = dst_size - 1 - cur;
    if (stem_len > avail) {
        stem_len = avail;
    }
    memcpy(dst + cur, filename, stem_len);
    dst[cur + stem_len] = '\0';
}

static void write_rom_lookup_table(const uint16_t *table)
{
    n64cart_sram_unlock();
    for (uint32_t i = 0; i < ROMFS_FLASH_SECTOR * 4; i += 2) {
        uint32_t data = ((uint32_t)table[i] << 16) | table[i + 1];
        io_write(N64CART_ROM_LOOKUP + (i << 1), data);
    }
    n64cart_sram_lock();
}

static bool romfs_file_exists(const char *path)
{
    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));
    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return false;
    }
    romfs_close_file(&file);
    return true;
}

static void swap_save_buffer(int save_size)
{
    if (save_size <= 2048) {
        for (int i = 0; i < save_size; i += 2) {
            uint8_t tmp = save_data[i];
            save_data[i] = save_data[i + 1];
            save_data[i + 1] = tmp;
        }
    } else {
        for (int i = 0; i < save_size; i += 4) {
            uint8_t tmp = save_data[i];
            save_data[i] = save_data[i + 3];
            save_data[i + 3] = tmp;
            tmp = save_data[i + 2];
            save_data[i + 2] = save_data[i + 1];
            save_data[i + 1] = tmp;
        }
    }
}

void rom_loader_flush_warm_save(rom_loader_status_cb_t on_status, void *user_data)
{
    char save_name[ROM_LOADER_SAVE_NAME_MAX] = { 0 };
    uint32_t save_addr = 0;
    int save_size = 0;
    uint8_t md5_old[16] = { 0 };

    syslog(LOG_INFO, "reset type %d", sys_reset_type());
    syslog(LOG_INFO, "switch to SRAM mode");
    n64cart_sram_mode();
    n64cart_sram_unlock();

    if (sys_reset_type() == RESET_WARM) {
        syslog(LOG_INFO, "get save data from RMRAM");
        save_addr = io_read(N64CART_RMRAM);
        save_size = (int)io_read(N64CART_RMRAM + 4);
        if (save_addr && save_size > 0 && save_size <= (int)sizeof(save_data)) {
            for (int i = 0; i < (int)sizeof(save_name); i += 4) {
                *((uint32_t *)&save_name[i]) = io_read(N64CART_RMRAM + 8 + i);
            }
            save_name[sizeof(save_name) - 1] = '\0';

            for (int i = 0; i < 16; i += 4) {
                *((uint32_t *)&md5_old[i]) = io_read(N64CART_RMRAM + 8 + sizeof(save_name) + i);
            }

            if (save_name[0]) {
                for (int i = 0; i < save_size; i += 4) {
                    *((uint32_t *)&save_data[i]) = io_read(save_addr + i);
                }
            }
        }
    }

    io_write(N64CART_RMRAM, 0);
    n64cart_sram_lock();
    n64cart_sram_256k(false);
    n64cart_eeprom_16kbit(true);

    if (!save_addr || save_size <= 0 || !save_name[0]) {
        return;
    }

    if (on_status) {
        on_status("Writing save file...", user_data);
    }

    syslog(LOG_INFO, "save name: %s, pi_addr %08lX, size %d", save_name,
           (unsigned long)save_addr, save_size);

    uint8_t md5_actual[16] = { 0 };
    calc_md5(save_data, (size_t)save_size, md5_actual);
    log_md5(md5_old, "old save file");
    log_md5(md5_actual, "new save file");

    if (memcmp(md5_old, md5_actual, 16) == 0) {
        return;
    }

    char save_full_path[ROMFS_MGR_PATH_MAX + 8];
    romfs_mgr_build_posix_path(save_name, save_full_path, sizeof(save_full_path));

    remove(save_full_path);
    swap_save_buffer(save_size);

    if (romfs_mgr_ensure_parent_dir(save_name) == 0) {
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

    romfs_mgr_refresh();
}

static const char *run_rom_internal(const char *path, const char *addon_path, int addon_offset,
                                    int addon_save_type, const cheat_list_t *explicit_cheats,
                                    rom_loader_status_cb_t on_status, void *user_data)
{
    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));

    const char *rom_name = romfs_mgr_basename(api_path);

    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return addon_path ? "Missing emulator ROM in /emuls/!" : "Can't open ROM file!";
    }

    uint8_t rom_hdr[64];
    if (file.entry.size < 4096 || romfs_read_file(rom_hdr, sizeof(rom_hdr), &file) != sizeof(rom_hdr)) {
        romfs_close_file(&file);
        return "Invalid N64 ROM header!";
    }

    rom_info_t rom_info;
    parse_rom_header(rom_hdr, &rom_info);
    const char *hdr_err = rom_format_error(rom_info.format);
    if (hdr_err) {
        syslog(LOG_ERR, "ROM %s rejected: %s (magic %02X %02X %02X %02X)",
               api_path, hdr_err, rom_hdr[0], rom_hdr[1], rom_hdr[2], rom_hdr[3]);
        romfs_close_file(&file);
        return hdr_err;
    }

    const uint32_t max_entries = ROMFS_FLASH_SECTOR * 4;
    memset(rom_lookup, 0, sizeof(rom_lookup));
    uint32_t map_size = romfs_read_map_table(rom_lookup, max_entries, &file);
    romfs_close_file(&file);

    static const char *saves_dir = "/saves/";
    char save_name[ROM_LOADER_SAVE_NAME_MAX] = { 0 };
    int cic_id = 2;
    int save_type = ROM_SAVE_NONE;
    int rom_detected = 0;
    bool adv = false;
    bool custom_save_file = false;
    config_bootenv_mode_t bootenv_mode = CONFIG_BOOTENV_OFF;

    rom_opt_t rom_opt;
    bool has_rom_opt = config_get_rom_opt(addon_path ? addon_path : api_path, &rom_opt);

    if (addon_path) {
        char addon_api[ROMFS_MGR_PATH_MAX];
        romfs_mgr_build_api_path(addon_path, addon_api, sizeof(addon_api));
        const char *addon_name = romfs_mgr_basename(addon_api);

        if (romfs_open_path(addon_api, &file, NULL) != ROMFS_NOERR) {
            syslog(LOG_ERR, "Can't open addon file %s!", addon_api);
            return "Can't open game ROM file!";
        }

        if ((romfs_mgr_has_ext(addon_name, "SMC") || romfs_mgr_has_ext(addon_name, "SFC")) &&
                ((file.entry.size & 0x3ff) == 0x200)) {
            romfs_close_file(&file);
            syslog(LOG_ERR, "Headered SNES ROM rejected: %s (size=%lu)",
                   addon_api, (unsigned long)file.entry.size);
            return "Headered SNES ROM (strip 512B header)!";
        }

        uint32_t offset = (uint32_t)addon_offset >> 12;
        if (offset >= max_entries || map_size > offset) {
            romfs_close_file(&file);
            syslog(LOG_ERR, "Emulator %s (pages=%lu) overlaps addon offset 0x%X",
                   api_path, (unsigned long)map_size, (unsigned)addon_offset);
            return "Emulator ROM overlaps addon offset!";
        }

        uint32_t need_sectors = (file.entry.size + ROMFS_FLASH_SECTOR - 1) / ROMFS_FLASH_SECTOR;
        uint32_t addon_map_size = romfs_read_map_table(&rom_lookup[offset],
                                                       max_entries - offset, &file);
        romfs_close_file(&file);

        if (need_sectors > max_entries - offset || addon_map_size < need_sectors) {
            syslog(LOG_ERR, "Addon ROM %s exceeds 64 MB PI map (need=%lu avail=%lu)",
                   addon_api, (unsigned long)need_sectors, (unsigned long)(max_entries - offset));
            return "Game ROM exceeds 64 MB PI map!";
        }

        rom_detected = 1;
        save_type = addon_save_type;
        memset(save_name, 0, sizeof(save_name));
        snprintf(save_name, sizeof(save_name), "%s", saves_dir);
        append_filename_stem(save_name, sizeof(save_name) - 4, rom_name);
        romfs_mgr_safe_append(save_name, sizeof(save_name) - 4, "-");
        append_filename_stem(save_name, sizeof(save_name) - 4, addon_name);
    } else {
        adv = rom_info.is_ed_header;
        rom_detected = rom_info.detected ? 1 : 0;
        save_type = rom_info.save_type;

        if (rom_info.game_id[0] != '\0') {
            snprintf(save_name, sizeof(save_name), "%s%s-%u",
                     saves_dir, rom_info.game_id, (unsigned)rom_info.revision);
        } else {
            memset(save_name, 0, sizeof(save_name));
            snprintf(save_name, sizeof(save_name), "%s", saves_dir);
            append_filename_stem(save_name, sizeof(save_name) - 4, rom_name);
        }
        if (has_rom_opt && rom_opt.save_type != CONFIG_ROM_SAVE_AUTO) {
            save_type = rom_opt.save_type;
            rom_detected = 1;
            adv = false;
            syslog(LOG_INFO, "Per-ROM save override for %s: %d (%s)",
                   api_path, save_type, config_save_code_label(save_type));
        }

        if (has_rom_opt) {
            bootenv_mode = (config_bootenv_mode_t)rom_opt.bootenv_mode;
            if (rom_opt.save_file[0] != '\0') {
                memset(save_name, 0, sizeof(save_name));
                romfs_mgr_safe_copy(save_name, sizeof(save_name), rom_opt.save_file);
                custom_save_file = true;
                if (rom_opt.save_type == CONFIG_ROM_SAVE_AUTO) {
                    int inferred = rom_loader_infer_save_type_from_file(rom_opt.save_file);
                    if (inferred != ROM_SAVE_NONE) {
                        save_type = inferred;
                        rom_detected = 1;
                        adv = false;
                    }
                }
                syslog(LOG_INFO, "Per-ROM save file for %s: %s", api_path, save_name);
            }
            if (bootenv_mode != CONFIG_BOOTENV_OFF &&
                    rom_opt.save_type == CONFIG_ROM_SAVE_AUTO &&
                    (!rom_detected || save_type == ROM_SAVE_NONE)) {
                save_type = ROM_SAVE_SRAM_1M;
                rom_detected = 1;
                adv = false;
            }
        }
    }

    int default_save = config_save_type_code(config_get()->default_save_idx);

    if ((!rom_detected || (adv && save_type == ROM_SAVE_NONE)) && default_save != ROM_SAVE_NONE) {
        if (!custom_save_file) {
            memset(save_name, 0, sizeof(save_name));
            snprintf(save_name, sizeof(save_name), "%s", saves_dir);
            append_filename_stem(save_name, sizeof(save_name) - 4, rom_name);
        }
        save_type = default_save;
        rom_detected = 1;
    }

    bool official_cic = false;
    int detected_cic = detect_rom_cic_id(rom_lookup[0], cic_id, &official_cic);
    if (detected_cic != cic_id) {
        syslog(LOG_INFO, "IPL3 CIC override: table=%d -> detected=%d", cic_id, detected_cic);
        cic_id = detected_cic;
    }

    bool use_cheats = false;
    int boot_code_cnt = 0;
    int ingame_code_cnt = 0;
    if (!addon_path) {
        const cheat_list_t *active_cheats = explicit_cheats;
        if (!active_cheats) {
            if (cheats_load_for_rom(api_path, rom_info.game_id, &auto_cheats) &&
                    cheats_count_enabled(&auto_cheats) > 0) {
                active_cheats = &auto_cheats;
            }
        }
        if (active_cheats) {
            int total_codes = cheats_build_boot_lists(active_cheats,
                                                      gs_boot_codes, 64,
                                                      gs_ingame_codes, CHEATS_MAX_LINES,
                                                      &boot_code_cnt, &ingame_code_cnt);
            if (total_codes > 0) {
                if (!official_cic) {
                    if (explicit_cheats) {
                        syslog(LOG_ERR, "cheats: non-Nintendo IPL3 cannot be patched");
                        return "Cheats require official Nintendo IPL3!";
                    }
                    syslog(LOG_WARNING, "cheats: skipping %d code(s) for non-Nintendo IPL3",
                           total_codes);
                } else {
                    use_cheats = true;
                    syslog(LOG_INFO, "cheats: %d boot, %d in-game code line(s)",
                           boot_code_cnt, ingame_code_cnt);
                }
            }
        }
    }

    syslog(LOG_INFO, "rom detected %d, cic_id %d, save_type %d", rom_detected, cic_id, save_type);

    if (rom_detected) {
        uint8_t erase_byte = 0xff;
        int save_file_size = 0;
        uint32_t pi_addr = 0;

        switch (save_type) {
        case 1:
            if (!custom_save_file) {
                strcat(save_name, ".sra");
            }
            save_file_size = 32768;
            pi_addr = N64CART_SRAM;
            erase_byte = 0;
            break;
        case 2:
            if (!custom_save_file) {
                strcat(save_name, ".sra");
            }
            save_file_size = 131072;
            pi_addr = N64CART_SRAM;
            erase_byte = 0;
            break;
        case 3:
            if (!custom_save_file) {
                strcat(save_name, ".eep");
            }
            save_file_size = 512;
            n64cart_eeprom_16kbit(false);
            pi_addr = N64CART_EEPROM;
            break;
        case 4:
            if (!custom_save_file) {
                strcat(save_name, ".eep");
            }
            save_file_size = 2048;
            n64cart_eeprom_16kbit(true);
            pi_addr = N64CART_EEPROM;
            break;
        case 5:
            if (!custom_save_file) {
                strcat(save_name, ".fla");
            }
            save_file_size = 131072;
            pi_addr = N64CART_SRAM;
            break;
        case 6:
            if (!custom_save_file) {
                strcat(save_name, ".sra");
            }
            save_file_size = 98304;
            pi_addr = N64CART_SRAM;
            erase_byte = 0;
            break;
        default:
            save_name[0] = '\0';
            save_file_size = 0;
            pi_addr = 0;
            break;
        }

        if (bootenv_mode != CONFIG_BOOTENV_OFF &&
                (save_type != ROM_SAVE_SRAM_1M || save_file_size != BOOTENV_SRAM_SIZE)) {
            syslog(LOG_ERR, "bootenv: requires SRAM 1Mbit (current save_type=%d size=%d)",
                   save_type, save_file_size);
            return "IP64 BootEnv requires SRAM 1Mbit!";
        }

        n64cart_sram_unlock();
        io_write(N64CART_RMRAM, pi_addr);
        io_write(N64CART_RMRAM + 4, (uint32_t)save_file_size);

        if (save_name[0] != '\0' && save_file_size > 0) {
            syslog(LOG_INFO, "save name: %s, pi_addr %08lX, size %d",
                   save_name, (unsigned long)pi_addr, save_file_size);

            for (int i = 0; i < (int)sizeof(save_name); i += 4) {
                io_write(N64CART_RMRAM + 8 + i, *((uint32_t *)&save_name[i]));
            }
            n64cart_sram_lock();

            char save_full_path[ROMFS_MGR_PATH_MAX + 8];
            romfs_mgr_build_posix_path(save_name, save_full_path, sizeof(save_full_path));

            FILE *save_file = fopen(save_full_path, "rb");
            if (save_file) {
                if (on_status) {
                    on_status("Reading save file...", user_data);
                }

                int rbytes = 0;
                while (rbytes < save_file_size) {
                    size_t chunk = (size_t)(save_file_size - rbytes);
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
                    syslog(LOG_ERR, "save read failed (%d/%d bytes), abort ROM launch",
                           rbytes, save_file_size);
                    n64cart_sram_unlock();
                    io_write(N64CART_RMRAM, 0);
                    io_write(N64CART_RMRAM + 4, 0);
                    n64cart_sram_lock();
                    return "Failed to read save file!";
                }

                swap_save_buffer(rbytes);
            } else {
                if (errno != ENOENT) {
                    syslog(LOG_ERR, "save open failed (errno %d), abort ROM launch", errno);
                    n64cart_sram_unlock();
                    io_write(N64CART_RMRAM, 0);
                    io_write(N64CART_RMRAM + 4, 0);
                    n64cart_sram_lock();
                    return "Failed to open save file!";
                }
                syslog(LOG_INFO, "No save dump, init save RAM with 0x%02X", erase_byte);
                memset(save_data, erase_byte, sizeof(save_data));
            }

            if (bootenv_mode == CONFIG_BOOTENV_CLEAR) {
                memset(save_data, 0, BOOTENV_BYTES);
                syslog(LOG_INFO, "bootenv: cleared header bytes 0..511 in SRAM");
            } else if (bootenv_mode == CONFIG_BOOTENV_OVERRIDE) {
                char env_path[ROMFS_MGR_PATH_MAX];
                bootenv_default_env_path(api_path, env_path, sizeof(env_path));
                static bootenv_list_t env_list;
                bool env_exists = false;
                bootenv_load_env_file(env_path, &env_list, &env_exists);
                uint32_t plen = 0;
                uint32_t crc = 0;
                if (!bootenv_encode_block(&env_list, save_data, &plen, &crc)) {
                    syslog(LOG_ERR, "bootenv: failed to encode %s", env_path);
                    n64cart_sram_unlock();
                    io_write(N64CART_RMRAM, 0);
                    io_write(N64CART_RMRAM + 4, 0);
                    n64cart_sram_lock();
                    return "Failed to encode IP64 BootEnv!";
                }
                syslog(LOG_INFO, "bootenv: injected %d var(s) from %s (len=%lu crc=%08lX)",
                       env_list.count, env_path, (unsigned long)plen, (unsigned long)crc);
            }

            uint8_t md5_actual[16] = { 0 };
            calc_md5(save_data, (size_t)save_file_size, md5_actual);
            log_md5(md5_actual, "save file");

            n64cart_sram_unlock();
            for (int i = 0; i < 16; i += 4) {
                io_write(N64CART_RMRAM + 8 + sizeof(save_name) + i, *((uint32_t *)&md5_actual[i]));
            }
            for (int i = 0; i < save_file_size; i += 4) {
                io_write(pi_addr + i, *((uint32_t *)&save_data[i]));
            }
        }
        n64cart_sram_lock();
    } else {
        n64cart_sram_unlock();
        io_write(N64CART_RMRAM, 0);
        n64cart_sram_lock();
    }

    write_rom_lookup_table(rom_lookup);

    if (save_type == ROM_SAVE_FLASH_1M) {
        syslog(LOG_INFO, "switch to Flash RAM mode");
        n64cart_sram_256k(false);
        n64cart_fram_mode();
    } else {
        n64cart_sram_256k(save_type == ROM_SAVE_SRAM_256K);
        if (save_type == ROM_SAVE_EEPROM_4K) {
            n64cart_eeprom_16kbit(false);
        } else if (save_type == ROM_SAVE_EEPROM_16K) {
            n64cart_eeprom_16kbit(true);
        }
    }

    uint32_t boot_tv_type = (uint32_t)get_tv_type();
    if (has_rom_opt) {
        switch ((config_tv_mode_t)rom_opt.tv_mode) {
        case CONFIG_TV_NTSC:
            boot_tv_type = TV_NTSC;
            break;
        case CONFIG_TV_PAL:
            boot_tv_type = TV_PAL;
            break;
        case CONFIG_TV_MPAL:
            boot_tv_type = TV_MPAL;
            break;
        default:
            break;
        }
    }

    set_force_tv(0);
    OS_INFO->tv_type = boot_tv_type;
    OS_INFO->reset_type = RESET_COLD;
    OS_INFO->mem_size = get_memory_size();

    syslog(LOG_INFO, "boot cic_id=%d tv=%ld mem=%ld",
           cic_id, OS_INFO->tv_type, OS_INFO->mem_size);

    joypad_close();
    display_close();
    vi_close();
    usb_mgr_finish();
    disable_interrupts();

    if (use_cheats) {
        simulate_boot_cheats((uint32_t)cic_id, 2, gs_boot_codes, gs_ingame_codes);
    } else {
        simulate_boot((uint32_t)cic_id, 2);
    }
    return NULL;
}

bool rom_loader_can_launch(const char *path)
{
    if (!path || path[0] == '\0') {
        return false;
    }
    file_kind_t kind = romfs_mgr_classify(romfs_mgr_basename(path), false);
    return kind == FILE_KIND_N64_ROM || kind == FILE_KIND_EMU_ROM;
}

const char *rom_loader_launch_with_cheats(const char *path, const cheat_list_t *cheats,
                                          rom_loader_status_cb_t on_status, void *user_data)
{
    if (!path || path[0] == '\0') {
        return "Invalid ROM path!";
    }

    const char *name = romfs_mgr_basename(path);
    if (romfs_mgr_has_ext(name, "Z64") || romfs_mgr_has_ext(name, "V64") ||
            romfs_mgr_has_ext(name, "N64")) {
        return run_rom_internal(path, NULL, 0, 0, cheats, on_status, user_data);
    }

    return "Cheats are only supported for N64 ROMs!";
}

const char *rom_loader_launch(const char *path, rom_loader_status_cb_t on_status, void *user_data)
{
    if (!path || path[0] == '\0') {
        return "Invalid ROM path!";
    }

    const char *name = romfs_mgr_basename(path);

    if (romfs_mgr_has_ext(name, "Z64") || romfs_mgr_has_ext(name, "V64") ||
            romfs_mgr_has_ext(name, "N64")) {
        return run_rom_internal(path, NULL, 0, 0, NULL, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "NES")) {
        return run_rom_internal("/emuls/neon64bu.rom", path, 0x200000,
                                ROM_SAVE_SRAM_768K, NULL, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "SFC") || romfs_mgr_has_ext(name, "SMC")) {
        return run_rom_internal("/emuls/sodium64.z64", path, 0x200000,
                                ROM_SAVE_SRAM_256K, NULL, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "GB")) {
        const char *emu = romfs_file_exists("/emuls/gb.v64") ? "/emuls/gb.v64" : "/emuls/gbc.v64";
        return run_rom_internal(emu, path, 0x200000, ROM_SAVE_FLASH_1M, NULL, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "GBC")) {
        const char *emu = romfs_file_exists("/emuls/gbc.v64") ? "/emuls/gbc.v64" : "/emuls/gb.v64";
        return run_rom_internal(emu, path, 0x200000, ROM_SAVE_FLASH_1M, NULL, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "SMS") || romfs_mgr_has_ext(name, "GG") ||
            romfs_mgr_has_ext(name, "SG")) {
        int save_type = romfs_mgr_has_ext(name, "SG") ? ROM_SAVE_NONE : ROM_SAVE_SRAM_256K;
        const char *emu = romfs_file_exists("/emuls/smsPlus64.z64")
                          ? "/emuls/smsPlus64.z64"
                          : "/emuls/TotalSMS.z64";
        return run_rom_internal(emu, path, 0x200000, save_type, NULL, on_status, user_data);
    }

    return "Unsupported ROM extension!";
}

bool rom_loader_consume_skip_autoboot(void)
{
    n64cart_sram_unlock();
    uint32_t flag = io_read(N64CART_RMRAM + N64CART_RMRAM_FLAGS_OFF);
    if (flag == N64CART_SKIP_AUTOBOOT_MAGIC) {
        io_write(N64CART_RMRAM + N64CART_RMRAM_FLAGS_OFF, 0);
    }
    n64cart_sram_lock();
    return flag == N64CART_SKIP_AUTOBOOT_MAGIC;
}

bool rom_loader_reboot_manager(void)
{
    romfs_file file;
    if (romfs_open_path("/n64cart-manager.z64", &file, NULL) != ROMFS_NOERR) {
        syslog(LOG_ERR, "reboot_manager: cannot open /n64cart-manager.z64");
        return false;
    }

    memset(rom_lookup, 0, sizeof(rom_lookup));
    romfs_read_map_table(rom_lookup, ROMFS_FLASH_SECTOR * 4, &file);
    romfs_close_file(&file);

    write_rom_lookup_table(rom_lookup);
    n64cart_sram_unlock();
    io_write(N64CART_RMRAM, 0);
    io_write(N64CART_RMRAM + 4, 0);
    io_write(N64CART_RMRAM + N64CART_RMRAM_FLAGS_OFF, N64CART_SKIP_AUTOBOOT_MAGIC);
    n64cart_sram_lock();

    set_force_tv(0);
    OS_INFO->tv_type = get_tv_type();
    OS_INFO->reset_type = RESET_COLD;
    OS_INFO->mem_size = get_memory_size();

    joypad_close();
    display_close();
    vi_close();
    usb_mgr_finish();
    disable_interrupts();

    simulate_boot(2, 2);
    return true;
}
