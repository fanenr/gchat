# SPDX-License-Identifier: GPL-3.0-or-later
"""Prefetch a target's verified archives, one record per source on stdout."""

import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deps


def main():
    targets = {"dmg": deps.manifest.DMG, "appimage": deps.manifest.APPIMAGE}
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=targets)
    parser.add_argument("--cache", type=Path, default=deps.DOWNLOADS)
    args = parser.parse_args()
    packages = targets[args.target]
    archives = deps.fetch_all(packages, args.cache)
    for name, _, url, digest in packages:
        print(name, digest, url, archives[name])


if __name__ == "__main__":
    main()
