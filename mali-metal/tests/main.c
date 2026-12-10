/* SPDX-License-Identifier: MIT */
#include <stdlib.h>

#include "mm_test.h"

unsigned mm_test_failures, mm_test_checks;

int
main(void)
{
   mm_test_scratch();
   mm_test_encoder();
   mm_test_objects();
   mm_test_drm();
   mm_test_replay();
   mm_test_m3();
   mm_test_compute();
   mm_test_n5();
   mm_test_n71();
   mm_test_n8();
   mm_test_n9();
   mm_test_n10();
   mm_test_n11();
   mm_test_n11_xr();
   mm_test_n12_planes();
   if (mm_test_failures) {
      fprintf(stderr, "mali-metal: %u of %u checks FAILED\n", mm_test_failures, mm_test_checks);
      return 1;
   }
   printf("mali-metal: all %u checks passed\n", mm_test_checks);
   return 0;
}
