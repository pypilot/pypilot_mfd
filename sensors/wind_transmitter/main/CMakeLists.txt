# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

idf_component_register(SRCS "main.c" "../../common/lis2dw.c" "../../common/web.c"  "../../common/wireless.c" "../../common/settings.c" "../../common/dhcp.c" "../../common/reset.c"
	INCLUDE_DIRS "."
	EMBED_TXTFILES index.html
)
