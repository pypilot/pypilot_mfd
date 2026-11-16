# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

idf_component_register(SRCS "display.cpp" "main.cpp" "../../src/main/web.cpp" "../../src/main/web_app.cpp" "../../src/main/serial.cpp" "../../src/main/wireless.cpp" "../../src/main/settings.cpp" "../../src/main/nmea.cpp" "../../src/main/utils.cpp"  "../../src/main/pypilot_client.cpp" "../../src/main/sensors.cpp" "../../src/main/signalk.cpp" "../../src/main/signalk_protocol.cpp" "../../src/main/zeroconf.cpp" "../../sensors/common/dhcp.c" "../../linenoise/linenoise.c"
	INCLUDE_DIRS "." "../../src/main" "../../linenoise"  REQUIRES arduino TFT_eSPI nvs_flash esp_http_server app_update dns_server
)
