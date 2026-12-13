#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

from pathlib import Path
import struct
import subprocess
import sys
import tempfile


def check_iconset(directory):
    for base in (16, 32, 128, 256, 512):
        for scale, suffix in ((1, ''), (2, '@2x')):
            path = directory / f'icon_{base}x{base}{suffix}.png'
            with path.open('rb') as image:
                header = image.read(24)
            size = base * scale
            if (not header.startswith(b'\x89PNG\r\n\x1a\n') or
                    struct.unpack('>II', header[16:24]) != (size, size)):
                raise ValueError(f'Invalid icon: {path.name}')


if __name__ == '__main__':
    renderer, source = sys.argv[1:]
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        if source == '--empty':
            empty = directory / 'empty.svg'
            empty.touch()
            result = subprocess.run([renderer, empty, directory])
            if result.returncode != 1 or any(directory.glob('*.png')):
                sys.exit('Expected rejection of an empty SVG without output')
        else:
            subprocess.run([renderer, source, directory], check=True)
            check_iconset(directory)
