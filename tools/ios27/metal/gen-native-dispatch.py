#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""The frontend's per-process driver switch (docs/ios27/NATIVE-METAL.md, §7), generated from the bridge's header.

  gen-native-dispatch.py NativeMetalObjects.h OUTDIR

writes OUTDIR/NativeMetalDispatch.h and OUTDIR/NativeMetalDispatch.c. The header holds one function pointer per nmb_* of
the ABI (struct nmd_table, the live table `nmd`) and, unless NMD_NO_MACROS is defined, `#define nmb_x (nmd.x)` for each, so
the frontend's 160-odd call sites go through the table without changing. The table starts as metal2vulkan's bridge (the
nmb_* functions themselves). nmd_device_open() decides once per process, before the first object exists:

  - /var/local/mtl2-native absent, or this process not listed in it (mtl2-clients' syntax: names, "*", "-name"): the
    bridge, and nothing is logged (the default);
  - listed, but /var/local/mtl2-native-refused/<process> exists (mali-metal refused something on an earlier launch): the
    bridge, logged with the marker's reason (delete the marker to try mali-metal again);
  - listed: libmali_metal.dylib beside the loader (the bundle's PanVK) is opened, its mmd_abi[] table fills ours by name
    (a library that lacks any call of this frontend's ABI is not used), and its device is opened. When that device is
    refused, this launch uses the bridge and the marker is written.

From then on, the first refusal of any call (mali-metal's "not supported", through mm_set_refusal_hook) is logged once,
with the call and the reason, and writes the marker: the process carries on with mali-metal for the rest of its life (no
switch in the middle of a frame or with live objects) and gets the bridge from its next launch.

No code of metal2vulkan's is copied here: the bridge is called through its own C ABI, as the frontend always has.
"""
import importlib.util
import os
import sys

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location(
    "gen_stubs", os.path.join(here, "..", "..", "..", "mali-metal", "tools", "gen-stubs.py"))
gen_stubs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gen_stubs)

RUNTIME = r'''
#ifndef NMD_VAR
#define NMD_VAR "/var/local"
#endif
#ifndef NMD_LIBRARY_NAME
#define NMD_LIBRARY_NAME "libmali_metal.dylib"
#endif

/* The plug-in's log (HotMetal2.mm: the system log, and /var/local/mtl2.log when that exists). */
extern void sm2_logs(const char *s);

static void
nmd_log(const char *fmt, ...)
{
   char text[768];
   va_list ap;
   va_start(ap, fmt);
   vsnprintf(text, sizeof(text), fmt, ap);
   va_end(ap);
   sm2_logs(text);
}

static const char *
nmd_process(void)
{
#ifdef __APPLE__
   return getprogname();
#else
   return program_invocation_short_name;
#endif
}

/* mtl2-clients' syntax: names, "*" = all, "-NAME" = never NAME (wins over "*"). */
static bool
nmd_listed(const char *path)
{
   FILE *f = fopen(path, "r");
   if (!f)
      return false;
   char text[2048] = {0};
   size_t n = fread(text, 1, sizeof(text) - 1, f);
   fclose(f);
   text[n] = 0;
   char *save = NULL;
   bool yes = false;
   for (char *name = strtok_r(text, " ,\t\r\n", &save); name; name = strtok_r(NULL, " ,\t\r\n", &save)) {
      if (name[0] == '-' && !strcmp(name + 1, nmd_process()))
         return false;
      if (!strcmp(name, "*") || !strcmp(name, nmd_process()))
         yes = true;
   }
   return yes;
}

static void
nmd_marker_path(char *out, size_t size)
{
   snprintf(out, size, "%s/mtl2-native-refused/%s", NMD_VAR, nmd_process());
}

static void
nmd_mark(const char *call, const char *reason)
{
   char dir[256], path[512];
   snprintf(dir, sizeof(dir), "%s/mtl2-native-refused", NMD_VAR);
   mkdir(dir, 0777);
   chmod(dir, 0777);
   nmd_marker_path(path, sizeof(path));
   int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
   if (fd < 0) {
      nmd_log("native-metal: cannot write %s (%s): this process will try mali-metal again on its next launch", path,
              strerror(errno));
      return;
   }
   dprintf(fd, "nmb_%s: %s\n", call ? call : "?", reason ? reason : "");
   close(fd);
}

static int nmd_refused;

/* mali-metal's refusal hook: the first refusal of the process is logged and marked; the rest only counted. */
static void
nmd_on_refusal(const char *call, const char *reason)
{
   if (__atomic_exchange_n(&nmd_refused, 1, __ATOMIC_SEQ_CST))
      return;
   char path[512];
   nmd_marker_path(path, sizeof(path));
   nmd_log("native-metal: refused: nmb_%s: %s; this process stays on mali-metal, metal2vulkan from its next launch (%s)",
           call ? call : "?", reason ? reason : "", path);
   nmd_mark(call, reason);
}

static int nmd_is_native;

int
nmd_native(void)
{
   return nmd_is_native;
}

NmbDevice *
nmd_device_open(const char *loader, const char *cache)
{
   char path[512];
   if (!nmd_listed(NMD_VAR "/mtl2-native"))
      return nmb_device_open(loader, cache);
   nmd_marker_path(path, sizeof(path));
   FILE *m = fopen(path, "r");
   if (m) {
      char why[256] = {0};
      if (!fgets(why, sizeof(why), m))
         why[0] = 0;
      fclose(m);
      why[strcspn(why, "\n")] = 0;
      nmd_log("native-metal: listed in mtl2-native, but mali-metal refused on an earlier launch (%s: %s): metal2vulkan",
              path, why);
      return nmb_device_open(loader, cache);
   }
   const char *slash = loader ? strrchr(loader, '/') : NULL;
   char lib[512];
   snprintf(lib, sizeof(lib), "%.*s%s", slash ? (int)(slash - loader + 1) : 0, slash ? loader : "", NMD_LIBRARY_NAME);
   void *h = dlopen(lib, RTLD_NOW | RTLD_LOCAL);
   if (!h) {
      nmd_log("native-metal: listed in mtl2-native, but %s does not load (%s): metal2vulkan", lib, dlerror());
      return nmb_device_open(loader, cache);
   }
   struct nmd_abi_entry {
      const char *name;
      void (*fn)(void);
      bool implemented;
   };
   const struct nmd_abi_entry *abi = (const struct nmd_abi_entry *)dlsym(h, "mmd_abi");
   const unsigned *count = (const unsigned *)dlsym(h, "mmd_abi_count");
   void (*hook)(void (*)(const char *, const char *)) =
      (void (*)(void (*)(const char *, const char *)))dlsym(h, "mm_set_refusal_hook");
   if (!abi || !count || !hook) {
      nmd_log("native-metal: %s has no mmd_abi/mm_set_refusal_hook: metal2vulkan", lib);
      dlclose(h);
      return nmb_device_open(loader, cache);
   }
   struct nmd_table t = nmd;
   unsigned implemented = 0;
   for (unsigned i = 0; i < sizeof(nmd_names) / sizeof(nmd_names[0]); i++) {
      unsigned j = 0;
      while (j < *count && strcmp(abi[j].name, nmd_names[i].name))
         j++;
      if (j == *count) {
         /* a library built from an older header than this frontend's: not used */
         nmd_log("native-metal: %s lacks %s (built from another NativeMetalObjects.h): metal2vulkan", lib,
                 nmd_names[i].name);
         dlclose(h);
         return nmb_device_open(loader, cache);
      }
      memcpy((char *)&t + nmd_names[i].offset, &abi[j].fn, sizeof(abi[j].fn));
      implemented += abi[j].implemented;
   }
   hook(nmd_on_refusal);
   NmbDevice *d = t.device_open("starbite", cache);
   if (!d) {
      const char *why = t.last_error();
      if (!__atomic_load_n(&nmd_refused, __ATOMIC_SEQ_CST)) {
         /* a device that does not open is a refusal of the process, whatever its reason: marked */
         __atomic_store_n(&nmd_refused, 1, __ATOMIC_SEQ_CST);
         nmd_log("native-metal: mali-metal refused the device (%s): metal2vulkan for this launch and the next", why);
         nmd_mark("device_open", why);
      } else {
         nmd_log("native-metal: mali-metal refused the device: metal2vulkan for this launch and the next");
      }
      hook(NULL);
      return nmb_device_open(loader, cache);
   }
   nmd = t;
   nmd_is_native = 1;
   nmd_log("native-metal: mali-metal for this process (%s; %u of %u calls implemented, the rest refuse)", lib,
           implemented, (unsigned)(sizeof(nmd_names) / sizeof(nmd_names[0])));
   return d;
}
'''


def main():
    header, outdir = sys.argv[1:3]
    protos = gen_stubs.prototypes(header)
    with open(os.path.join(outdir, "NativeMetalDispatch.h"), "w") as h:
        h.write("/* Generated by tools/ios27/metal/gen-native-dispatch.py from NativeMetalObjects.h: do not edit. */\n")
        h.write("#ifndef NATIVE_METAL_DISPATCH_H\n#define NATIVE_METAL_DISPATCH_H\n#include \"bridge/NativeMetalObjects.h\"\n")
        h.write("#ifdef __cplusplus\nextern \"C\" {\n#endif\n")
        h.write("/* One entry per nmb_* call: metal2vulkan's bridge, or mali-metal's mmd_* when nmd_device_open picked it. */\n")
        h.write("struct nmd_table {\n")
        for ret, name, args in protos:
            sep = "" if ret.endswith("*") else " "
            h.write(f"   {ret}{sep}(*{name[4:]})({args});\n")
        h.write("};\nextern struct nmd_table nmd;\n")
        h.write("/* The device, from the driver /var/local/mtl2-native picks for this process (the bridge by default). */\n")
        h.write("NmbDevice *nmd_device_open(const char *loader, const char *cache);\n")
        h.write("/* 1 when this process runs on mali-metal. */\nint nmd_native(void);\n")
        h.write("#ifdef __cplusplus\n}\n#endif\n")
        h.write("#ifndef NMD_NO_MACROS\n")
        for _, name, _ in protos:
            h.write(f"#define {name} (nmd.{name[4:]})\n")
        h.write("#endif\n#endif\n")
    with open(os.path.join(outdir, "NativeMetalDispatch.c"), "w") as c:
        c.write("/* Generated by tools/ios27/metal/gen-native-dispatch.py from NativeMetalObjects.h: do not edit. */\n")
        c.write("#define _GNU_SOURCE\n#define NMD_NO_MACROS\n")
        c.write("#include <dlfcn.h>\n#include <errno.h>\n#include <fcntl.h>\n#include <stdarg.h>\n#include <stdio.h>\n")
        c.write("#include <stdlib.h>\n#include <string.h>\n#include <sys/stat.h>\n#include <unistd.h>\n")
        c.write("#include \"NativeMetalDispatch.h\"\n\n")
        c.write("struct nmd_table nmd = {\n")
        for _, name, _ in protos:
            c.write(f"   {name},\n")
        c.write("};\n\n")
        c.write("static const struct {\n   const char *name;\n   size_t offset;\n} nmd_names[] = {\n")
        for _, name, _ in protos:
            c.write(f"   {{\"{name}\", offsetof(struct nmd_table, {name[4:]})}},\n")
        c.write("};\n")
        c.write(RUNTIME)
    print(f"gen-native-dispatch: {len(protos)} nmb_* calls in the switch", file=sys.stderr)


main()
