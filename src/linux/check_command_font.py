# Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
#
# This Program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 3 of the License, or (at your option) any later version.

"""Standby/angle transitions must shrink and grow fonts without prior-state effects."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

here=Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='mfd-command-font-') as directory:
    passed=True
    for mode in ['rgb','mono']:
        root=Path(directory)/mode;root.mkdir()
        (root/'settings.json').write_text(json.dumps(dict(magic='3A61CF00',enabled_pages='A',
            disabled_dashboard_pages='',show_status=True,cur_page=0,mirror=0)))
        result=subprocess.run([str(here/'../tests/testdisplaypages'),mode,str(root),'0','1'],
            input='',capture_output=True,text=True,timeout=30,
            env={**os.environ,'MFD_CHECK_COMMAND_FONT':'1'})
        print('\n'.join(line for line in (result.stdout+result.stderr).splitlines() if line.startswith(('PASS','FAIL'))),flush=True)
        passed=passed and result.returncode==0
    assert passed,'Command font depends on the text displayed previously'
