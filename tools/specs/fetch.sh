#!/bin/sh
# SPDX-License-Identifier: LGPL-3.0-only
#
# Copyright (C) 2026 Corey Pennycuff
#
# This file is part of Ghoti.io PDF.
#
# Fetch the pinned third-party specs into third_party/specs (not committed), or the
# directory given as the first argument.  A file already there as pinned is
# kept, so this needs no network once it has run.  The pins are
# tools/specs/sources.txt and tools/specs/*.sha256.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
exec python3 -I "$root/tools/pins.py" fetch "$root/tools/specs" "${1:-$root/third_party/specs}"
