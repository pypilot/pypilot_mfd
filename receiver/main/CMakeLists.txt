# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

idf_component_register(SRCS "display.cpp" "main.cpp" "../../src/main/web.cpp" "../../src/main/web_app.cpp" "../../src/main/serial.cpp" "../../src/main/wireless.cpp" "../../src/main/settings.cpp" "../../src/main/nmea.cpp" "../../src/main/utils.cpp"  "../../src/main/sensors.cpp" "../../src/main/zeroconf.cpp" "../../sensors/common/dhcp.c" "../../linenoise/linenoise.c"
	INCLUDE_DIRS "." "../../src/main" "../../linenoise"  REQUIRES arduino TFT_eSPI nvs_flash esp_http_server app_update dns_server
)

# The classic ESP32 branch of web_app.cpp uses this compatibility header.
# Generate it during normal idf.py builds instead of relying on a leftover
# header from a manual make in src/data. No separate .gz files are created.
set(MFD_WEB_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
set(RECEIVER_WEB_HEADER "${MFD_WEB_SOURCE}/main/data.h")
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
