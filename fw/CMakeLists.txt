cmake_minimum_required(VERSION 3.12)

# Set the external flash to 16 MB
#add_definitions(-DPICO_FLASH_SIZE_BYTES=16777216)

# Copy program to ram during boot
set(PICO_COPY_TO_RAM 1)

if(NOT DEFINED BOARD)
    set(BOARD "v3")
endif()

if(${BOARD} STREQUAL "pico")
    set(PICO_BOARD n64cart-pico)
    set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/board)
    set(PICO_DEFAULT_BOOT_STAGE2_FILE ${CMAKE_CURRENT_LIST_DIR}/board/boot2_w25q080.S)
    message(STATUS "Cartridge Pico")
elseif(${BOARD} STREQUAL "pico-lite")
    set(PICO_BOARD n64cart-pico-lite)
    set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/board)
    set(PICO_DEFAULT_BOOT_STAGE2_FILE ${CMAKE_CURRENT_LIST_DIR}/board/boot2_w25q080.S)
    message(STATUS "Cartridge Pico-lite")
elseif(${BOARD} STREQUAL "v2")
    set(PICO_BOARD n64cart-v2)
    set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/board)
    set(PICO_DEFAULT_BOOT_STAGE2_FILE ${CMAKE_CURRENT_LIST_DIR}/board/boot2_w25q080.S)
    message(STATUS "Cartridge N64cart v2")
else()
    set(PICO_BOARD n64cart-v3)
    set(PICO_BOARD_HEADER_DIRS ${CMAKE_CURRENT_LIST_DIR}/board)
    set(PICO_DEFAULT_BOOT_STAGE2_FILE ${CMAKE_CURRENT_LIST_DIR}/board/boot2_mx66l.S)
    message(STATUS "Cartridge N64cart v3")
endif()

if(NOT DEFINED REGION)
    set(REGION "ntsc")
endif()

if(NOT DEFINED CIC_AUTO_REGION)
    set(CIC_AUTO_REGION 1)
endif()

if(REGION STREQUAL "pal")
    set(CONFIG_REGION_PAL 1)
    message(STATUS "Default CIC region: PAL (auto-switch=${CIC_AUTO_REGION})")
else()
    set(CONFIG_REGION_PAL 0)
    message(STATUS "Default CIC region: NTSC (auto-switch=${CIC_AUTO_REGION})")
endif()

# Check for custom cross environment settings
if(EXISTS $ENV{HOME}/cross-env.cmake)
  message(STATUS "Custom cross environment detected")
  include($ENV{HOME}/cross-env.cmake)
else()
  message(STATUS "Custom cross environment is not detected")
endif()

# Pull in SDK (must be before project)
include(pico_sdk_import.cmake)

project(picocart64 C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

if (PICO_SDK_VERSION_STRING VERSION_LESS "1.5.0")
    message(FATAL_ERROR "Raspberry Pi Pico SDK version 2.0.0 (or later) required. Your version is ${PICO_SDK_VERSION_STRING}")
endif()

# Initialize the SDK
pico_sdk_init()

execute_process(
    COMMAND git log -1 --format=%h
    WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
    OUTPUT_VARIABLE GIT_HASH
    OUTPUT_STRIP_TRAILING_WHITESPACE
)
if(NOT GIT_HASH)
    set(GIT_HASH "0000000")
endif()

set(FIRMWARE_VERSION 0x010d)

add_compile_options(
    -Wall
    -Wno-format          # int != int32_t as far as the compiler is concerned because gcc has int32_t as long int
    -Wno-unused-function # we have some for the docs that aren't called
    -Wno-maybe-uninitialized
    -fomit-frame-pointer
    -DFIRMWARE_VERSION=${FIRMWARE_VERSION}
    -DGIT_HASH=\"${GIT_HASH}\"
    -DGIT_HASH_HEX=0x${GIT_HASH}
    -DROMFS_NO_INTERNAL_BUFFERS
    -DCONFIG_REGION_PAL=${CONFIG_REGION_PAL}
    -DCONFIG_CIC_AUTO_REGION=${CIC_AUTO_REGION}
    -DPICO_TIME_DEFAULT_ALARM_POOL_DISABLED=1
    -DPICO_PRINTF_ALWAYS_INCLUDED=0
    -DPICO_PANIC_FUNCTION=cart_panic
)

list(APPEND CSOURCES
    main.c
    cart_sys.c
    n64_pi.c
    n64_cic.c
    n64_rtc.c
    n64_si.c
    flashrom.c
    romfs/romfs.c
    usb/dev_lowlevel.c
    rgb_led.c
)
SET_SOURCE_FILES_PROPERTIES(${CSOURCES} PROPERTIES LANGUAGE C)

list(APPEND SOURCES
    main.h
    cart_sys.h
    n64_pi.h
    flashrom.h
    board/n64cart-v3.h
    board/n64cart-pico.h
    board/n64cart-pico-lite.h
    board/n64cart-v2.h
    usb/usb_common.h
    usb/usbd.h
    usb/dev_lowlevel.h
    n64.h
    romfs/romfs.h
    n64_si.h
    n64_rtc.h
    n64_cic.h
    rgb_led.h
)
list(APPEND SOURCES ${CSOURCES})

add_executable(
    n64cart
    ${SOURCES}
)

# pull in only minimal bare-metal hardware dependencies (no pico_stdio / pico_printf / alarm_pool / dynamic irq)
target_link_libraries(
    n64cart
    pico_runtime
    pico_multicore
    hardware_gpio
    hardware_uart
    hardware_pio
    hardware_resets
    hardware_flash
    hardware_clocks
    hardware_pll
    hardware_vreg
    hardware_timer
    hardware_watchdog
    hardware_dma
    hardware_pwm
    hardware_sync
)

# Build pio
pico_generate_pio_header(n64cart ${CMAKE_CURRENT_LIST_DIR}/n64_pi.pio)

target_include_directories(n64cart PUBLIC
        ${CMAKE_CURRENT_LIST_DIR})

# create map/bin/hex/uf2 file etc.
pico_add_extra_outputs(n64cart)
