#include <inttypes.h>
#ifndef ENABLE_REMOTE
#include <libusb.h>
#endif
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(__APPLE__) || defined(__linux__) || defined(sgi)
#include <alloca.h>
#endif

#include "romfs.h"
#include "utils2.h"

#ifdef sgi
#define strtoimax strtoll
#endif

#ifdef ENABLE_REMOTE
#include "proxy-romfs.h"

#include "simple-connection-lib/src/tcp.h"

static tcp_channel *server;

int tcp_read_all(tcp_channel *c, void *buf, size_t len)
{
    char *ptr = buf;
    size_t all = 0;

    while (len > 0) {
        size_t r = tcp_read(c, &ptr[all], len);
        if (r <= 0) {
            break;
        }
        len -= r;
        all += r;
    }

    return all;
}

int tcp_write_all(tcp_channel *c, void *buf, size_t len)
{
    char *ptr = buf;
    size_t all = 0;

    while (len > 0) {
        size_t r = tcp_write(c, &ptr[all], len);
        if (r <= 0) {
            break;
        }
        len -= r;
        all += r;
    }

    return all;
}
#else
#define RETRY_MAX 50

// #define DEBUG

static libusb_context *ctx = NULL;
static libusb_device_handle *dev_handle;

static int bulk_transfer(struct libusb_device_handle *devh, unsigned char endpoint, unsigned char *data, int length,
                         int *transferred, unsigned int timeout)
{
    int ret;
    int try = 0;
    do {
        ret = libusb_bulk_transfer(devh, endpoint, data, length, transferred, timeout);
        if (ret == LIBUSB_ERROR_PIPE) {
            //      fprintf(stderr, "usb stalled, retry\n");
            libusb_clear_halt(devh, endpoint);
        }
        try++;
    } while ((ret == LIBUSB_ERROR_PIPE) && (try < RETRY_MAX));
    return ret;
}

#endif

bool romfs_flash_sector_erase(uint32_t offset)
{
#ifdef DEBUG
    printf("flash erase %08X\n", offset);
#endif
#ifdef ENABLE_REMOTE
    struct __attribute__((__packed__)) {
        uint16_t c;
        struct sector_info s;
    }
    cmd;

    cmd.c = htons(USB_ERASE_SECTOR);
    cmd.s.offset = htonl(offset);

    if (tcp_write_all(server, &cmd, sizeof(cmd)) != sizeof(cmd)) {
        fprintf(stderr, "Write flash sector erase request error\n");
        return false;
    }

    uint8_t ok = 0;
    if (tcp_read_all(server, &ok, sizeof(ok)) != sizeof(ok)) {
        fprintf(stderr, "Read flash sector erase status error\n");
        return false;
    }

    if (!ok) {
        return false;
    }
#else
    int actual;
    struct req_header romfs_req;
    struct ack_header romfs_ack;

    romfs_req.type = CART_ERASE_SEC;
    romfs_req.offset = offset;

    bulk_transfer(dev_handle, 0x01, (void *)&romfs_req, sizeof(romfs_req), &actual, 5000);
    if (actual != sizeof(romfs_req)) {
        fprintf(stderr, "Header error transfer\n");
        return false;
    }

    bulk_transfer(dev_handle, 0x82, (void *)&romfs_ack, sizeof(romfs_ack), &actual, 5000);
    if (actual != sizeof(romfs_ack)) {
        fprintf(stderr, "Header reply error transfer\n");
        return false;
    }

    if (romfs_ack.type != ACK_NOERROR) {
        return false;
    }
#endif
    return true;
}

bool romfs_flash_sector_write(uint32_t offset, uint8_t *buffer)
{
#ifdef DEBUG
    printf("flash write %08X (%p)\n", offset, (void *)buffer);
#endif
#ifdef ENABLE_REMOTE
    struct __attribute__((__packed__)) {
        uint16_t c;
        struct sector_info s;
    }
    cmd;

    cmd.c = htons(USB_WRITE_SECTOR);
    cmd.s.offset = htonl(offset);
    cmd.s.length = htonl(4096);

    if (tcp_write_all(server, &cmd, sizeof(cmd)) != sizeof(cmd)) {
        fprintf(stderr, "Write flash sector write request error\n");
        return false;
    }

    if (tcp_write_all(server, buffer, 4096) != 4096) {
        fprintf(stderr, "Write flash sector write data error\n");
        return false;
    }

    uint8_t ok = 0;
    if (tcp_read_all(server, &ok, sizeof(ok)) != sizeof(ok)) {
        fprintf(stderr, "Read flash sector write status error\n");
        return false;
    }

    if (!ok) {
        return false;
    }
#else
    int actual;
    struct req_header romfs_req;
    struct ack_header romfs_ack;

    romfs_req.type = CART_WRITE_SEC;
    romfs_req.offset = offset;

    bulk_transfer(dev_handle, 0x01, (void *)&romfs_req, sizeof(romfs_req), &actual, 5000);
    if (actual != sizeof(romfs_req)) {
        fprintf(stderr, "Header error transfer\n");
        return false;
    }

    bulk_transfer(dev_handle, 0x82, (void *)&romfs_ack, sizeof(romfs_ack), &actual, 5000);
    if (actual != sizeof(romfs_ack)) {
        fprintf(stderr, "Header reply error transfer\n");
        return false;
    }

    if (romfs_ack.type != ACK_NOERROR) {
        return false;
    }

    for (int i = 0; i < 4096; i += 64) {
        uint8_t tmp[64];
        memmove(tmp, &buffer[i], 64);

        bulk_transfer(dev_handle, 0x01, (void *)tmp, sizeof(tmp), &actual, 5000);
        if (actual != sizeof(tmp)) {
            fprintf(stderr, "Write data error transfer\n");
            return false;
        }

        bulk_transfer(dev_handle, 0x82, (void *)&romfs_ack, sizeof(romfs_ack), &actual, 5000);
        if (actual != sizeof(romfs_ack)) {
            fprintf(stderr, "Write ack error transfer\n");
            return false;
        }

        if (romfs_ack.type != ACK_NOERROR) {
            return false;
        }
    }
#endif
    return true;
}

bool romfs_flash_sector_read(uint32_t offset, uint8_t *buffer, uint32_t need)
{
#ifdef DEBUG
    printf("flash read %08X (%p) %d\n", offset, (void *)buffer, need);
#endif
#ifdef ENABLE_REMOTE
    struct __attribute__((__packed__)) {
        uint16_t c;
        struct sector_info s;
    }
    cmd;

    cmd.c = htons(USB_READ_SECTOR);
    cmd.s.offset = htonl(offset);
    cmd.s.length = htonl(need);

    if (tcp_write_all(server, &cmd, sizeof(cmd)) != sizeof(cmd)) {
        fprintf(stderr, "Write flash sector read request error\n");
        return false;
    }

    if (tcp_read_all(server, buffer, need) != need) {
        fprintf(stderr, "Read flash sector data error\n");
        return false;
    }
#else
    int actual;
    struct req_header romfs_req;

    romfs_req.type = CART_READ_SEC;
    romfs_req.offset = offset;

    bulk_transfer(dev_handle, 0x01, (void *)&romfs_req, sizeof(romfs_req), &actual, 5000);
    if (actual != sizeof(romfs_req)) {
        fprintf(stderr, "Read request error transfer\n");
        return false;
    }

    int pos = 0;

    while (true) {
        uint8_t tmp[64];        // 32 bytes + 4 bytes checksum
        bulk_transfer(dev_handle, 0x82, (void *)tmp, sizeof(tmp), &actual, 5000);
        if (actual != sizeof(tmp)) {
            fprintf(stderr, "Read reply error transfer\n");
            return false;
        }

        memmove(&buffer[pos], tmp, (need > 64) ? 64 : need);

        if (need < 64) {
            break;
        }

        pos += 64;
        need -= 64;

        romfs_req.type = CART_READ_SEC_CONT;
        romfs_req.offset = pos;

        bulk_transfer(dev_handle, 0x01, (void *)&romfs_req, sizeof(romfs_req), &actual, 5000);
        if (actual != sizeof(romfs_req)) {
            fprintf(stderr, "Read continue request error transfer\n");
            return false;
        }
    }
#endif
    return true;
}

static bool send_usb_cmd_arg(uint16_t type, uint32_t arg, struct ack_header *ack)
{
    struct ack_header romfs_ack;

#ifdef ENABLE_REMOTE
    struct __attribute__((__packed__)) {
        uint16_t c;
        struct req_header romfs_req;
    }
    cmd;

    cmd.c = htons(USB_CMD);
    cmd.romfs_req.type = htons(type);
    cmd.romfs_req.offset = htonl(arg);

    if (tcp_write_all(server, &cmd, sizeof(cmd)) != sizeof(cmd)) {
        fprintf(stderr, "Command header error transfer\n");
        return false;
    }

    if (tcp_read_all(server, ack ? ack : &romfs_ack, sizeof(romfs_ack)) != sizeof(romfs_ack)) {
        fprintf(stderr, "Command reply error transfer\n");
        return false;
    }

    if (ack) {
        ack->type = ntohs(ack->type);
        ack->info.start = ntohl(ack->info.start);
        ack->info.size = ntohl(ack->info.size);
        ack->info.vers = ntohl(ack->info.vers);
    }
#else
    int actual;
    struct req_header romfs_req;
    romfs_req.type = type;
    romfs_req.offset = arg;

    bulk_transfer(dev_handle, 0x01, (void *)&romfs_req, sizeof(romfs_req), &actual, 5000);
    if (actual != sizeof(romfs_req)) {
        fprintf(stderr, "Command header error transfer\n");
        return false;
    }

    bulk_transfer(dev_handle, 0x82, ack ? ack : (void *)&romfs_ack, sizeof(romfs_ack), &actual, 5000);
    if (actual != sizeof(romfs_ack)) {
        fprintf(stderr, "Command reply error transfer\n");
        return false;
    }
#endif
    return true;
}

static bool send_usb_cmd(uint16_t type, struct ack_header *ack)
{
    return send_usb_cmd_arg(type, 0, ack);
}

static uint32_t host_local_epoch(void)
{
    time_t now = time(NULL);
    struct tm *lt = localtime(&now);
    if (!lt) {
        return (uint32_t)now;
    }

    int32_t y = lt->tm_year + 1900;
    int32_t m = lt->tm_mon + 1;
    int32_t d = lt->tm_mday;
    int32_t y2 = y - (m <= 2 ? 1 : 0);
    int32_t era = (y2 >= 0 ? y2 : y2 - 399) / 400;
    uint32_t yoe = (uint32_t)(y2 - era * 400);
    uint32_t doy = (153u * (uint32_t)(m + (m > 2 ? -3 : 9)) + 2u) / 5u + (uint32_t)d - 1u;
    uint32_t doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int32_t days = era * 146097 + (int32_t)doe - 719468;
    if (days < 0) {
        days = 0;
    }
    return (uint32_t)days * 86400u + (uint32_t)lt->tm_hour * 3600u + (uint32_t)lt->tm_min * 60u + (uint32_t)lt->tm_sec;
}

static void format_local_epoch(uint32_t epoch, char *buf, size_t bufsize)
{
    uint32_t days = epoch / 86400u;
    uint32_t rem = epoch - days * 86400u;
    uint32_t hour = rem / 3600u;
    rem -= hour * 3600u;
    uint32_t min = rem / 60u;
    uint32_t sec = rem - min * 60u;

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

    snprintf(buf, bufsize, "%04d-%02u-%02u %02u:%02u:%02u", (int)y, (unsigned)m, (unsigned)d,
             (unsigned)hour, (unsigned)min, (unsigned)sec);
}

static const char *find_filename(const char *path)
{
    const char *pos = strrchr(path, '/');
    if (!pos) {
        return path;
    }
    return pos + 1;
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

static void usage(void)
{
#ifdef ENABLE_REMOTE
    static const char *str = "remote-romfs <proxy ip>";
#else
    static const char *str = "usb-romfs";
#endif
    fprintf(stderr, "Usage:\n");
    fprintf(stderr, "%s help\n", str);
    fprintf(stderr, "%s bootloader\n", str);
    fprintf(stderr, "%s reboot\n", str);
    fprintf(stderr, "%s format\n", str);
    fprintf(stderr, "%s list [-h] [path]\n", str);
    fprintf(stderr, "%s delete <path>\n", str);
    fprintf(stderr, "%s mkdir <path>\n", str);
    fprintf(stderr, "%s rmdir <path>\n", str);
    fprintf(stderr, "%s rename <source> <destination> [--create-dirs]\n", str);
    fprintf(stderr, "%s push [--fix-rom][--fix-pi-bus-speed[=12..FF]] <local filename>[ <remote path>]\n", str);
    fprintf(stderr, "%s pull <remote path>[ <local filename>]\n", str);
    fprintf(stderr, "%s free\n", str);
    fprintf(stderr, "%s rtc [sync|get]\n", str);
}

int main(int argc, char *argv[])
{
    int retval = 1;
#ifdef ENABLE_REMOTE
    if (argc < 2) {
        usage();
        return 1;
    }

    server = tcp_open(TCP_CLIENT, argv[1], TCP_PORT, NULL, NULL);
    if (!server) {
        fprintf(stderr, "Cannot connect to romfs proxy!\n");
        return 1;
    }

    argv[1] = argv[0];
    argv++;
    argc--;
#else
    uint32_t r = libusb_init(&ctx);

    if (r < 0) {
        fprintf(stderr, "Error init libusb\n");
        return 1;
    }

    libusb_set_debug(ctx, 3);

    dev_handle = libusb_open_device_with_vid_pid(ctx, 0x1209, 0x6800);

    if (dev_handle == NULL) {
        fprintf(stderr, "Cannot open device, ensure N64cart is attached\n");
        return 1;
    }

    if (libusb_kernel_driver_active(dev_handle, 0) == 1) {
        fprintf(stderr, "Kernel has hold of this device, detaching kernel driver\n");
        libusb_detach_kernel_driver(dev_handle, 0);
    }

    libusb_claim_interface(dev_handle, 0);
#endif

    struct ack_header romfs_info;

    if (!send_usb_cmd(CART_INFO, &romfs_info)) {
        goto err;
    }

    printf("firmware version  : %d.%d\n", romfs_info.info.vers >> 8, romfs_info.info.vers & 0xff);
    printf("ROMFS start offset: %08X\n", romfs_info.info.start);
    printf("ROMFS flash size  : %d\n", romfs_info.info.size);

    if (argc > 1 && strcmp(argv[1], "help")) {
        if (!strcmp(argv[1], "bootloader")) {
            if (send_usb_cmd(BOOTLOADER_MODE, NULL)) {
                retval = 0;
            }
        } else if (!strcmp(argv[1], "reboot")) {
            if (send_usb_cmd(CART_REBOOT, NULL)) {
                retval = 0;
            }
        } else if (!strcmp(argv[1], "rtc")) {
            struct ack_header rtc_ack;
            char dt_buf[32];
            if (argc > 2 && !strcmp(argv[2], "get")) {
                if (send_usb_cmd(CART_GET_RTC, &rtc_ack) && rtc_ack.type == ACK_NOERROR) {
                    format_local_epoch(rtc_ack.info.start, dt_buf, sizeof(dt_buf));
                    printf("Cart RTC          : %s\n", dt_buf);
                    retval = 0;
                } else {
                    fprintf(stderr, "RTC command not supported by firmware\n");
                }
            } else {
                uint32_t ts = host_local_epoch();
                if (send_usb_cmd_arg(CART_SET_RTC, ts, &rtc_ack) && rtc_ack.type == ACK_NOERROR) {
                    format_local_epoch(rtc_ack.info.start, dt_buf, sizeof(dt_buf));
                    printf("RTC synced        : %s\n", dt_buf);
                    retval = 0;
                } else {
                    fprintf(stderr, "RTC sync failed or not supported by firmware\n");
                }
            }
        } else {
            /* Best-effort RTC auto-sync on every ROMFS command (ignored on older firmware) */
            struct ack_header rtc_ack;
            (void)send_usb_cmd_arg(CART_SET_RTC, host_local_epoch(), &rtc_ack);

            if (!send_usb_cmd(FLASH_SPI_MODE, NULL)) {
                fprintf(stderr, "cannot switch flash to spi mode, error!\n");
                goto err_io;
            }

            uint32_t flash_map_size, flash_list_size;
            romfs_get_buffers_sizes(romfs_info.info.size, &flash_map_size, &flash_list_size);
            uint16_t *romfs_flash_map = alloca(flash_map_size);
            uint8_t *romfs_flash_list = alloca(flash_list_size);
            uint8_t *romfs_flash_buffer = alloca(ROMFS_FLASH_SECTOR);

            if (!romfs_start(romfs_info.info.start, romfs_info.info.size, romfs_flash_map, romfs_flash_list)) {
                printf("Cannot start romfs!\n");
                goto err_io;
            }

            if (!strcmp(argv[1], "format")) {
                if (romfs_format()) {
                    retval = 0;
                }
            } else if (!strcmp(argv[1], "free")) {
                uint32_t free_mem = romfs_free();
                char free_txt[128];
                printf("Free %d bytes (%s)\n", free_mem, human_readable_size(free_mem, free_txt, sizeof(free_txt)));
            } else if (!strcmp(argv[1], "list")) {
                const char *path = NULL;
                bool conv = false;
                for (int i = 2; i < argc; i++) {
                    if (!strcmp(argv[i], "-h")) {
                        conv = true;
                    } else {
                        path = argv[i];
                    }
                }

                romfs_dir dir;
                uint32_t err = path ? romfs_dir_open_path(path, &dir) : romfs_dir_root(&dir);
                if (err != ROMFS_NOERR) {
                    fprintf(stderr, "Error: [%s] %s!\n", path ? path : "/", romfs_strerror(err));
                } else {
                    romfs_file file = {0};
                    char num_buf[128];
                    printf("\n");
                    uint32_t list_err = romfs_list_dir(&file, true, &dir, true);
                    if (list_err == ROMFS_ERR_NO_FREE_ENTRIES) {
                        printf("(empty)\n");
                        retval = 0;
                    } else if (list_err != ROMFS_NOERR) {
                        fprintf(stderr, "Error listing directory: %s\n", romfs_strerror(list_err));
                    } else {
                        do {
                            bool is_dir = (file.entry.attr.names.type == ROMFS_TYPE_DIR);
                            const char *size_txt = conv ? human_readable_size(file.entry.size, num_buf, sizeof(num_buf)) : NULL;
                            if (conv) {
                                printf("%02X %03X %10s %s%s\n",
                                       file.entry.attr.names.mode,
                                       file.entry.attr.names.type,
                                       is_dir ? "-" : size_txt,
                                       file.entry.name,
                                       is_dir ? "/" : "");
                            } else {
                                printf("%02X %03X %10u %s%s\n",
                                       file.entry.attr.names.mode,
                                       file.entry.attr.names.type,
                                       is_dir ? 0u : file.entry.size,
                                       file.entry.name,
                                       is_dir ? "/" : "");
                            }
                        } while (romfs_list_dir(&file, false, &dir, true) == ROMFS_NOERR);
                        retval = 0;
                    }
                    uint32_t free_mem = romfs_free();
                    printf("\nFree %d bytes (%s)\n", free_mem, human_readable_size(free_mem, num_buf, sizeof(num_buf)));
                }
            } else if (!strcmp(argv[1], "delete")) {
                if (argc < 3) {
                    fprintf(stderr, "Usage: %s delete <path>\n", argv[0]);
                    goto err_io;
                }
                uint32_t err;
                if ((err = romfs_delete_path(argv[2])) != ROMFS_NOERR) {
                    fprintf(stderr, "Error: [%s] %s!\n", argv[2], romfs_strerror(err));
                } else {
                    retval = 0;
                }
            } else if (!strcmp(argv[1], "mkdir")) {
                if (argc < 3) {
                    fprintf(stderr, "Usage: %s mkdir <path>\n", argv[0]);
                    goto err_io;
                }
                romfs_dir created;
                uint32_t err = romfs_mkdir_path(argv[2], true, &created);
                if (err != ROMFS_NOERR) {
                    fprintf(stderr, "Error creating directory [%s]: %s\n", argv[2], romfs_strerror(err));
                } else {
                    retval = 0;
                }
            } else if (!strcmp(argv[1], "rmdir")) {
                if (argc < 3) {
                    fprintf(stderr, "Usage: %s rmdir <path>\n", argv[0]);
                    goto err_io;
                }
                uint32_t err = romfs_rmdir_path(argv[2]);
                if (err != ROMFS_NOERR) {
                    fprintf(stderr, "Error removing directory [%s]: %s\n", argv[2], romfs_strerror(err));
                } else {
                    retval = 0;
                }
            } else if (!strcmp(argv[1], "rename")) {
                if (argc < 4 || argc > 5) {
                    fprintf(stderr, "Usage: %s rename <source> <destination> [--create-dirs]\n", argv[0]);
                    goto err_io;
                }

                const char *src_path = argv[2];
                const char *dst_path = argv[3];
                bool create_dirs = false;

                if (argc == 5) {
                    if (!strcmp(argv[4], "--create-dirs")) {
                        create_dirs = true;
                    } else {
                        fprintf(stderr, "Unknown option '%s'\n", argv[4]);
                        goto err_io;
                    }
                }

                uint32_t err = romfs_rename_path(src_path, dst_path, create_dirs);
                if (err != ROMFS_NOERR) {
                    fprintf(stderr, "Rename failed: %s\n", romfs_strerror(err));
                } else {
                    retval = 0;
                }
            } else if (!strcmp(argv[1], "push")) {
                bool fix_endian = false;
                int rom_type = -1;
                bool fix_pi_freq = false;
                uint16_t pi_freq = 0xff;

                int argi = 2;
                while (argi < argc) {
                    const char *arg = argv[argi];
                    if (!strcmp(arg, "--fix-rom")) {
                        fix_endian = true;
                        argi++;
                    } else if (!strncmp(arg, "--fix-pi-bus-speed", 18)) {
                        fix_pi_freq = true;
                        if (arg[18] == '=') {
                            pi_freq = strtoimax(&arg[19], NULL, 16) & 0xff;
                            if (pi_freq < 0x12) {
                                pi_freq = 0x12;
                            }
                        }
                        argi++;
                    } else {
                        break;
                    }
                }

                if (argi >= argc) {
                    fprintf(stderr, "Usage: %s push [options] <local filename> [<remote path>]\n", argv[0]);
                    goto err_io;
                }

                const char *local_path = argv[argi++];
                const char *remote_arg = (argi < argc) ? argv[argi] : NULL;
                const char *basename = find_filename(local_path);

                char *remote_path = NULL;
                if (!remote_arg || remote_arg[0] == '\0') {
                    remote_path = strdup(basename);
                } else {
                    size_t arg_len = strlen(remote_arg);
                    bool treat_as_dir = (arg_len > 0 && remote_arg[arg_len - 1] == '/');

                    if (!treat_as_dir) {
                        romfs_dir existing_dir;
                        if (romfs_dir_open_path(remote_arg, &existing_dir) == ROMFS_NOERR) {
                            treat_as_dir = true;
                        }
                    }

                    if (treat_as_dir) {
                        if (arg_len > 0 && remote_arg[arg_len - 1] == '/') {
                            arg_len--; // trim trailing slash for concatenation
                        }
                        size_t new_len = arg_len + (arg_len ? 1 : 0) + strlen(basename);
                        remote_path = malloc(new_len + 1);
                        if (!remote_path) {
                            fprintf(stderr, "Out of memory creating remote path\n");
                            goto err_io;
                        }
                        if (arg_len) {
                            memcpy(remote_path, remote_arg, arg_len);
                            remote_path[arg_len++] = '/';
                            memcpy(remote_path + arg_len, basename, strlen(basename) + 1);
                        } else {
                            strcpy(remote_path, basename);
                        }
                    } else {
                        remote_path = strdup(remote_arg);
                    }
                }

                FILE *inf = fopen(local_path, "rb");
                if (!inf) {
                    fprintf(stderr, "Cannot open file %s\n", local_path);
                    free(remote_path);
                    goto err_io;
                }

                uint8_t buffer[4096];
                int ret;
                romfs_file file;
                if (romfs_create_path(remote_path, &file, ROMFS_MODE_READWRITE, ROMFS_TYPE_MISC, romfs_flash_buffer,
                                      true) != ROMFS_NOERR) {
                    fprintf(stderr, "romfs error creating %s: %s\n", remote_path ? remote_path : "<null>", romfs_strerror(file.err));
                    fclose(inf);
                    free(remote_path);
                    goto err_io;
                }

                fseek(inf, 0, SEEK_END);
                int file_size = ftell(inf);
                fseek(inf, 0, SEEK_SET);
                int total = 0;
                bool transfer_ok = true;
                printf("\n");
                while ((ret = fread(buffer, 1, sizeof(buffer), inf)) > 0) {
                    if ((fix_endian || fix_pi_freq) && ret < 4) {
                        fprintf(stderr, "ROM header is too short\n");
                        transfer_ok = false;
                        break;
                    }
                    if (fix_endian) {
                        if (rom_type == -1) {
                            fprintf(stderr, "Detected ROM type: ");
                            if (buffer[0] == 0x80 && buffer[1] == 0x37 && buffer[2] == 0x12 && buffer[3] == 0x40) {
                                rom_type = 0;
                                fprintf(stderr, "Z64\n");
                            } else if (buffer[0] == 0x40 && buffer[1] == 0x12 && buffer[2] == 0x37 && buffer[3] == 0x80) {
                                rom_type = 1;
                                fprintf(stderr, "N64\n");
                            } else if (buffer[0] == 0x37 && buffer[1] == 0x80 && buffer[2] == 0x40 && buffer[3] == 0x12) {
                                rom_type = 2;
                                fprintf(stderr, "V64\n");
                            } else {
                                fprintf(stderr, "Unknown\n\nError!\n");
                                transfer_ok = false;
                                break;
                            }
                        }

                        if (ret % 4 != 0) {
                            fprintf(stderr, "Unaligned read from local file, error!\n");
                            transfer_ok = false;
                            break;
                        }

                        if (rom_type) {
                            for (int i = 0; i < ret; i += 4) {
                                uint8_t tmp;
                                if (rom_type == 1) {
                                    tmp = buffer[i + 0];
                                    buffer[i + 0] = buffer[i + 3];
                                    buffer[i + 3] = tmp;
                                    tmp = buffer[i + 2];
                                    buffer[i + 2] = buffer[i + 1];
                                    buffer[i + 1] = tmp;
                                } else if (rom_type == 2) {
                                    tmp = buffer[i + 0];
                                    buffer[i + 0] = buffer[i + 1];
                                    buffer[i + 1] = tmp;
                                    tmp = buffer[i + 2];
                                    buffer[i + 2] = buffer[i + 3];
                                    buffer[i + 3] = tmp;
                                }
                            }
                        }
                    }

                    if (fix_pi_freq) {
                        if (buffer[0] == 0x80 && buffer[1] == 0x37 && buffer[3] == 0x40) {
                            printf("PI bus freq set to %02X\n", pi_freq);
                            buffer[2] = pi_freq;
                        } else {
                            fprintf(stderr, "Rom type is not Z64, use --fix-rom to convert to Z64 type!\n");
                            transfer_ok = false;
                            break;
                        }
                        fix_pi_freq = false;
                    }

                    uint32_t written = romfs_write_file(buffer, (uint32_t) ret, &file);
                    total += (int) written;
                    if (written != (uint32_t) ret || file.err != ROMFS_NOERR) {
                        fprintf(stderr, "romfs write error: %u/%d bytes, %s\n", written, ret, romfs_strerror(file.err));
                        transfer_ok = false;
                        break;
                    }
                    printf("\rWrite %.1f%%", (double)total / (double)file_size * 100.);
                    fflush(stdout);
                }
                printf("\n");

                if (ferror(inf)) {
                    fprintf(stderr, "Cannot read local file %s\n", local_path);
                    transfer_ok = false;
                }
                if (romfs_close_file(&file) != ROMFS_NOERR) {
                    fprintf(stderr, "romfs close error %s\n", romfs_strerror(file.err));
                    transfer_ok = false;
                }
                if (fclose(inf) != 0) {
                    transfer_ok = false;
                }
                retval = transfer_ok ? 0 : 1;
                free(remote_path);
            } else if (!strcmp(argv[1], "pull")) {
                if (argc < 3) {
                    fprintf(stderr, "Usage: %s pull <remote path> [<local filename>]\n", argv[0]);
                    goto err_io;
                }
                const char *remote_path = argv[2];
                const char *local_path = (argc > 3) ? argv[3] : find_filename(remote_path);
                romfs_file file;
                if (romfs_open_path(remote_path, &file, romfs_flash_buffer) == ROMFS_NOERR) {
                    FILE *outf = fopen(local_path, "wb");
                    if (outf) {
                        uint8_t buffer[4096];
                        int ret;
                        bool transfer_ok = true;
                        printf("\n");
                        while ((ret = romfs_read_file(buffer, sizeof(buffer), &file)) > 0) {
                            if (fwrite(buffer, 1, ret, outf) != (size_t) ret) {
                                fprintf(stderr, "Cannot write local file %s\n", local_path);
                                transfer_ok = false;
                                break;
                            }
                            if (file.err != ROMFS_NOERR && file.err != ROMFS_ERR_EOF) {
                                break;
                            }
                            printf("\rRead %.1f%%", (double)file.read_offset / (double)file.entry.size * 100.);
                            fflush(stdout);
                        }
                        printf("\n");

                        if (file.err != ROMFS_NOERR && file.err != ROMFS_ERR_EOF) {
                            fprintf(stderr, "romfs read error %s\n", romfs_strerror(file.err));
                            transfer_ok = false;
                        }
                        if (fclose(outf) != 0) {
                            fprintf(stderr, "Cannot close local file %s\n", local_path);
                            transfer_ok = false;
                        }
                        retval = transfer_ok ? 0 : 1;
                    } else {
                        fprintf(stderr, "Cannot open file %s\n", local_path);
                    }
                    romfs_close_file(&file);
                } else {
                    fprintf(stderr, "romfs error: %s\n", romfs_strerror(file.err));
                }
            } else {
                fprintf(stderr, "Error: Unknown command '%s'\n", argv[1]);
            }

err_io:
            if (!send_usb_cmd(FLASH_QUAD_MODE, NULL)) {
                fprintf(stderr, "cannot switch flash to quad mode, error!\n");
                retval = 1;
            }
        }
    } else {
        usage();
    }

err:
#ifdef ENABLE_REMOTE
    tcp_close(server);
#else
    libusb_release_interface(dev_handle, 0);
#endif
    return retval;
}
