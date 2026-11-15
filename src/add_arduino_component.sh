# Copyright (C) 2024 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

mkdir -p components
cd components/
git clone --depth 1 https://github.com/espressif/arduino-esp32.git
cd arduino
git submodule update --init --recursive
cd ..
git clone --depth 1 --recursive https://github.com/me-no-dev/ESPAsyncWebServer
git clone --depth 1 --recursive https://github.com/me-no-dev/AsyncTCP
git clone --depth 1 --recursive https://github.com/olikraus/u8g2

