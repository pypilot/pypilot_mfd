# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

# Compatibility asset header used by the separate receiver project.
# The S3 firmware and Linux app generate web_data.h in their own build trees.
PYTHON ?= python3
.DEFAULT_GOAL := all

WEB_SRC := $(sort $(wildcard data/*.html data/*.js data/*.css data/*.json data/favicon.ico) data/color-schemes.css)

.PHONY: all clean
all: main/data.h

main/color_scheme_data.h data/color-schemes.css &: generate_color_schemes.py data/color-schemes.json
	$(PYTHON) generate_color_schemes.py

main/data.h: Makefile data $(WEB_SRC) filetoarray.py
	$(PYTHON) filetoarray.py --gzip --output $@ $(WEB_SRC)

clean:
	$(RM) main/data.h

