/* SPDX-License-Identifier: MIT
 * tools/ios27/metal/native-dispatch-release.h: the part of native-metal's switch (gen-native-dispatch.py copies this file into
 * NativeMetalDispatch.c, without these lines) that sees a command buffer let go: one that failed ends the process or is
 * dropped, enough that completed prove the launch. */
/* N10: a command buffer that failed on the GPU (N9: a job that never finished, every frame, a black screen for good)
 * ends the process once it is marked, so that launchd starts it again on metal2vulkan; MTL2_NATIVE_FAILED_EXIT=0 (an
 * mtl2-env line) keeps it running on mali-metal, as before N10, for experiments that want more than the first. */
#define NMD_FAILED_EXIT_STATUS 70
static void
nmd_failed_exit(void)
{
   const char *stay = getenv("MTL2_NATIVE_FAILED_EXIT");
   if (nmd_stay)
      return; /* mtl2-native-stay: the exit is how a marked process gets metal2vulkan, which this one does not */
   if (stay && !strcmp(stay, "0")) {
      static int said;
      if (!__atomic_exchange_n(&said, 1, __ATOMIC_SEQ_CST))
         nmd_log("native-metal: MTL2_NATIVE_FAILED_EXIT=0: this process stays on mali-metal after its failed command "
                 "buffer");
      return;
   }
   nmd_log("native-metal: a command buffer failed on the GPU: %s exits (status %d) so that it is started again, on "
           "metal2vulkan (the marker)", nmd_process(), NMD_FAILED_EXIT_STATUS);
   _exit(NMD_FAILED_EXIT_STATUS);
}

static void
nmd_command_buffer_release(NmbCommandBuffer *cb)
{
   uint64_t status = cb ? nmd_mm_status(cb) : 0;
   if (status == 2 || status == 3) { /* committed, still running: mali-metal's release waits for it anyway (but on
                                      * its queue's own threads, from a handler, it does not: P1; nor does this) */
      nmd_mm_wait(cb, UINT64_MAX);
      status = nmd_mm_status(cb);
   }
   if (status == 5 && nmd_recover) {
      /* mtl2-native-recover: dropped in place, not marked; a long run of them restarts the process, unmarked */
      const unsigned long run = __atomic_add_fetch(&nmd_fail_run, 1, __ATOMIC_SEQ_CST);
      const unsigned long total = __atomic_add_fetch(&nmd_fail_total, 1, __ATOMIC_SEQ_CST);
      unsigned long p = 1;
      while (p < total && p <= (unsigned long)-1 / 10)
         p *= 10;
      if (p == total || run >= nmd_recover_run) {
         char why[256] = "";
         nmd_mm_error(cb, why, sizeof(why));
         nmd_log("native-metal: a command buffer failed on the GPU: %s; dropped, not marked (mtl2-native-recover): %lu "
                 "failed in this launch, %lu in a row", why[0] ? why : "no reason given", total, run);
      }
      if (run >= nmd_recover_run) {
         nmd_log("native-metal: %lu command buffers in a row failed on the GPU (MTL2_NATIVE_RECOVER_RUN %lu): %s exits "
                 "(status %d), not marked, so that it is started again on mali-metal", run, nmd_recover_run,
                 nmd_process(), NMD_FAILED_EXIT_STATUS);
         pthread_mutex_lock(&nmd_marker_lock);
         nmd_disarm(); /* no armed file: this end is no strike, so it never adds up to metal2vulkan */
         pthread_mutex_unlock(&nmd_marker_lock);
         _exit(NMD_FAILED_EXIT_STATUS);
      }
   } else if (status == 5) {
      char why[256] = "", reason[320];
      nmd_mm_error(cb, why, sizeof(why));
      snprintf(reason, sizeof(reason), "mali-metal: a command buffer failed on the GPU: %s",
               why[0] ? why : "no reason given");
      nmd_on_refusal("command_buffer_commit", reason);
      nmd_failed_exit();
   } else if (status == 4) {
      __atomic_store_n(&nmd_fail_run, 0, __ATOMIC_SEQ_CST);
      unsigned long n = __atomic_add_fetch(&nmd_completed, 1, __ATOMIC_SEQ_CST), p = 1;
      while (p < n && p <= (unsigned long)-1 / 10)
         p *= 10;
      if (!__atomic_load_n(&nmd_proven, __ATOMIC_SEQ_CST) && n >= nmd_proven_cbs && nmd_seconds() >= nmd_proven_s) {
         char path[512];
         unsigned long secs = nmd_seconds();
         int now_proven = 0;
         pthread_mutex_lock(&nmd_marker_lock);
         if (!__atomic_load_n(&nmd_refused, __ATOMIC_SEQ_CST) && !__atomic_exchange_n(&nmd_proven, 1, __ATOMIC_SEQ_CST)) {
            nmd_armed_path(path, sizeof(path));
            nmd_disarm();
            nmd_clear_strikes();
            now_proven = 1;
         }
         pthread_mutex_unlock(&nmd_marker_lock);
         if (now_proven)
            nmd_log("native-metal: this launch is proven (%lu command buffers completed in %lu s): %s is removed, so a "
                    "reboot, a kill or a crash from here does not send the next launch to metal2vulkan (a refusal or a "
                    "failed command buffer still does)", n, secs, path);
      } else if (p == n) {
         pthread_mutex_lock(&nmd_marker_lock);
         if (!__atomic_load_n(&nmd_refused, __ATOMIC_SEQ_CST) && !__atomic_load_n(&nmd_proven, __ATOMIC_SEQ_CST) &&
             !nmd_in_background)
            nmd_arm(n);
         pthread_mutex_unlock(&nmd_marker_lock);
      }
   }
   nmd_mm_release(cb);
}

