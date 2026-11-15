# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

CXX ?= c++
CC ?= cc
# Use ccache when installed; make CCACHE= disables it.
CCACHE ?= $(shell command -v ccache 2>/dev/null)
PYTHON ?= python3
PKG_CONFIG ?= pkg-config
CPPFLAGS += -Iinclude -I. -I../main -I../../linenoise -DCONFIG_IDF_TARGET_ESP32S3
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++20 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -MMD -MP
CFLAGS ?= -O2 -g
CFLAGS += -MMD -MP
CPPFLAGS += $(shell $(PKG_CONFIG) --cflags libcurl)
LDLIBS += -lglut -lGL -pthread $(shell $(PKG_CONFIG) --libs libcurl)

# Sound is optional at build time as well as at runtime.
AUDIO ?= $(shell $(PKG_CONFIG) --exists sdl2 && echo 1 || echo 0)
ifeq ($(AUDIO),1)
CPPFLAGS += -DLINUX_AUDIO_SDL2 $(shell $(PKG_CONFIG) --cflags sdl2)
LDLIBS += $(shell $(PKG_CONFIG) --libs sdl2)
endif

# Discovery is optional; explicit IP/hostname connections also work without it.
MDNS ?= $(shell $(PKG_CONFIG) --exists avahi-client && echo 1 || echo 0)
ifeq ($(MDNS),1)
CPPFLAGS += -DLINUX_MDNS_AVAHI $(shell $(PKG_CONFIG) --cflags avahi-client)
LDLIBS += $(shell $(PKG_CONFIG) --libs avahi-client)
endif

SHARED := main draw hardware display menu keys settings history alarm ais utils sensors nmea serial serial_nmea usb_serial_protocol usb_host_serial pypilot_client signalk_protocol zeroconf
HOST := main platform console audio extio services zeroconf signalk
OBJECTS := $(addprefix build/shared/,$(addsuffix .o,$(SHARED))) \
           $(addprefix build/linux/,$(addsuffix .o,$(HOST))) build/linenoise.o

.PHONY: all clean check
all: pypilot_mfd

pypilot_mfd: $(OBJECTS)
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

build/shared/%.o: ../main/%.cpp
	@mkdir -p $(@D)
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

build/linux/%.o: %.cpp
	@mkdir -p $(@D)
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

build/linenoise.o: ../../linenoise/linenoise.c
	@mkdir -p $(@D)
	$(CCACHE) $(CC) $(CFLAGS) -Dtcsetattr=linux_console_tcsetattr -c $< -o $@

../main/fonts.h: ../generate_font.py ../font.ttf
	@set -e; trap 'rm -f "$@.tmp"' 0; \
	    $(PYTHON) ../generate_font.py ../font.ttf > "$@.tmp"; \
	    mv "$@.tmp" "$@"

build/shared/draw.o: ../main/fonts.h

check: pypilot_mfd
	$(PYTHON) check.py
	$(PYTHON) check_network.py
	$(PYTHON) check_signalk.py

clean:
	$(RM) pypilot_mfd
	$(RM) -r build

-include $(OBJECTS:.o=.d)
