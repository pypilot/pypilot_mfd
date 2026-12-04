# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

set(receiver "${CMAKE_CURRENT_LIST_DIR}")
set(shared "${receiver}/../../src/main")
set(linenoise "${receiver}/../../linenoise")
if(IDF_TARGET STREQUAL "esp32")
    set(display_components arduino TFT_eSPI)
elseif(IDF_TARGET STREQUAL "esp32c6")
    set(c6_components esp_driver_usb_serial_jtag esp_driver_spi)
    set(radio_source "${shared}/sx1262.cpp")
endif()
idf_component_register(SRCS "${receiver}/display.cpp" "${receiver}/main.cpp" ${radio_source}
    "${shared}/web.cpp" "${shared}/web_app.cpp" "${shared}/serial.cpp"
    "${shared}/wireless.cpp" "${shared}/settings.cpp" "${shared}/nmea.cpp"
    "${shared}/utils.cpp" "${shared}/sensors.cpp" "${shared}/zeroconf.cpp"
    "${receiver}/../../sensors/common/dhcp.c" "${linenoise}/linenoise.c"
    INCLUDE_DIRS "${receiver}" "${shared}" "${linenoise}"
    REQUIRES ${display_components} nvs_flash esp_http_server app_update
             esp_driver_gpio esp_driver_uart ${c6_components} esp_wifi esp_timer spi_flash tcp_transport
)

# Keep generated assets local to each board's build.
set(MFD_WEB_SOURCE "${receiver}/../../src")
set(RECEIVER_WEB_HEADER "${CMAKE_CURRENT_BINARY_DIR}/data.h")
target_include_directories(${COMPONENT_LIB} BEFORE PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
file(GLOB RECEIVER_WEB_ASSETS CONFIGURE_DEPENDS
    "${MFD_WEB_SOURCE}/data/*.html"
    "${MFD_WEB_SOURCE}/data/*.js"
    "${MFD_WEB_SOURCE}/data/*.css"
    "${MFD_WEB_SOURCE}/data/*.json"
    "${MFD_WEB_SOURCE}/data/favicon.ico")
add_custom_command(OUTPUT "${RECEIVER_WEB_HEADER}"
    COMMAND "${PYTHON}" "${MFD_WEB_SOURCE}/filetoarray.py"
            --gzip --output "${RECEIVER_WEB_HEADER}" ${RECEIVER_WEB_ASSETS}
    DEPENDS ${RECEIVER_WEB_ASSETS} "${MFD_WEB_SOURCE}/filetoarray.py"
    VERBATIM)
add_custom_target(receiver_web_assets DEPENDS "${RECEIVER_WEB_HEADER}")
add_dependencies(${COMPONENT_LIB} receiver_web_assets)
