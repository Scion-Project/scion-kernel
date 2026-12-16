"""Install guarded Frankel PE_Video framebuffer handoff recovery."""

from pathlib import Path
import sys

ANCHOR = "\tif (!IOService::start(provider)) {\n\t\treturn false;\n\t}\n\tvoid * vgpuFB = NULL;"
REPLACEMENT = "\tif (!IOService::start(provider)) {\n\t\treturn false;\n\t}\n\n\t/* Recover the bootloader's PE_Video handoff if early console setup left vinfo empty. */\n\tif (vinfo.v_baseaddr == 0 || vinfo.v_width == 0 || vinfo.v_height == 0 || vinfo.v_depth != 32) {\n\t\tPE_Video handoff = {};\n\t\tif (PE_current_console(&handoff) == 0 && handoff.v_baseAddr != 0 &&\n\t\t    handoff.v_width >= 320 && handoff.v_width <= 8192 &&\n\t\t    handoff.v_height >= 320 && handoff.v_height <= 8192 &&\n\t\t    handoff.v_depth == 32 && handoff.v_rowBytes >= handoff.v_width * 4 &&\n\t\t    (handoff.v_baseAddr & 3UL) == 0 && handoff.v_rowBytes != 0 &&\n\t\t    handoff.v_height <= (~0UL) / handoff.v_rowBytes) {\n\t\t\tIOLog(\"MiniIOMobileFramebuffer: recovering PE_Video handoff %ux%u stride %u at %#lx\\n\",\n\t\t\t    (unsigned)handoff.v_width, (unsigned)handoff.v_height, (unsigned)handoff.v_rowBytes,\n\t\t\t    (unsigned long)handoff.v_baseAddr);\n\t\t\thandoff.v_baseAddr |= 1UL; /* initialize_screen(): low bit marks a physical address */\n\t\t\tPE_initialize_console(&handoff, kPEGraphicsMode);\n\t\t\tIOLog(\"MiniIOMobileFramebuffer: recovered console framebuffer %ux%u depth %u at %#lx\\n\",\n\t\t\t    vinfo.v_width, vinfo.v_height, vinfo.v_depth, vinfo.v_baseaddr);\n\t\t} else {\n\t\t\tIOLog(\"MiniIOMobileFramebuffer: no valid PE_Video handoff (base %#lx, %lux%lu, stride %lu, depth %lu)\\n\",\n\t\t\t    handoff.v_baseAddr, handoff.v_width, handoff.v_height, handoff.v_rowBytes, handoff.v_depth);\n\t\t}\n\t}\n\n\tvoid * vgpuFB = NULL;"
HANDOFF_MARKER = "recovering PE_Video handoff"
SELFTEST_MARKER = "CPU surface selftest PASS: red/green pixels verified"

def main() -> int:
    if len(sys.argv) != 2:
        print("usage: apply.py XNU_SOURCE_ROOT", file=sys.stderr)
        return 2
    root = Path(sys.argv[1]).resolve()
    source = root / "iokit/Kernel/MiniIOMobileFramebuffer.cpp"
    if not source.is_file():
        raise SystemExit(f"missing XNU display driver: {source}")
    content = source.read_text()
    if HANDOFF_MARKER not in content:
        if content.count(ANCHOR) != 1:
            raise SystemExit("MiniIOMobileFramebuffer::start anchor not found uniquely; refusing a blind handoff patch")
        content = content.replace(ANCHOR, REPLACEMENT)
    source.write_text(content)
    print("HAKIOS_DISPLAY_HANDOFF: guarded PE_Video recovery installed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())