# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

idf_component_register(SRCS "accel.cpp" "ais.cpp" "alarm.cpp" "buzzer.cpp" "display.cpp" "draw.cpp" "extio.cpp" "hardware.cpp" "history.cpp" "keys.cpp" "main.cpp" "menu.cpp" "nmea.cpp" "pypilot_client.cpp" "sensors.cpp" "serial.cpp" "settings.cpp" "signalk.cpp" "utils.cpp" "web.cpp" "wireless.cpp" "zeroconf.cpp" "../../sensors/common/dhcp.c" "../../linenoise/linenoise.c"
	INCLUDE_DIRS "." "../../linenoise"  REQUIRES arduino nvs_flash esp_http_server esp_lcd esp_psram app_update
)
