# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

CXX ?= c++
PYTHON ?= python3
CPPFLAGS += -I../main -DCONFIG_IDF_TARGET_ESP32S3
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -MMD -MP

PROGRAMS := testjson testdraw testhistory testsettings testtokenizer testhardware testextio testjlx testusbserial testusbhost testpypilot testsignalk testoutputrouting testrs422 testais testroute testdisplaypages testmenu
COMMON := ../main

.PHONY: all check check-hardware check-full clean testdisplaypages testmenu linux-tests
all: $(PROGRAMS)

testdisplaypages testmenu: linux-tests

linux-tests:
	$(MAKE) -C ../linux ../tests/testdisplaypages ../tests/testmenu

testjson: testjson.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testdraw: testdraw.o draw.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -lGL -lGLU -lglut -o $@

testhistory: testhistory.o history.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -pthread -o $@

testsettings: testsettings.o settings.o usb_serial_protocol.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testtokenizer: testtokenizer.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testhardware: testhardware.o draw.o hardware.o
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

testroute.o: testroute.cpp
	$(CXX) $(CPPFLAGS) -I../linux/include -I../linux $(CXXFLAGS) -c $< -o $@

testais: testais.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testais.o: testais.cpp
	$(CXX) $(CPPFLAGS) -I../linux/include -I../linux $(CXXFLAGS) -c $< -o $@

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

$(COMMON)/fonts.h: ../generate_font.py ../font.ttf
	@set -e; trap 'rm -f "$@.tmp"' 0; \
	    $(PYTHON) ../generate_font.py ../font.ttf > "$@.tmp"; \
	    mv "$@.tmp" "$@"

draw.o: $(COMMON)/draw.cpp $(COMMON)/fonts.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

hardware.o: $(COMMON)/hardware.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

history.o: $(COMMON)/history.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -c $< -o $@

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
	./testsettings
	./testtokenizer
	./testusbserial
	./testusbhost
	./testpypilot
	./testais
	./testroute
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
