#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""Synthetic, no-device tests for tools/filevol-extents.py."""
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile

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
    try:
        module.build_map(0, 4096, 100, 1000, partition_name="boot")
    except module.MapError:
        pass
    else:
        raise AssertionError("non-userdata partition was accepted")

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

    # The kernel can obtain this structured manifest from the already-loaded RAM APFS image,
    # so it does not need a long/truncated boot argument or a loader ABI extension.
    root = PATH.parents[1]
    with tempfile.TemporaryDirectory(prefix="filevol-payload-") as temp:
        temp = Path(temp)
        ramroot = temp / "ramroot"
        (ramroot / "share").mkdir(parents=True)
        manifest = {"format": "scion-filevol-extents-v1", "partition_name": "userdata", "lba_size": 4096,
                    "file_size": 4096, "partition_start_lba": 100, "partition_blocks": 100,
                    "extents": [{"file_lba": 0, "lba": 101, "blocks": 1}], "sha256": "0" * 64}
        expected = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode()
        (ramroot / "share" / "system-extents.json").write_bytes(expected)
        image = temp / "root.apfs"
        subprocess.run([sys.executable, str(root / "tools/apfs/mkapfs.py"), "-o", str(image),
                        "redwood=" + str(ramroot)], check=True, capture_output=True)
        got = subprocess.run([sys.executable, str(root / "tools/apfs/apfs.py"), "cat", str(image),
                              "/share/system-extents.json"], check=True, capture_output=True).stdout
        assert got == expected
    print("filevol-extents-test: 9 synthetic safety and RAM-payload cases passed")


if __name__ == "__main__":
    run()
