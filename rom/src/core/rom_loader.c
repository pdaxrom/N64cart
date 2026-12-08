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
#include "core/config.h"
#include "core/romfs_mgr.h"
#include "core/rom_loader.h"
#include "core/usb_mgr.h"

#define N64CART_RMRAM_FLAGS_OFF       128
#define N64CART_SKIP_AUTOBOOT_MAGIC   0x4E4F4142u /* "NOAB" */

static uint8_t __attribute__((aligned(16))) save_data[131072];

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

static bool get_rom_name(char *name, int size, bool *adv, uint8_t *opts)
{
    n64cart_sram_unlock();
    uint32_t rom_start = (pi_io_read(N64CART_ROM_LOOKUP) >> 16) << 12;
    n64cart_sram_lock();

    romfs_mgr_flash_lock();
    flash_mode(0);
    flash_read(rom_start + 0x3b, (void *)name, 5);
    flash_mode(1);
    romfs_mgr_flash_unlock();

    for (int i = 0; i < 4; i++) {
        if (!isalnum((int)name[i])) {
            return false;
        }
    }

    if (adv) {
        if (!strncmp(name + 1, "ED", 2)) {
            *adv = true;
            if (opts) {
                *opts = (uint8_t)name[4];
            }
        } else {
            *adv = false;
        }
    }

    snprintf(&name[4], (size_t)(size - 4), "-%d", name[4]);
    return true;
}

static int detect_rom_cic_id(int fallback_cic_id)
{
    n64cart_sram_unlock();
    uint32_t rom_start = (pi_io_read(N64CART_ROM_LOOKUP) >> 16) << 12;
    n64cart_sram_lock();

    romfs_mgr_flash_lock();
    flash_mode(0);
    flash_read(rom_start + 0x40, save_data, IPL3_LENGTH);
    flash_mode(1);
    romfs_mgr_flash_unlock();

    cic_type_t type = cic_detect(save_data);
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
        return fallback_cic_id;
    }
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
    char save_name[64] = { 0 };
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
                                    int addon_save_type, rom_loader_status_cb_t on_status,
                                    void *user_data)
{
    romfs_file file;
    char api_path[ROMFS_MGR_PATH_MAX];
    romfs_mgr_build_api_path(path, api_path, sizeof(api_path));

    const char *rom_name = romfs_mgr_basename(api_path);

    if (romfs_open_path(api_path, &file, NULL) != ROMFS_NOERR) {
        return addon_path ? "Missing emulator ROM in /emuls/!" : "Can't open ROM file!";
    }

    uint16_t rom_lookup[ROMFS_FLASH_SECTOR * 4];
    memset(rom_lookup, 0, sizeof(rom_lookup));
    uint32_t map_size = romfs_read_map_table(rom_lookup, sizeof(rom_lookup) / 2, &file);
    romfs_close_file(&file);

    n64cart_sram_unlock();
    for (uint32_t i = 0; i < map_size; i += 2) {
        uint32_t data = ((uint32_t)rom_lookup[i] << 16) | rom_lookup[i + 1];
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
        char addon_api[ROMFS_MGR_PATH_MAX];
        romfs_mgr_build_api_path(addon_path, addon_api, sizeof(addon_api));
        const char *addon_name = romfs_mgr_basename(addon_api);

        if (romfs_open_path(addon_api, &file, NULL) != ROMFS_NOERR) {
            syslog(LOG_ERR, "Can't open addon file %s!", addon_api);
            return "Can't open game ROM file!";
        }

        memset(rom_lookup, 0, sizeof(rom_lookup));
        uint32_t addon_map_size = romfs_read_map_table(rom_lookup, sizeof(rom_lookup) / 2, &file);
        romfs_close_file(&file);

        uint32_t offset = (uint32_t)addon_offset >> 12;
        n64cart_sram_unlock();
        for (uint32_t i = 0; i < addon_map_size; i += 2) {
            uint32_t data = ((uint32_t)rom_lookup[i] << 16) | rom_lookup[i + 1];
            io_write(N64CART_ROM_LOOKUP + ((i + offset) << 1), data);
        }
        n64cart_sram_lock();

        rom_detected = 1;
        save_type = addon_save_type;
        memset(save_name, 0, sizeof(save_name));
        snprintf(save_name, sizeof(save_name), "%s%s", saves_dir, rom_name);
        char *tmp = strrchr(save_name, '.');
        if (tmp) {
            *tmp = '\0';
        }
        romfs_mgr_safe_append(save_name, sizeof(save_name) - 4, "-");
        romfs_mgr_safe_append(save_name, sizeof(save_name) - 4, addon_name);
        tmp = strrchr(save_name, '.');
        if (tmp) {
            *tmp = '\0';
        }
    } else {
        uint8_t opts = 0;
        snprintf(save_name, sizeof(save_name), "%s", saves_dir);
        if (get_rom_name(&save_name[strlen(saves_dir)],
                         (int)(sizeof(save_name) - strlen(saves_dir)), &adv, &opts)) {
            if (adv) {
                static const uint8_t save_type_conv[16] = {
                    0, 3, 4, 1, 6, 5, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0
                };
                rom_detected = 1;
                save_type = save_type_conv[opts >> 4];
            } else {
                rom_detected = get_cic_save(&save_name[strlen(saves_dir) + 1], &cic_id, &save_type);
            }
        }
    }

    int default_save = config_save_type_code(config_get()->default_save_idx);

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

    int detected_cic = detect_rom_cic_id(cic_id);
    if (detected_cic != cic_id) {
        syslog(LOG_INFO, "IPL3 CIC override: table=%d -> detected=%d", cic_id, detected_cic);
        cic_id = detected_cic;
    }

    syslog(LOG_INFO, "rom detected %d, cic_id %d, save_type %d", rom_detected, cic_id, save_type);

    if (rom_detected) {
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
            break;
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

    if (save_type == 5 || (save_type == 0 && default_save == 5)) {
        syslog(LOG_INFO, "switch to Flash RAM mode");
        n64cart_sram_256k(false);
        n64cart_fram_mode();
    } else {
        n64cart_sram_256k(save_type == 1 || (save_type == 0 && default_save == 1));
        if (save_type == 0 && default_save == 3) {
            n64cart_eeprom_16kbit(false);
        } else if (save_type == 0 && default_save == 4) {
            n64cart_eeprom_16kbit(true);
        }
    }

    OS_INFO->tv_type = get_tv_type();
    OS_INFO->reset_type = RESET_COLD;
    OS_INFO->mem_size = get_memory_size();

    syslog(LOG_INFO, "boot cic_id=%d tv=%ld mem=%ld",
           cic_id, OS_INFO->tv_type, OS_INFO->mem_size);

    joypad_close();
    display_close();
    usb_mgr_finish();
    disable_interrupts();

    simulate_boot((uint32_t)cic_id, 2);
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

const char *rom_loader_launch(const char *path, rom_loader_status_cb_t on_status, void *user_data)
{
    if (!path || path[0] == '\0') {
        return "Invalid ROM path!";
    }

    const char *name = romfs_mgr_basename(path);

    if (romfs_mgr_has_ext(name, "Z64") || romfs_mgr_has_ext(name, "V64") ||
            romfs_mgr_has_ext(name, "N64")) {
        return run_rom_internal(path, NULL, 0, 0, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "NES")) {
        return run_rom_internal("/emuls/neon64bu.rom", path, 0x200000, 6, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "SFC") || romfs_mgr_has_ext(name, "SMC")) {
        return run_rom_internal("/emuls/sodium64.z64", path, 0x200000, 2, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "GB")) {
        return run_rom_internal("/emuls/gb.v64", path, 0x200000, 5, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "GBC")) {
        return run_rom_internal("/emuls/gbc.v64", path, 0x200000, 5, on_status, user_data);
    }
    if (romfs_mgr_has_ext(name, "SMS") || romfs_mgr_has_ext(name, "GG") ||
            romfs_mgr_has_ext(name, "SG")) {
        return run_rom_internal("/emuls/TotalSMS.z64", path, 0x200000, 6, on_status, user_data);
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

    uint16_t rom_lookup[ROMFS_FLASH_SECTOR * 4];
    memset(rom_lookup, 0, sizeof(rom_lookup));
    uint32_t map_size = romfs_read_map_table(rom_lookup, sizeof(rom_lookup) / 2, &file);
    romfs_close_file(&file);

    n64cart_sram_unlock();
    for (uint32_t i = 0; i < map_size; i += 2) {
        uint32_t data = ((uint32_t)rom_lookup[i] << 16) | rom_lookup[i + 1];
        io_write(N64CART_ROM_LOOKUP + (i << 1), data);
    }
    io_write(N64CART_RMRAM, 0);
    io_write(N64CART_RMRAM + 4, 0);
    io_write(N64CART_RMRAM + N64CART_RMRAM_FLAGS_OFF, N64CART_SKIP_AUTOBOOT_MAGIC);
    n64cart_sram_lock();

    OS_INFO->tv_type = get_tv_type();
    OS_INFO->reset_type = RESET_COLD;
    OS_INFO->mem_size = get_memory_size();

    joypad_close();
    display_close();
    usb_mgr_finish();
    disable_interrupts();

    simulate_boot(2, 2);
    return true;
}
