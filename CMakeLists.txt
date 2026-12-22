# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.21)   # 3.21: CMAKE_C_STANDARD 17
project(openrrc C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

if(CMAKE_C_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Werror)
endif()
if(WIN32)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
endif()

# Portable protocol core: no OS, network or hardware dependencies.
add_library(rrc_core STATIC
    src/util/fw_atoi.c
    src/util/md5.c
    src/sip/sip_tables.c
    src/sip/sip_text.c
    src/sip/sip_parse.c
    src/sip/sip_build.c
    src/sip/sip_digest.c
    src/sip/sip_prepare.c
    src/sip/sip_session.c
    src/sip/call_history.c
    src/sip/sip_transport.c
    src/audio/audio_coding.c
    src/rtp/rtp.c
    src/winkeyer/winkeyer.c
    src/radio/radioctrl.c
    src/radio/modes_a.c
    src/radio/modes_b.c
    src/radio/modes_c.c
    src/radio/modes_d.c
    src/radio/program_modes.c
    src/radio/peer_announce.c
    src/radio/rtp_ptt_off.c
    src/keyer/cw_keyer.c
    src/audio/adpcm.c
    src/net/discovery.c
    src/net/stun.c
    src/net/udp_cmd.c
    src/serial/com3_fifo.c
    src/serial/com_pollers.c
    src/audio/audio_dsp.c
    src/util/base64_names.c
    src/audio/audio_mixer.c
    src/audio/i2s_audio_io.c
    src/audio/audio_control.c
    src/serial/uart_com.c
    src/serial/uart_console.c
    src/io/ext_io.c
    src/io/timers.c
    src/io/ptt_marker.c
    src/app/scheduler.c
    src/app/loop_timing.c
    src/app/status_led.c
    src/net/net_info.c
    src/net/wifi.c
    src/net/wifi_spi.c
    src/net/wifi_driver.c
    src/net/telnet.c
    src/web/http_server.c
    src/net/tcp_client.c
    src/net/dyndns.c
    src/net/dns_client.c
    src/net/dns_status.c
    src/web/web_forms.c
    src/web/html_sink.c
    src/web/egi.c
    src/web/web_assets.c
    src/web/web_text.c
    src/web/web_layout.c
    src/web/web_pages.c
    src/web/web_server.c
    src/settings/settings_file.c
    src/web/settings_import.c
    src/web/settings_export.c
    src/web/status_page.c
    src/app/setup_editor.c
    src/audio/codec_adjust.c
    src/system/system_info.c
    src/system/system_info_net.c
    src/serial/com_debug.c
    src/audio/speech.c
    src/audio/tone_voice.c
    src/net/ping.c
    src/net/sntp.c
    src/app/console_fmt.c
    src/app/console_menu.c
    src/util/crc.c
    src/util/ipv4.c
    src/util/fmt.c
    src/util/html_escape.c
    src/util/log_line.c
    src/util/text_find.c
    src/util/text_ring.c
    src/io/adc.c
    src/io/rtc_time.c
    src/io/cw_pot.c
    src/io/usb_ptt.c
    src/io/spi_flash.c
    src/keyer/baudot.c
    src/system/firmware_update.c
    src/system/staging_flash.c
    src/app/staging_adapters.c
    src/system/iap.c
    src/system/firmware_image.c
    src/system/bootloader_update.c
    src/net/ethernet_phy.c
    src/usb/usb_descriptors.c
    src/usb/usb_device.c
    src/usb/usb_cdc.c
    src/usb/hid_cmd.c
    src/radio/radio_modes.c
    src/settings/settings.c
    src/settings/settings_migrate.c
    src/settings/settings_store.c
    src/settings/settings_spi_flash.c
    src/settings/settings_platform_store.c
    src/settings/openrrc_options.c
    src/settings/ddns_slots.c
    src/settings/openrrc_backup.c
    src/app/app_main.c
    src/app/app_serial.c
    src/app/app_keyer.c
    src/app/app_sip.c
    src/app/app_stun.c
    src/app/app_udp_test.c
    src/app/app_sntp.c
    src/app/app_ping.c
    src/app/audio_platform.c
    src/app/console_actions.c
    src/app/network_report.c
    src/io/spi_expander.c
    src/net/net_glue.c
    src/net/tcp_router.c
)
target_include_directories(rrc_core PUBLIC src)

# Some suites compare against optional reference vectors that are not part of this repository (test/fw_*_vectors.h): a
# suite that includes one is built only when every header it includes is present.
set(RRC_VECTOR_DIR "" CACHE PATH "Directory with the optional fw_*_vectors.h headers, if you have them outside the tree")
set(RRC_SKIPPED_SUITES "")
function(rrc_add_suite suite lib)
    file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/test/test_${suite}.c includes REGEX "^#include \"fw_[a-z0-9_]+_vectors\\.h\"")
    foreach(line IN LISTS includes)
        string(REGEX REPLACE "^#include \"(fw_[a-z0-9_]+_vectors\\.h)\".*" "\\1" header "${line}")
        if(NOT EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/test/${header} AND NOT (RRC_VECTOR_DIR AND EXISTS ${RRC_VECTOR_DIR}/${header}))
            set(RRC_SKIPPED_SUITES ${RRC_SKIPPED_SUITES} ${suite} PARENT_SCOPE)
            return()
        endif()
    endforeach()
    add_executable(test_${suite} test/test_${suite}.c)
    target_link_libraries(test_${suite} PRIVATE ${lib})
    if(includes AND RRC_VECTOR_DIR)
        target_include_directories(test_${suite} PRIVATE ${RRC_VECTOR_DIR})
    endif()
    add_test(NAME ${suite} COMMAND test_${suite})
endfunction()

# Replacement bootloader: a separate product, not part of the application core or the port image.
add_library(rrc_boot STATIC
    src/bootloader/boot_app_check.c
    src/bootloader/xmodem_rx.c
    src/bootloader/loader_staging.c
    src/bootloader/serial_loader.c
    src/bootloader/flash_map.c
    src/bootloader/app_install.c
)
target_link_libraries(rrc_boot PUBLIC rrc_core)
foreach(suite boot_app_check xmodem_rx loader_staging serial_loader flash_map app_install)
    rrc_add_suite(${suite} rrc_boot)
endforeach()

enable_testing()
foreach(suite ipv4 md5 text_find sip_tables sip_text sip_parse sip_build sip_digest sip_prepare sip_session call_history sip_transport audio_coding rtp winkeyer audio_dsp base64_names radioctrl modes_a modes_b modes_c modes_d adpcm discovery com3_fifo cw_keyer stun udp_cmd audio_mixer i2s_audio_io audio_control uart_com ext_io timers scheduler loop_timing status_led net_info wifi misc4 iap firmware_image bootloader_update ethernet_phy usb_device usb_cdc hid_cmd radio_modes program_modes peer_announce rtp_ptt_off settings app_main telnet http_server tcp_client dyndns dns_client dns_status web_forms codec_adjust system_info com_debug speech tone_voice ping sntp rtc_time console_fmt fmt log_line text_ring console_menu settings_platform_store openrrc_options ddns_slots openrrc_backup settings_access settings_file settings_import settings_export status_page setup_editor egi web_assets web_text web_layout web_pages web_golden web_server staging_flash fw_atoi com_pollers spi_expander audio_platform console_actions network_report app_udp_test app_sntp app_ping net_glue app_stun tcp_router)
    rrc_add_suite(${suite} rrc_core)
endforeach()

# The logo files in docs/logo are generated from their geometry (tools/gen_logo.py), and the web assets
# (src/web/web_assets_gen.h) from those files: the logo as a gzip member that must unpack to openrrc-logo-web.svg exactly.
find_program(RRC_PYTHON3 python3)
if(RRC_PYTHON3)
    add_test(NAME logo_files COMMAND ${RRC_PYTHON3} -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_logo.py --check)
    add_test(NAME web_assets_gen COMMAND ${RRC_PYTHON3} -I ${CMAKE_CURRENT_SOURCE_DIR}/tools/gen_web_assets.py --check)
endif()

# Golden pages (test/golden): the suite reads the files, or writes them with OPENRRC_UPDATE_GOLDEN=1.
target_compile_definitions(test_web_golden PRIVATE OPENRRC_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/test/golden")
# The page tests read the style sheet sources (src/web/ui) to check their text; the served copies are gzip members.
target_compile_definitions(test_web_pages PRIVATE OPENRRC_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# Port glue that needs only registers: compiled for the host against a fake controller (test/port_fake replaces the register accessors).
add_executable(test_port_usb test/test_port_usb.c src/port/lpc2387/port_usb.c)
target_include_directories(test_port_usb BEFORE PRIVATE test/port_fake)
target_compile_definitions(test_port_usb PRIVATE PORT_IRQ_HANDLER=)
target_link_libraries(test_port_usb PRIVATE rrc_core)
add_test(NAME port_usb COMMAND test_port_usb)

add_executable(test_port_radio_io test/test_port_radio_io.c src/port/lpc2387/port_radio_io.c)
target_include_directories(test_port_radio_io BEFORE PRIVATE test/port_fake)
target_compile_definitions(test_port_radio_io PRIVATE PORT_IRQ_HANDLER=)
target_link_libraries(test_port_radio_io PRIVATE rrc_core)
add_test(NAME port_radio_io COMMAND test_port_radio_io)

add_executable(test_port_led test/test_port_led.c src/port/lpc2387/port_led.c)
target_include_directories(test_port_led BEFORE PRIVATE test/port_fake)
target_link_libraries(test_port_led PRIVATE rrc_core)
add_test(NAME port_led COMMAND test_port_led)

add_executable(test_port_pins test/test_port_pins.c src/port/lpc2387/port_pins.c)
target_include_directories(test_port_pins BEFORE PRIVATE test/port_fake)
target_link_libraries(test_port_pins PRIVATE rrc_core)
add_test(NAME port_pins COMMAND test_port_pins)

add_executable(test_port_wifi test/test_port_wifi.c src/port/lpc2387/port_wifi.c src/port/lpc2387/port_spi0.c src/port/lpc2387/port_vic.c)
target_include_directories(test_port_wifi BEFORE PRIVATE test/port_fake)
target_link_libraries(test_port_wifi PRIVATE rrc_core)
add_test(NAME port_wifi COMMAND test_port_wifi)

# The CPU's interrupt mask lives in port_system.c (ARM only); the test models it.
add_executable(test_port_vic test/test_port_vic.c src/port/lpc2387/port_vic.c)
target_include_directories(test_port_vic BEFORE PRIVATE test/port_fake)
target_link_libraries(test_port_vic PRIVATE rrc_core)
add_test(NAME port_vic COMMAND test_port_vic)

add_executable(test_port_eth_clock test/test_port_eth_clock.c src/port/lpc2387/port_eth_clock.c)
target_include_directories(test_port_eth_clock BEFORE PRIVATE test/port_fake)
target_link_libraries(test_port_eth_clock PRIVATE rrc_core)
add_test(NAME port_eth_clock COMMAND test_port_eth_clock)

# HID command channel of the port end to end: fake USB controller, real port_usb + usb_cdc + port_hid + hid_cmd, settings store and staging over a RAM flash.
add_executable(test_port_hid test/test_port_hid.c src/port/lpc2387/port_hid.c src/port/lpc2387/port_usb.c)
target_include_directories(test_port_hid BEFORE PRIVATE test/port_fake)
target_compile_definitions(test_port_hid PRIVATE PORT_IRQ_HANDLER=)
target_link_libraries(test_port_hid PRIVATE rrc_core)
add_test(NAME port_hid COMMAND test_port_hid)

# Twin link simulator (tools/twin_sim): two mode 18 handlers joined in memory. The core is tested here; the TCP front
# end is POSIX only and is not part of the port image.
add_library(twin_link STATIC tools/twin_sim/twin_link.c)
target_link_libraries(twin_link PUBLIC rrc_core)
add_executable(test_twin_link test/test_twin_link.c)
target_link_libraries(test_twin_link PRIVATE twin_link)
add_test(NAME twin_link COMMAND test_twin_link)
if(UNIX)
    # Local browser preview of the web UI (tools/web_preview); not a test and not part of the port image.
    add_executable(web_preview tools/web_preview/web_preview.c)
    target_link_libraries(web_preview PRIVATE rrc_core)
    add_executable(twin_sim tools/twin_sim/twin_sim.c)
    target_link_libraries(twin_sim PRIVATE twin_link)
endif()

if(UNIX)
    foreach(t test_adpcm test_tone_voice)
        if(TARGET ${t})
            target_link_libraries(${t} PRIVATE m)
        endif()
    endforeach()
endif()

# lwIP adapter of the LPC2387 port against the fake raw API (test/port_fake/lwip): the real lwIP sources are not part of this tree.
add_executable(test_port_lwip test/test_port_lwip.c test/port_fake/lwip_fake.c src/port/lpc2387/port_lwip.c src/port/lpc2387/port_lwip_tcp.c)
target_include_directories(test_port_lwip BEFORE PRIVATE test/port_fake)
target_link_libraries(test_port_lwip PRIVATE rrc_core)
add_test(NAME port_lwip COMMAND test_port_lwip)
add_executable(test_port_lwip_tcp test/test_port_lwip_tcp.c test/port_fake/lwip_fake.c src/port/lpc2387/port_lwip.c src/port/lpc2387/port_lwip_tcp.c)
target_include_directories(test_port_lwip_tcp BEFORE PRIVATE test/port_fake)
target_link_libraries(test_port_lwip_tcp PRIVATE rrc_core)
add_test(NAME port_lwip_tcp COMMAND test_port_lwip_tcp)

add_executable(test_port_web test/test_port_web.c src/port/lpc2387/port_web.c)
target_link_libraries(test_port_web PRIVATE rrc_core)
add_test(NAME port_web COMMAND test_port_web)

# The LPC2387 port image (src/port/lpc2387/build.sh) compiles exactly the rrc_core sources; it reads them from core_sources.txt, so a
# clean checkout can build it. Keep the two lists equal: configuring fails otherwise.
get_target_property(RRC_CORE_SOURCES rrc_core SOURCES)
file(STRINGS src/port/lpc2387/core_sources.txt RRC_PORT_SOURCES)
list(SORT RRC_CORE_SOURCES)
list(SORT RRC_PORT_SOURCES)
if(NOT RRC_CORE_SOURCES STREQUAL RRC_PORT_SOURCES)
    message(FATAL_ERROR "src/port/lpc2387/core_sources.txt differs from the rrc_core sources in CMakeLists.txt")
endif()

# The vector directory may add suites of its own.
if(RRC_VECTOR_DIR AND EXISTS ${RRC_VECTOR_DIR}/extra_suites.cmake)
    include(${RRC_VECTOR_DIR}/extra_suites.cmake)
endif()

if(RRC_SKIPPED_SUITES)
    list(LENGTH RRC_SKIPPED_SUITES skipped_count)
    message(STATUS "OpenRRC: ${skipped_count} suites skipped (optional reference vectors that are not part of this repository): ${RRC_SKIPPED_SUITES}")
endif()
