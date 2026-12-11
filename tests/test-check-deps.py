#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Arthur <arthur63@163.com>
# SPDX-License-Identifier: GPL-3.0-or-later

import importlib.util
from pathlib import Path
import sys
import unittest

sys.dont_write_bytecode = True


def load_check_deps():
    script = Path(__file__).resolve().parent.parent / "packaging" / "check-deps.py"
    spec = importlib.util.spec_from_file_location("check_deps", script)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


check_deps = load_check_deps()


class ParseExpectedSha256Test(unittest.TestCase):
    DIGEST = "a" * 64
    OTHER = "b" * 64

    def test_bare_digest(self) -> None:
        self.assertEqual(
            check_deps.parse_expected_sha256(f"{self.DIGEST.upper()}\n", "wanted.tar.gz"),
            self.DIGEST,
        )

    def test_matching_filename_single_and_multi_line(self) -> None:
        single = f"{self.DIGEST}  dir/wanted.tar.gz\n"
        self.assertEqual(
            check_deps.parse_expected_sha256(single, "wanted.tar.gz"),
            self.DIGEST,
        )
        multi = (
            f"{self.OTHER}  unrelated.tar.gz\n"
            f"{self.DIGEST} *wanted.tar.gz\n"
        )
        self.assertEqual(
            check_deps.parse_expected_sha256(multi, "wanted.tar.gz"),
            self.DIGEST,
        )

    def test_mismatching_filename_rejected_on_single_line(self) -> None:
        single = f"{self.DIGEST}  unrelated.tar.gz\n"
        self.assertIsNone(check_deps.parse_expected_sha256(single, "wanted.tar.gz"))


if __name__ == "__main__":
    unittest.main()
