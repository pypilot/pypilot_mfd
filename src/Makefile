# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

JS_MIN  := $(patsubst %.js,%.min.js,$(wildcard *.js))
CSS_MIN := $(patsubst %.css,%.min.css,$(wildcard *.css))
HTML_MIN := $(patsubst %.html,%.min.html,$(wildcard *.html))


WEB_SRC := $(wildcard data/*.html data/*.js data/*.css data/*.json data/favicon.ico)
WEB_GZ  := $(addsuffix .gz,$(WEB_SRC))

all: main/data.h

main/data.h: Makefile data $(WEB_GZ) filetoarray.py
	python3 filetoarray.py $(WEB_GZ) > main/data.h

%.gz: %
	gzip -9 -c $< > $@

old_spifs:
	./mkspiffs/mkspiffs-0.2.3-7-gf248296-arduino-esp32-linux64/mkspiffs -b 4096 -p 256 -s 0x100000 -c data spiffs.bin
	esptool.py --chip esp32 --port /dev/ttyUSB0 --baud 460800 write_flash -z 0x320000 spiffs.bin

