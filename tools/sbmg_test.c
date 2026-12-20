/* SPDX-License-Identifier: MIT-0 */
/* tools/sbmg-test.sh: backboardd's MobileGestalt switch (tools/ios27/brightness/sbmg.h) on the host */
#include <stdio.h>
#include <stdlib.h>
#include "../tools/ios27/brightness/sbmg.h"

static int failed;

static void
check(int ok, const char *what)
{
	if (!ok) {
		printf("sbmg_test: FAIL %s\n", what);
		failed = 1;
	}
}

int
main(void)
{
	static const char *const plain[] = { "DeviceCoverGlassColor", "DeviceRGBColor", "DeviceBackingColor" };
	static const char *const others[] = {
		"DeviceRGBColorX", "deviceRGBColor", "DeviceRGB", "", "ProductType", "DeviceEnclosureRGBColor",
		"DeviceColor", "9N7qIucqhr0Cy2/Tk27/h", "h9jDsbgj7xIVeIQ8S3/X3Q", " DeviceRGBColor",
	};

	/* off: nothing answered, nothing reported, whatever the key or the time */
	for (int i = 0; i < 3; i++) {
		check(!sbmg_answer_now(0, plain[i]), "bb_mg=0 answers a colour key");
		check(!sbmg_answer_now(SBMG_LOG_SLOW, plain[i]), "bb_mg=1 answers a colour key");
		check(sbmg_answer_now(SBMG_COLOUR_NOW, plain[i]), "bb_mg=2 does not answer a colour key");
		check(sbmg_answer_now(SBMG_COLOUR_NOW | SBMG_LOG_SLOW, plain[i]), "bb_mg=3 does not answer a colour key");
	}
	check(!sbmg_report(0, 100000), "bb_mg=0 reports");
	check(!sbmg_report(SBMG_COLOUR_NOW, 100000), "bb_mg=2 reports");
	/* the obfuscated names: every one a colour key, as its plain name */
	check(sbmg_answer_now(SBMG_COLOUR_NOW, "9N7qIucqhr0Cy2/Tk27/hw"), "DeviceCoverGlassColor's hash");
	check(sbmg_answer_now(SBMG_COLOUR_NOW, "8/tysfSvORoyVg9IE901oQ"), "DeviceRGBColor's hash");
	check(sbmg_answer_now(SBMG_COLOUR_NOW, "CJcvxERO5v/3IWjDFKZKRw"), "DeviceBackingColor's hash");
	/* only those, whole */
	for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); i++) {
		if (sbmg_answer_now(SBMG_COLOUR_NOW | SBMG_LOG_SLOW, others[i])) {
			printf("sbmg_test: FAIL \"%s\" answered here\n", others[i]);
			failed = 1;
		}
	}
	check(!sbmg_answer_now(~0u, NULL), "no key answered");
	/* reports from SBMG_SLOW_MS on */
	check(!sbmg_report(SBMG_LOG_SLOW, SBMG_SLOW_MS - 1), "a question just under the bar reported");
	check(sbmg_report(SBMG_LOG_SLOW, SBMG_SLOW_MS), "a question at the bar not reported");
	check(sbmg_report(SBMG_LOG_SLOW, 5000), "a 5 s question not reported");
	check(!sbmg_report(SBMG_LOG_SLOW, 0), "an instant question reported");
	if (failed) {
		return 1;
	}
	printf("sbmg_test: all good\n");
	return 0;
}
