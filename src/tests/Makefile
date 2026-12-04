# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

CXX ?= c++
CCACHE ?= $(shell command -v ccache 2>/dev/null)
PYTHON ?= python3
CPPFLAGS += -I../main -DCONFIG_IDF_TARGET_ESP32S3
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -MMD -MP

PROGRAMS := testjson testdraw testthicklines testsubpixel testtriangle testtext testfonts testhistory testsettings testtokenizer testhardware testextio testjlx testusbserial testusbhost testpypilot testsignalk testoutputrouting testrs422 testais testroute testcurrent testdisplaypages testmenu testreceiver testismwind
COMMON := ../main
LDLIBS += -lz

.PHONY: all check check-hardware check-full clean testdisplaypages testmenu linux-tests testthicklines testsubpixel testtriangle testtext testfonts
all: $(PROGRAMS)

testdraw testhardware testthicklines testsubpixel testtriangle testtext: draw_settings.o
testdraw testhardware testthicklines testsubpixel testtriangle testtext testsettings: color_scheme.o

testdisplaypages testmenu: linux-tests

linux-tests:
	$(MAKE) -C ../linux ../tests/testdisplaypages ../tests/testmenu

testjson: testjson.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testdraw: testdraw.o draw.o font_storage.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -lGL -lGLU -lglut -o $@

# Match the current IDF size optimization, without changing the Linux app's -O0.
# Separate objects also allow: make testthicklines THICKLINE_OPT=-O2
THICKLINE_OPT ?= -Os
THICKLINE_FLAGS = $(filter-out -O%,$(CXXFLAGS)) $(THICKLINE_OPT) -DMFD_THICK_LINE_BENCHMARK
testthicklines: testthicklines$(THICKLINE_OPT).o graphics_benchmark$(THICKLINE_OPT).o thicklines_draw$(THICKLINE_OPT).o font_storage$(THICKLINE_OPT).o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -lGL -lglut -o $@

testthicklines$(THICKLINE_OPT).o: testthicklines.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

thicklines_draw$(THICKLINE_OPT).o: $(COMMON)/draw.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

graphics_benchmark$(THICKLINE_OPT).o: graphics_benchmark.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

testsubpixel$(THICKLINE_OPT).o: testsubpixel.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

testsubpixel: testsubpixel$(THICKLINE_OPT).o graphics_benchmark$(THICKLINE_OPT).o thicklines_draw$(THICKLINE_OPT).o font_storage$(THICKLINE_OPT).o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -lGL -lglut -o $@

text_benchmark$(THICKLINE_OPT).o: text_benchmark.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

testtext$(THICKLINE_OPT).o: testtext.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

testtext: testtext$(THICKLINE_OPT).o text_benchmark$(THICKLINE_OPT).o graphics_benchmark$(THICKLINE_OPT).o thicklines_draw$(THICKLINE_OPT).o font_storage$(THICKLINE_OPT).o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -lGL -lglut -o $@

# Write tracing is deliberately absent from the timing and production builds.
testtriangle$(THICKLINE_OPT).o: testtriangle.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -DMFD_TRIANGLE_AUDIT -c $< -o $@

triangle_audit_draw$(THICKLINE_OPT).o: $(COMMON)/draw.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -DMFD_TRIANGLE_AUDIT -c $< -o $@

testtriangle: testtriangle$(THICKLINE_OPT).o triangle_audit_draw$(THICKLINE_OPT).o font_storage$(THICKLINE_OPT).o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testhistory: testhistory.o history.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -pthread -o $@

testsettings: testsettings.o settings.o usb_serial_protocol.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

# Exercise the actual shared code with the classic ESP32 feature set.
RECEIVER_CPPFLAGS = $(filter-out -DCONFIG_IDF_TARGET_ESP32S3,$(CPPFLAGS)) -UCONFIG_IDF_TARGET_ESP32S3 -I../linux/include -I../linux
testreceiver: testreceiver.o receiver_settings.o receiver_web_app.o receiver_utils.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@
testreceiver.o: testreceiver.cpp
	$(CCACHE) $(CXX) $(RECEIVER_CPPFLAGS) $(CXXFLAGS) -c $< -o $@
receiver_%.o: $(COMMON)/%.cpp
	$(CCACHE) $(CXX) $(RECEIVER_CPPFLAGS) $(CXXFLAGS) -c $< -o $@
receiver_web_app.o: $(COMMON)/data.h
$(COMMON)/data.h: ../filetoarray.py ../Makefile $(wildcard ../data/*.html ../data/*.js ../data/*.css ../data/*.json ../data/favicon.ico)
	$(MAKE) -C .. main/data.h

testismwind: testismwind.o
	$(CXX) $(LDFLAGS) $^ -o $@

testtokenizer: testtokenizer.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testhardware: testhardware.o draw.o font_storage.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testextio: testextio.o extio.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testjlx: jlx.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testusbserial: testusbserial.o usb_serial_protocol.o serial_nmea.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testusbhost: testusbhost.o usb_serial_protocol.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testsignalk: testsignalk.o signalk_protocol.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testrs422: testrs422.o usb_serial_protocol.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testrs422.o: testrs422.cpp
	$(CXX) $(CPPFLAGS) -I. $(CXXFLAGS) -c $< -o $@

testoutputrouting: testoutputrouting.o serial_nmea.o usb_serial_protocol.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testoutputrouting.o: testoutputrouting.cpp
	$(CXX) $(CPPFLAGS) -I../linux/include -I../linux $(CXXFLAGS) -c $< -o $@

signalk_protocol.o: $(COMMON)/signalk_protocol.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

testroute: testroute.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testcurrent: testcurrent.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testroute.o: testroute.cpp
	$(CXX) $(CPPFLAGS) -I../linux/include -I../linux $(CXXFLAGS) -c $< -o $@

testais: testais.o ais_track.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testais.o: testais.cpp
	$(CXX) $(CPPFLAGS) -I../linux/include -I../linux $(CXXFLAGS) -c $< -o $@

ais_track.o: $(COMMON)/ais_track.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

testpypilot: testpypilot.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testpypilot.o: testpypilot.cpp
	$(CXX) $(CPPFLAGS) -I../linux/include -I../linux $(CXXFLAGS) -c $< -o $@

testusbhost.o: testusbhost.cpp
	$(CXX) $(CPPFLAGS) -I. $(CXXFLAGS) -c $< -o $@

serial_nmea.o: $(COMMON)/serial_nmea.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

testhardware.o: hardware.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

testextio.o: extio.cpp
	$(CXX) $(CPPFLAGS) -Istubs $(CXXFLAGS) -c $< -o $@

$(COMMON)/fonts.h: ../generate_font.py ../font.ttf $(COMMON)/font_config.h
	$(PYTHON) ../generate_font.py ../font.ttf --output $@

draw.o: $(COMMON)/draw.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

font_storage.o: $(COMMON)/font_storage.cpp $(COMMON)/fonts.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

font_storage$(THICKLINE_OPT).o: $(COMMON)/font_storage.cpp $(COMMON)/fonts.h
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

testfonts$(THICKLINE_OPT).o: testfonts.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(THICKLINE_FLAGS) -c $< -o $@

testfonts: testfonts$(THICKLINE_OPT).o font_storage$(THICKLINE_OPT).o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

hardware.o: $(COMMON)/hardware.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

history.o: $(COMMON)/history.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -c $< -o $@

color_scheme.o: $(COMMON)/color_scheme.cpp
	$(CCACHE) $(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

settings.o: $(COMMON)/settings.cpp
	$(CXX) $(CPPFLAGS) -Istubs $(CXXFLAGS) -c $< -o $@

usb_serial_protocol.o: $(COMMON)/usb_serial_protocol.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

extio.o: $(COMMON)/extio.cpp
	$(CXX) $(CPPFLAGS) -Istubs $(CXXFLAGS) -c $< -o $@

check-hardware: testhardware testextio testjlx
	./testhardware mono
	./testhardware rgb
	./testextio
	./testjlx

check: all check-hardware
	./testjson
	./testthicklines --mono --check-only
	./testthicklines --rgb --check-only
	./testsubpixel --mono --check-only
	./testsubpixel --rgb --check-only
	./testtriangle --mono
	./testtriangle --rgb
	./testtext --mono --check-only
	./testtext --rgb --check-only
	$(PYTHON) check_fonts.py
	./testsettings
	./testreceiver
	./testismwind
	./testtokenizer
	./testusbserial
	./testusbhost
	./testpypilot
	./testais
	./testroute
	./testcurrent
	./testsignalk
	./testoutputrouting
	./testrs422
	./testhistory --quick
	./testmenu
	$(PYTHON) ../linux/check_command_font.py
	$(PYTHON) ../linux/check_display_pages.py --quick

check-full: check
	./testhistory --full

clean:
	$(RM) $(PROGRAMS) test *.o *.d

-include $(wildcard *.d)

../main/color_scheme_data.h ../data/color-schemes.css &: ../generate_color_schemes.py ../data/color-schemes.json
	$(PYTHON) ../generate_color_schemes.py
$(PROGRAMS:%=%.o) draw.o hardware.o settings.o history.o extio.o signalk_protocol.o serial_nmea.o \
    font_storage.o draw_settings.o color_scheme.o usb_serial_protocol.o \
    testthicklines$(THICKLINE_OPT).o testsubpixel$(THICKLINE_OPT).o testtriangle$(THICKLINE_OPT).o \
    testtext$(THICKLINE_OPT).o graphics_benchmark$(THICKLINE_OPT).o text_benchmark$(THICKLINE_OPT).o \
    thicklines_draw$(THICKLINE_OPT).o triangle_audit_draw$(THICKLINE_OPT).o font_storage$(THICKLINE_OPT).o: | ../main/color_scheme_data.h
