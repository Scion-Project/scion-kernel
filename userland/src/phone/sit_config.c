/* SPDX-License-Identifier: MIT-0 */
/* sit_config.c: the lines of scion-phone.conf that a Pixel's modem has. See sit_client.h */
#include "sit_client.h"

static bool
yes(const char *v, bool *out)
{
	*out = strcmp(v, "1") == 0;
	return *out || strcmp(v, "0") == 0;
}

static bool
family(const char *v, uint8_t *out)
{
	*out = strcmp(v, "ipv4") == 0 ? SIT_IP4 : strcmp(v, "ipv6") == 0 ? SIT_IP6 : strcmp(v, "ipv4v6") == 0 ? SIT_IP46 : 0;
	return *out != 0;
}

static bool
name(const char *v, char out[SIT_APN])
{
	if (v[0] != 0 && !sit_apn_ok(v)) {
		return false;
	}
	memset(out, 0, SIT_APN);
	memcpy(out, v, strlen(v));
	return true;
}

void
sit_config_none(struct sit_config *c)
{
	memset(c, 0, sizeof(*c));
	c->ip = SIT_IP4;                                /* (what pdp_ip0 can carry) */
	c->ims_ip = SIT_IP46;
	memcpy(c->ims_apn, "ims", 4);
}

bool
sit_config_line(struct sit_config *c, const char *line)
{
	const char *v = strchr(line, '=');
	size_t n = v != NULL ? (size_t)(v - line) : 0;
	static const char *const key[] = { "radio", "calls", "ims", "roaming", "nr", "apn", "ip", "ims_apn", "ims_ip" };
	size_t i = 0;

	while (i < sizeof(key) / sizeof(key[0]) && (strlen(key[i]) != n || memcmp(key[i], line, n) != 0)) {
		i++;
	}
	switch (v != NULL ? i : sizeof(key)) {
	case 0: return yes(v + 1, &c->radio);
	case 1: return yes(v + 1, &c->calls);
	case 2: return yes(v + 1, &c->ims);
	case 3: return yes(v + 1, &c->abroad);
	case 4: return yes(v + 1, &c->nr);
	case 5: return name(v + 1, c->apn);
	case 6: return family(v + 1, &c->ip);
	case 7: return name(v + 1, c->ims_apn);
	case 8: return family(v + 1, &c->ims_ip);
	default: return false;
	}
}
