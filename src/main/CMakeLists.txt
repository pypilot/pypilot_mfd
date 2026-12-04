# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

idf_component_register(SRCS "accel.cpp" "ais.cpp" "alarm.cpp" "buzzer.cpp" "display.cpp" "display_fields.cpp" "draw.cpp" "extio.cpp" "hardware.cpp" "history.cpp" "keys.cpp" "main.cpp" "menu.cpp" "nmea.cpp" "route_nmea.cpp" "pypilot_client.cpp" "sensors.cpp" "serial.cpp" "serial_nmea.cpp" "rs422_serial.cpp" "usb_host_serial.cpp" "usb_serial_protocol.cpp" "settings.cpp" "signalk.cpp" "signalk_protocol.cpp" "utils.cpp" "web.cpp" "web_app.cpp" "web_dashboard.cpp" "web_dashboard_ais.cpp" "dashboard_layout.cpp" "dashboard_display.cpp" "wireless.cpp" "zeroconf.cpp" "../../sensors/common/dhcp.c" "../../linenoise/linenoise.c"
	INCLUDE_DIRS "." "../../linenoise"  REQUIRES arduino nvs_flash esp_http_server esp_lcd esp_psram app_update usb
)

if(IDF_TARGET STREQUAL "esp32s3")
    target_sources(${COMPONENT_LIB} PRIVATE "sx1262.cpp")
endif()

# One palette source drives both RGB332 ramps and the browser's CSS roles.
set(COLOR_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/color_scheme_data.h")
set(COLOR_CSS "${CMAKE_CURRENT_SOURCE_DIR}/../data/color-schemes.css")
add_custom_command(OUTPUT "${COLOR_HEADER}" "${COLOR_CSS}"
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/../generate_color_schemes.py"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../generate_color_schemes.py"
            "${CMAKE_CURRENT_SOURCE_DIR}/../data/color-schemes.json"
    VERBATIM)
add_custom_target(mfd_color_schemes DEPENDS "${COLOR_HEADER}" "${COLOR_CSS}")
add_dependencies(${COMPONENT_LIB} mfd_color_schemes)

# Font conversion runs on the build host; the IDF virtualenv need not contain
# Pillow/fontTools if the system Python already provides them.
set(MFD_FONT_PYTHON "" CACHE FILEPATH "Python with Pillow and fontTools for font generation")
if(NOT MFD_FONT_PYTHON)
    foreach(candidate "${PYTHON}" "/usr/bin/python3" "/usr/local/bin/python3")
        if(EXISTS "${candidate}")
            execute_process(COMMAND "${candidate}" -c "import PIL, fontTools"
                RESULT_VARIABLE font_python_status OUTPUT_QUIET ERROR_QUIET)
            if(font_python_status EQUAL 0)
                set(MFD_FONT_PYTHON "${candidate}")
                break()
            endif()
        endif()
    endforeach()
endif()
if(NOT MFD_FONT_PYTHON)
    message(FATAL_ERROR "Font generation needs Pillow and fontTools; set MFD_FONT_PYTHON to a Python that provides them")
endif()
set(FONT_HEADER "${CMAKE_CURRENT_SOURCE_DIR}/fonts.h")
add_custom_command(OUTPUT "${FONT_HEADER}"
    COMMAND "${MFD_FONT_PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/../generate_font.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/../font.ttf" --output "${FONT_HEADER}"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../generate_font.py"
        "${CMAKE_CURRENT_SOURCE_DIR}/../font.ttf" "${CMAKE_CURRENT_SOURCE_DIR}/font_config.h"
    VERBATIM)
add_custom_target(mfd_fonts DEPENDS "${FONT_HEADER}")
add_dependencies(${COMPONENT_LIB} mfd_fonts)
target_sources(${COMPONENT_LIB} PRIVATE "font_storage.cpp" "ais_track.cpp" "color_scheme.cpp" "web_color_schemes.cpp")

# Opt-in test firmware; leave the normal build and its renderer defaults alone.
# The timing/workload sources are also linked by the Linux graphics tests.
option(MFD_GRAPHICS_BENCHMARK "Run graphics benchmarks instead of the MFD application" OFF)
if(MFD_GRAPHICS_BENCHMARK)
    target_sources(${COMPONENT_LIB} PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/graphics_benchmark.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/text_benchmark.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../tests/graphics_benchmark_esp.cpp")
    target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../tests")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE MFD_GRAPHICS_BENCHMARK MFD_THICK_LINE_BENCHMARK)
endif()

# Rebuild embedded pages when their sources change, including for plain idf.py.
file(GLOB WEB_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.js"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.css"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/favicon.ico")
set(WEB_HEADER "${CMAKE_CURRENT_BINARY_DIR}/web_data.h")
list(APPEND WEB_ASSETS "${COLOR_CSS}")
list(REMOVE_DUPLICATES WEB_ASSETS)
add_custom_command(OUTPUT "${WEB_HEADER}"
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/../filetoarray.py"
            --gzip --output "${WEB_HEADER}" ${WEB_ASSETS}
    DEPENDS ${WEB_ASSETS} "${CMAKE_CURRENT_SOURCE_DIR}/../filetoarray.py"
    VERBATIM)
add_custom_target(mfd_web_assets DEPENDS "${WEB_HEADER}")
add_dependencies(${COMPONENT_LIB} mfd_web_assets)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# The LCD and browser use the same A-Y definitions. Embed an uncompressed copy
# for the native JSON loader; HTTP continues to serve its gzip asset.
set(DASHBOARD_HEADER "${CMAKE_CURRENT_BINARY_DIR}/dashboard_builtin_data.h")
add_custom_command(OUTPUT "${DASHBOARD_HEADER}"
    COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/../filetoarray.py"
            --compact-json --output "${DASHBOARD_HEADER}" "${CMAKE_CURRENT_SOURCE_DIR}/../data/dashboard-presets.json"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../data/dashboard-presets.json"
            "${CMAKE_CURRENT_SOURCE_DIR}/../filetoarray.py"
    VERBATIM)
add_custom_target(mfd_dashboard_defaults DEPENDS "${DASHBOARD_HEADER}")
add_dependencies(${COMPONENT_LIB} mfd_dashboard_defaults)
