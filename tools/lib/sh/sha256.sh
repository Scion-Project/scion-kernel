# SPDX-License-Identifier: MIT-0
# shellcheck shell=sh
# tools/lib/sh/sha256.sh : sourced, never run. One definition of the SHA-256 helper that the root-build steps, the
# Metal cache tools and their tests used to define each for themselves.
#   sha [FILE...]   SHA-256 lines in shasum -a 256 / sha256sum's format ("<hex>  <name>"); with no FILE, of standard input.
#                   shasum (macOS) when there is one, else sha256sum (Linux).
sha() { if command -v shasum >/dev/null; then shasum -a 256 "$@"; else sha256sum "$@"; fi; }
