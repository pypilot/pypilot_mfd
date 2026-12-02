# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

CXX ?= c++
.DEFAULT_GOAL := all
CC ?= cc
# Use ccache when installed; make CCACHE= disables it.
CCACHE ?= $(shell command -v ccache 2>/dev/null)
PYTHON ?= python3
PKG_CONFIG ?= pkg-config
CPPFLAGS += -Iinclude -I. -Ibuild -I../main -I../../linenoise -DCONFIG_IDF_TARGET_ESP32S3
CXXFLAGS ?= -O0 -g
CXXFLAGS += -std=c++20 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -MMD -MP
CFLAGS ?= -O0 -g
CFLAGS += -MMD -MP
build/linux/signalk.o: private CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libcurl)
LDLIBS += -pthread -lz $(shell $(PKG_CONFIG) --libs libcurl)

# Only the on-screen LCD window needs freeglut and OpenGL.
GLUT ?= auto
ifeq ($(GLUT),auto)
HAVE_GLUT := $(shell $(PKG_CONFIG) --exists glut gl && echo 1 || echo 0)
else
HAVE_GLUT := $(GLUT)
endif
ifeq ($(HAVE_GLUT),1)
build/linux/platform.o: private CPPFLAGS += -DLINUX_GLUT $(shell $(PKG_CONFIG) --cflags glut gl 2>/dev/null)
LDLIBS += $(shell $(PKG_CONFIG) --libs glut gl 2>/dev/null || echo -lglut -lGL)
endif
# Switching GLUT on or off also invalidates an existing platform.o.
build/linux/platform.o: build/linux/.glut-$(HAVE_GLUT)
build/linux/.glut-%:
	@mkdir -p $(@D)
	@rm -f build/linux/.glut-0 build/linux/.glut-1
	@touch $@

# Sound is optional at build time as well as at runtime.
AUDIO ?= $(shell $(PKG_CONFIG) --exists sdl2 && echo 1 || echo 0)
ifeq ($(AUDIO),1)
build/linux/audio.o: private CPPFLAGS += -DLINUX_AUDIO_SDL2 $(shell $(PKG_CONFIG) --cflags sdl2)
LDLIBS += $(shell $(PKG_CONFIG) --libs sdl2)
endif

# Discovery is optional; explicit IP/hostname connections also work without it.
MDNS ?= $(shell $(PKG_CONFIG) --exists avahi-client && echo 1 || echo 0)
ifeq ($(MDNS),1)
build/linux/zeroconf.o: private CPPFLAGS += -DLINUX_MDNS_AVAHI $(shell $(PKG_CONFIG) --cflags avahi-client)
LDLIBS += $(shell $(PKG_CONFIG) --libs avahi-client)
endif

SHARED := main draw font_storage hardware color_scheme display display_fields menu keys settings history alarm ais ais_track utils sensors nmea route_nmea serial serial_nmea rs422_serial usb_serial_protocol usb_host_serial pypilot_client signalk_protocol zeroconf web_app web_dashboard web_dashboard_ais web_color_schemes dashboard_layout dashboard_display
HOST := main platform storage console audio extio services zeroconf signalk web
OBJECTS := $(addprefix build/shared/,$(addsuffix .o,$(SHARED))) \
           $(addprefix build/linux/,$(addsuffix .o,$(HOST))) build/linenoise.o

COLOR_HEADER := ../main/color_scheme_data.h
COLOR_CSS := ../data/color-schemes.css
$(COLOR_HEADER) $(COLOR_CSS) &: ../generate_color_schemes.py ../data/color-schemes.json
	$(PYTHON) ../generate_color_schemes.py
$(OBJECTS): | $(COLOR_HEADER)

.PHONY: all clean check check-dashboard install-deps
all: pypilot_mfd

pypilot_mfd: $(OBJECTS)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Reuse the application, socket and HTTP server objects. Compile just these
# platform files for service mode so either binary can be built incrementally.
SERVICE_VARIANTS := main platform audio zeroconf services
SERVICE_OBJECTS := $(filter-out $(addprefix build/linux/,$(addsuffix .o,$(SERVICE_VARIANTS) signalk)),$(OBJECTS)) \
                   $(addprefix build/static-service/,$(addsuffix .o,$(SERVICE_VARIANTS)))
.PHONY: static-service
static-service: pypilot_mfd-static

pypilot_mfd-static: $(SERVICE_OBJECTS)
	$(CXX) $(LDFLAGS) -static $^ -pthread -lz -o $@

build/static-service/%.o: %.cpp | $(COLOR_HEADER)
	@mkdir -p $(@D)
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) -DLINUX_STATIC_SERVICE -c $< -o $@

build/check_storage: check_storage.cpp storage.cpp storage.h
	@mkdir -p $(@D)
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) check_storage.cpp storage.cpp $(LDFLAGS) -o $@

build/check_atomic_file: check_atomic_file.cpp ../main/atomic_file.h
	@mkdir -p $(@D)
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LDFLAGS) -Wl,--wrap=fwrite,--wrap=fflush,--wrap=fsync,--wrap=fclose,--wrap=rename -o $@

../tests/testdisplaypages: ../tests/testdisplaypages.cpp $(filter-out build/linux/main.o build/shared/pypilot_client.o,$(OBJECTS))
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(filter-out build/linux/main.o build/shared/pypilot_client.o,$(OBJECTS)) $(LDFLAGS) -Wl,--wrap=esp_timer_get_time $(LDLIBS) -o $@

../tests/testmenu: ../tests/testmenu.cpp ../main/menu.cpp $(filter-out build/linux/main.o build/shared/menu.o,$(OBJECTS))
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(filter-out build/linux/main.o build/shared/menu.o,$(OBJECTS)) $(LDFLAGS) -Wl,--wrap=esp_timer_get_time $(LDLIBS) -o $@

build/shared/%.o: ../main/%.cpp
	@mkdir -p $(@D)
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

build/linux/%.o: %.cpp
	@mkdir -p $(@D)
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

build/linenoise.o: ../../linenoise/linenoise.c
	@mkdir -p $(@D)
	$(CCACHE) $(CC) $(CFLAGS) -Dtcsetattr=linux_console_tcsetattr -c $< -o $@

../main/fonts.h: ../generate_font.py ../font.ttf ../main/font_config.h
	$(PYTHON) ../generate_font.py ../font.ttf --output $@

build/shared/font_storage.o: ../main/fonts.h

WEB_ASSETS := $(sort $(wildcard ../data/*.html ../data/*.js ../data/*.css ../data/*.json) $(COLOR_CSS) ../data/favicon.ico)
# Directory changes also invalidate the bundle when an asset is removed.
build/web_data.h: Makefile ../data ../filetoarray.py $(WEB_ASSETS)
	@mkdir -p $(@D)
	$(PYTHON) ../filetoarray.py --gzip --output $@ $(WEB_ASSETS)

build/shared/web_app.o: build/web_data.h

build/dashboard_builtin_data.h: ../filetoarray.py ../data/dashboard-presets.json
	@mkdir -p $(@D)
	$(PYTHON) ../filetoarray.py --compact-json --output $@ ../data/dashboard-presets.json

build/shared/dashboard_layout.o: build/dashboard_builtin_data.h

# Debian/Ubuntu. Run as: sudo make install-deps (or sudo make -C linux install-deps).
install-deps:
	apt-get update
	apt-get install -y build-essential pkg-config ccache $(GLUT_DEV_PACKAGES) libboost-dev libcurl4-openssl-dev libsdl2-dev libavahi-client-dev avahi-daemon zlib1g-dev python3 python3-pil python3-fonttools python3-numpy python3-shapely python3-websocket nodejs

# A normal install includes the packages for the desktop and graphics tests.
ifneq ($(GLUT),0)
GLUT_DEV_PACKAGES := freeglut3-dev libgl1-mesa-dev libglu1-mesa-dev
endif

check: pypilot_mfd ../tests/testdisplaypages ../tests/testmenu build/check_storage build/check_atomic_file
	$(PYTHON) ../generate_color_schemes.py --check
	node check_colors.mjs
	node check_ais_tracks.mjs
	node check_gps_wind.mjs
	./build/check_storage
	./build/check_atomic_file
	../tests/testmenu
	../tests/testmenu mono
	$(PYTHON) check.py
	$(PYTHON) check_audio.py
	$(PYTHON) check_network.py
	$(PYTHON) check_signalk.py
	$(PYTHON) check_signalk_output.py
	$(PYTHON) check_web.py
	$(PYTHON) check_color_schemes.py
	$(PYTHON) check_service.py
	node check_dashboard_stream.mjs
	$(PYTHON) check_dashboard.py
	$(PYTHON) check_dashboard_ais.py
	$(PYTHON) check_dashboard_catalog.py
	$(PYTHON) check_dashboard_pages.py
	$(PYTHON) check_dashboard_names.py
	$(PYTHON) check_dashboard_actions.py
	$(PYTHON) check_dashboard_fill.py
	$(PYTHON) check_widget_ids.py
	$(PYTHON) check_dashboard_lcd.py
	$(PYTHON) check_command_font.py
	$(PYTHON) check_display_pages.py

clean:
	$(RM) pypilot_mfd pypilot_mfd-static
	$(RM) -r build

-include $(sort $(OBJECTS:.o=.d) $(SERVICE_OBJECTS:.o=.d))

check-dashboard: pypilot_mfd ../tests/testdisplaypages
	node check_dashboard_stream.mjs
	node check_gps_wind.mjs
	$(PYTHON) check_dashboard.py
	$(PYTHON) check_dashboard_ais.py
	$(PYTHON) check_dashboard_catalog.py
	$(PYTHON) check_dashboard_pages.py
	$(PYTHON) check_dashboard_names.py
	$(PYTHON) check_dashboard_actions.py
	$(PYTHON) check_dashboard_fill.py
	$(PYTHON) check_widget_ids.py
	$(PYTHON) check_dashboard_lcd.py
	$(PYTHON) check_command_font.py
	$(PYTHON) check_display_pages.py
