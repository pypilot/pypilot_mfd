idf_component_register(SRCS "accel.cpp" "ais.cpp" "alarm.cpp" "buzzer.cpp" "display.cpp" "draw.cpp" "extio.cpp" "history.cpp" "keys.cpp" "main.cpp" "menu.cpp" "nmea.cpp" "pypilot_client.cpp" "sensors.cpp" "serial.cpp" "settings.cpp" "signalk.cpp" "utils.cpp" "web.cpp" "wireless.cpp" "zeroconf.cpp" "../../sensors/common/dhcp.c" "../../linenoise/linenoise.c"
	INCLUDE_DIRS "." "../../linenoise"  REQUIRES arduino nvs_flash esp_http_server esp_lcd app_update
)
