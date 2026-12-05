#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Synthetic, no-device tests for tools/filevol-extents.py."""
import importlib.util
from pathlib import Path

PATH = Path(__file__).with_name("filevol-extents.py")
spec = importlib.util.spec_from_file_location("filevol_extents", PATH)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def run():
    good = [
        (0, 0x100000, 4096, 0),
        (4096, 0x200000, 4096, module.FIEMAP_EXTENT_LAST | module.FIEMAP_EXTENT_UNWRITTEN),
    ]
    batches = iter((good,))
    original = module._fiemap
    module._fiemap = lambda *args: next(batches)
    try:
        result = module.build_map(0, 8192, 100, 1000)
        assert result["extents"] == [
            {"file_lba": 0, "lba": 356, "blocks": 1},
            {"file_lba": 1, "lba": 612, "blocks": 1},
        ]
        assert len(result["sha256"]) == 64
    finally:
        module._fiemap = original

    def refused(extents, file_size=8192, blocks=1000):
        batches = iter((extents,))
        module._fiemap = lambda *args: next(batches)
        try:
            module.build_map(0, file_size, 100, blocks)
        except module.MapError:
            pass
        else:
            raise AssertionError("unsafe extent map was accepted: %r" % (extents,))
        finally:
            module._fiemap = original

    refused([(4096, 0x100000, 4096, module.FIEMAP_EXTENT_LAST)])  # hole at start
    refused([(0, 0x100000, 4096, module.FIEMAP_EXTENT_LAST)])  # short map
    refused([(0, 0x100000, 4096, 0x4), (4096, 0x200000, 4096, module.FIEMAP_EXTENT_LAST)])  # delayed allocation
    refused([(0, 0x100000, 8192, module.FIEMAP_EXTENT_LAST)], blocks=1)  # partition overrun
    refused([(0, 0x100000, 4096, 0), (4096, 0x100000, 4096, module.FIEMAP_EXTENT_LAST)])  # overlap

    # Pagination must resume after the last logical byte returned by a full batch.
    calls = []
    def pages(fd, start, length, count=module.MAX_EXTENTS_PER_CALL):
        calls.append(start)
        if start == 0:
            return [(0, 0x100000, 4096, 0)]
        return [(4096, 0x200000, 4096, module.FIEMAP_EXTENT_LAST)]
    module._fiemap = pages
    try:
        paginated = module.build_map(0, 8192, 0, 1000)
        assert calls == [0, 4096], calls
        assert len(paginated["extents"]) == 2
    finally:
        module._fiemap = original
    print("filevol-extents-test: 7 synthetic safety cases passed")


if __name__ == "__main__":
    run()
