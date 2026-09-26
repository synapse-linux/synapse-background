#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""CLI presentation must not follow the session locale; no Wayland access."""
import os
from pathlib import Path
import subprocess
import sys

binary = Path(sys.argv[1]).resolve()
base = {k: v for k, v in os.environ.items()
        if k not in {'LANG', 'LC_ALL', 'LC_MESSAGES', 'LANGUAGE'}}
base.update(LANG='C', WAYLAND_DISPLAY='synapse-locale-test-missing')
cases = [[], ['--help'], ['--version'], ['--unknown-option'],
         ['--check', '/synapse-locale-test-missing', '--format', 'text'],
         ['--check', '/synapse-locale-test-missing', '--format', 'json'],
         ['--wallpaper', '/missing', '--background', 'invalid']]
locales = [dict(LANG='it_IT.UTF-8'), dict(LC_ALL='it_IT.UTF-8'),
           dict(LC_MESSAGES='it_IT.UTF-8'), dict(LANG='de_DE.UTF-8'),
           dict(LC_ALL='tr_TR.UTF-8', LANGUAGE='it'),
           dict(LC_ALL='C', LANG='it_IT.UTF-8'),
           dict(LC_ALL='', LC_MESSAGES='it_IT.UTF-8', LANG='en_US.UTF-8')]

def run(args, env):
    p = subprocess.run([str(binary), *args], env=env, stdin=subprocess.DEVNULL,
                       capture_output=True, timeout=5)
    assert len(p.stdout) + len(p.stderr) < 65536
    return p.returncode, p.stdout, p.stderr

for args in cases:
    expected = run(args, base)
    if args == ['--help']:
        assert expected[0] == 0 and expected[1].startswith(b'Usage:')
    for locale in locales:
        actual = run(args, {**base, **locale})
        assert actual == expected, (args, locale, expected, actual)
print('PASS: 49 CLI locale comparisons; no compositor or image decoding')
