#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The sample area: entries of any size, placement, delete, a restart (tests/storage_test.py).
cd "$(dirname "$0")/.." && python3 tests/storage_test.py
