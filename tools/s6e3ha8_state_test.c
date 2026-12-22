/* SPDX-License-Identifier: MIT-0 */
/* drivers/display/panel/s6e3ha8/hakios.s6e3ha8_state.h: the panel-state verdict and line (kern.hakios.panel_state). */
#include <stdio.h>
#include <string.h>
#include "../drivers/display/panel/s6e3ha8/hakios.s6e3ha8_state.h"

static int failed, checks;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL: %s\n", what); } } while (0)

static void
fill(struct ha8_state *s, unsigned seed)
{
	memset(s, 0, sizeof(*s));
	s->have_pm = s->have_ca = s->have_b1 = s->have_df = s->have_de = s->have_dd = true;
	s->pm = 0x9d;
	for (int i = 0; i < HA8_STATE_CA; i++) s->ca[i] = s->ca_sent[i] = (uint8_t)(seed * 7 + i * 13);
	for (int i = 0; i < HA8_STATE_DF; i++) s->df[i] = s->df_sent[i] = (uint8_t)(seed * 5 + i * 11);
	for (int i = 0; i < HA8_STATE_DE; i++) s->de[i] = (uint8_t)(seed + i * 3);
	for (int i = 0; i < HA8_STATE_DD; i++) s->dd[i] = (uint8_t)(seed + i * 17);
	s->level = 134; s->ca_known = s->df_known = true; s->aor_sent = 0x040e; s->b1[0] = 0x04; s->b1[1] = 0x0e;
}

int
main(void)
{
	struct ha8_state a, b;
	char la[200], lb[200];

	for (unsigned seed = 0; seed < 200; seed++) {
		fill(&a, seed);
		CHECK(ha8_state_as_sent(&a), "as sent");
		ha8_state_line(&a, la, sizeof(la));
		CHECK(strstr(la, "AS-SENT") != NULL && strstr(la, "NOT-AS-SENT") == NULL, "line says AS-SENT");
		CHECK(strstr(la, "CA ok") && strstr(la, "B1 040e ok") && strstr(la, "DF ok"), "line ok fields");
		b = a; ha8_state_line(&b, lb, sizeof(lb));
		CHECK(strcmp(la, lb) == 0, "same state, same line");
		/* every byte of every register, changed in the panel, changes the line (CA/DF: NOT-AS-SENT; DE/DD: hash) */
		for (int i = 0; i < HA8_STATE_CA; i++) { b = a; b.ca[i] ^= 0x10; ha8_state_line(&b, lb, sizeof(lb));
			CHECK(!ha8_state_as_sent(&b) && strstr(lb, "CA DIFF@") && strcmp(la, lb), "CA byte drift"); }
		for (int i = 0; i < HA8_STATE_DF; i++) { b = a; b.df[i] ^= 0x01; ha8_state_line(&b, lb, sizeof(lb));
			CHECK(!ha8_state_as_sent(&b) && strstr(lb, "DF DIFF@") && strcmp(la, lb), "DF byte drift"); }
		for (int i = 0; i < HA8_STATE_DE; i++) { b = a; b.de[i] ^= 0x01; ha8_state_line(&b, lb, sizeof(lb));
			CHECK(strcmp(la, lb) != 0 && ha8_state_hash(&a) != ha8_state_hash(&b), "DE drift changes the line"); }
		for (int i = 0; i < HA8_STATE_DD; i++) { b = a; b.dd[i] ^= 0x80; ha8_state_line(&b, lb, sizeof(lb));
			CHECK(strcmp(la, lb) != 0, "DD drift changes the line"); }
		b = a; b.b1[1] ^= 1; ha8_state_line(&b, lb, sizeof(lb));
		CHECK(!ha8_state_as_sent(&b) && strstr(lb, "DIFF(sent 040e)"), "B1 drift");
		b = a; b.pm = 0x99; ha8_state_line(&b, lb, sizeof(lb));
		CHECK(strcmp(la, lb) != 0, "0A in the line");
		b = a; b.have_de = false; ha8_state_line(&b, lb, sizeof(lb));
		CHECK(!ha8_state_as_sent(&b) && strstr(lb, "NOT-AS-SENT"), "a read missing is not as sent");
		b = a; b.have_ca = false; memset(b.ca, 0, sizeof(b.ca)); ha8_state_line(&b, lb, sizeof(lb));
		CHECK(strstr(lb, "CA NOT-READ") && ha8_state_hash(&b) != ha8_state_hash(&a), "CA not read");
		b = a; b.df_known = false; ha8_state_line(&b, lb, sizeof(lb));
		CHECK(ha8_state_as_sent(&b) && strstr(lb, "DF found "), "DF never sent: as found");
		b = a; b.ca_known = false; b.ca[3] ^= 0xff; ha8_state_line(&b, lb, sizeof(lb));
		CHECK(ha8_state_as_sent(&b) && strcmp(la, lb) != 0, "no gamma sent: CA fingerprinted, not judged");
		b = a; b.level = 135; ha8_state_line(&b, lb, sizeof(lb));
		CHECK(strcmp(la, lb) != 0, "level in the line");
	}
	printf("s6e3ha8_state_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
