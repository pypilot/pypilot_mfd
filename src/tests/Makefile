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

PROGRAMS := testjson testdraw testhistory testsettings testhardware testextio testjlx
COMMON := ../main

.PHONY: all check check-hardware check-full clean
all: $(PROGRAMS)

testjson: testjson.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testdraw: testdraw.o draw.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -lGL -lGLU -lglut -o $@

testhistory: testhistory.o history.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -pthread -o $@

testsettings: testsettings.o settings.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testhardware: testhardware.o draw.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testextio: testextio.o extio.o hardware.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testjlx: jlx.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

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
	./testhistory --quick

check-full: check
	./testhistory --full

clean:
	$(RM) $(PROGRAMS) test *.o *.d

-include $(wildcard *.d)
