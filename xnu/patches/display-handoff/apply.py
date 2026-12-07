"""Install guarded Frankel PE_Video recovery and a QEMU-only CPU IOSurface test."""

from pathlib import Path
import sys

ANCHOR = "\tif (!IOService::start(provider)) {\n\t\treturn false;\n\t}\n\tvoid * vgpuFB = NULL;"
REPLACEMENT = "\tif (!IOService::start(provider)) {\n\t\treturn false;\n\t}\n\n\t/* Recover the bootloader's PE_Video handoff if early console setup left vinfo empty. */\n\tif (vinfo.v_baseaddr == 0 || vinfo.v_width == 0 || vinfo.v_height == 0 || vinfo.v_depth != 32) {\n\t\tPE_Video handoff = {};\n\t\tif (PE_current_console(&handoff) == 0 && handoff.v_baseAddr != 0 &&\n\t\t    handoff.v_width >= 320 && handoff.v_width <= 8192 &&\n\t\t    handoff.v_height >= 320 && handoff.v_height <= 8192 &&\n\t\t    handoff.v_depth == 32 && handoff.v_rowBytes >= handoff.v_width * 4 &&\n\t\t    (handoff.v_baseAddr & 3UL) == 0 && handoff.v_rowBytes != 0 &&\n\t\t    handoff.v_height <= (~0UL) / handoff.v_rowBytes) {\n\t\t\tIOLog(\"MiniIOMobileFramebuffer: recovering PE_Video handoff %ux%u stride %u at %#lx\\n\",\n\t\t\t    (unsigned)handoff.v_width, (unsigned)handoff.v_height, (unsigned)handoff.v_rowBytes,\n\t\t\t    (unsigned long)handoff.v_baseAddr);\n\t\t\thandoff.v_baseAddr |= 1UL; /* initialize_screen(): low bit marks a physical address */\n\t\t\tPE_initialize_console(&handoff, kPEGraphicsMode);\n\t\t\tIOLog(\"MiniIOMobileFramebuffer: recovered console framebuffer %ux%u depth %u at %#lx\\n\",\n\t\t\t    vinfo.v_width, vinfo.v_height, vinfo.v_depth, vinfo.v_baseaddr);\n\t\t} else {\n\t\t\tIOLog(\"MiniIOMobileFramebuffer: no valid PE_Video handoff (base %#lx, %lux%lu, stride %lu, depth %lu)\\n\",\n\t\t\t    handoff.v_baseAddr, handoff.v_width, handoff.v_height, handoff.v_rowBytes, handoff.v_depth);\n\t\t}\n\t}\n\n\tvoid * vgpuFB = NULL;"
SELFTEST_ANCHOR = "\tscanSetup();\n\tgScanOwner = this;\n\tif (gTimerCoalescing == 0 && mach_timer_coalescing_enabled) {"
SELFTEST_REPLACEMENT = "\tscanSetup();\n\tgScanOwner = this;\n\tuint32_t fbTest = 0;\n\tif (PE_parse_boot_argn(\"fb_test\", &fbTest, sizeof(fbTest)) && fbTest) {\n\t\tMiniIOSurface * testSurface = MiniIOSurfaceCreateSimple(64, 64, FOURCC('B', 'G', 'R', 'A'));\n\t\tif (testSurface != NULL) {\n\t\t\tuint32_t stride = testSurface->info.bytesPerRow / sizeof(uint32_t);\n\t\t\tif (stride >= 64 && testSurface->info.width >= 64 && testSurface->info.height >= 64 &&\n\t\t\t    fWidth >= 64 && fHeight >= 64 && fPanelWidth >= 64 && fPanelHeight >= 64) {\n\t\t\t\tuint32_t * pixels = (uint32_t *) testSurface->pixels();\n\t\t\t\tfor (uint32_t y = 0; y < 64; y++) {\n\t\t\t\t\tfor (uint32_t x = 0; x < 64; x++) {\n\t\t\t\t\t\tpixels[y * stride + x] = (((x >> 3) ^ (y >> 3)) & 1) ? 0xff00ff00u : 0xffff0000u;\n\t\t\t\t\t}\n\t\t\t\t}\n\t\t\t\tMiniIOSurfaceWritten(testSurface);\n\t\t\t\tconst int32_t src[4] = { 0, 0, 64, 64 };\n\t\t\t\tconst int32_t dst[4] = { (int32_t)fWidth - 64, (int32_t)fHeight - 64, 64, 64 };\n\t\t\t\tunsigned savedThreads = fThreads;\n\t\t\t\tIOLockLock(fSwapLock);\n\t\t\t\tfThreads = 1;\n\t\t\t\tfUnderCount = 0;\n\t\t\t\tdrawLayer(testSurface, src, dst);\n\t\t\t\tfUnderCount = 0;\n\t\t\t\tfThreads = savedThreads;\n\t\t\t\tIOLockUnlock(fSwapLock);\n\t\t\t\tuint32_t pxRed = (uint32_t)((uint64_t)dst[0] * fPanelWidth / fWidth);\n\t\t\t\tuint32_t pxGreen = (uint32_t)(((uint64_t)dst[0] + 12) * fPanelWidth / fWidth);\n\t\t\t\tuint32_t py = (uint32_t)((uint64_t)dst[1] * fPanelHeight / fHeight);\n\t\t\t\tvolatile uint32_t * redPixel = (volatile uint32_t *)(fBase + (size_t)py * fRowBytes + (size_t)pxRed * 4);\n\t\t\t\tvolatile uint32_t * greenPixel = (volatile uint32_t *)(fBase + (size_t)py * fRowBytes + (size_t)pxGreen * 4);\n\t\t\t\tuint32_t red = *redPixel, green = *greenPixel;\n\t\t\t\tif (red == 0xffff0000u && green == 0xff00ff00u) {\n\t\t\t\t\tIOLog(\"MiniIOMobileFramebuffer: CPU surface selftest PASS: red/green pixels verified\\n\");\n\t\t\t\t} else {\n\t\t\t\t\tIOLog(\"MiniIOMobileFramebuffer: CPU surface selftest FAIL: got %#x and %#x\\n\", red, green);\n\t\t\t\t}\n\t\t\t} else {\n\t\t\t\tIOLog(\"MiniIOMobileFramebuffer: CPU surface selftest got invalid surface geometry\\n\");\n\t\t\t}\n\t\t\tMiniIOSurfaceDrop(testSurface);\n\t\t} else {\n\t\t\tIOLog(\"MiniIOMobileFramebuffer: CPU surface selftest could not allocate IOSurface\\n\");\n\t\t}\n\t}\n\tif (gTimerCoalescing == 0 && mach_timer_coalescing_enabled) {"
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
    if SELFTEST_MARKER not in content:
        if content.count(SELFTEST_ANCHOR) != 1:
            raise SystemExit("MiniIOMobileFramebuffer::start scan anchor not found uniquely; refusing a blind selftest patch")
        content = content.replace(SELFTEST_ANCHOR, SELFTEST_REPLACEMENT)
    source.write_text(content)
    print("HAKIOS_DISPLAY_HANDOFF: PE_Video recovery and verified QEMU CPU IOSurface selftest installed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())