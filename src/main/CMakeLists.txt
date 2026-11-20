# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

idf_component_register(SRCS "accel.cpp" "ais.cpp" "alarm.cpp" "buzzer.cpp" "display.cpp" "display_fields.cpp" "draw.cpp" "extio.cpp" "hardware.cpp" "history.cpp" "keys.cpp" "main.cpp" "menu.cpp" "nmea.cpp" "route_nmea.cpp" "pypilot_client.cpp" "sensors.cpp" "serial.cpp" "serial_nmea.cpp" "rs422_serial.cpp" "usb_host_serial.cpp" "usb_serial_protocol.cpp" "settings.cpp" "signalk.cpp" "signalk_protocol.cpp" "utils.cpp" "web.cpp" "web_app.cpp" "web_dashboard.cpp" "web_dashboard_ais.cpp" "dashboard_layout.cpp" "dashboard_display.cpp" "wireless.cpp" "zeroconf.cpp" "../../sensors/common/dhcp.c" "../../linenoise/linenoise.c"
	INCLUDE_DIRS "." "../../linenoise"  REQUIRES arduino nvs_flash esp_http_server esp_lcd esp_psram app_update usb
)

# Rebuild embedded pages when their sources change, including for plain idf.py.
file(GLOB WEB_ASSETS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.html"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.js"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.css"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/*.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/../data/favicon.ico")
set(WEB_HEADER "${CMAKE_CURRENT_BINARY_DIR}/web_data.h")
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
