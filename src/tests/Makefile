# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

CXX ?= c++
CPPFLAGS += -I../main
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare -MMD -MP

PROGRAMS := test testdraw testhistory testsettings
COMMON := ../main

.PHONY: all check check-full clean
all: $(PROGRAMS)

test: test.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

testdraw: testdraw.o draw.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -lGL -lGLU -lglut -o $@

testhistory: testhistory.o history.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -pthread -o $@

testsettings: testsettings.o settings.o
	$(CXX) $(LDFLAGS) $^ $(LDLIBS) -o $@

draw.o: $(COMMON)/draw.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

history.o: $(COMMON)/history.cpp
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -pthread -c $< -o $@

settings.o: $(COMMON)/settings.cpp
	$(CXX) $(CPPFLAGS) -Istubs $(CXXFLAGS) -c $< -o $@

check: all
	./test
	./testsettings
	./testhistory --quick

check-full: check
	./testhistory --full

clean:
	$(RM) $(PROGRAMS) *.o *.d

-include $(wildcard *.d)
