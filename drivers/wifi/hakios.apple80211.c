/*
 * Darwin-on-hakios: Apple80211, answered in the kernel. Darwin's Wi-Fi side (wifid, and through it Settings and the status bar)
 * talks to a driver in requests that were once ioctls and are, where the driver offers no user client, ioctls still: SIOCGA80211
 * and SIOCSA80211 on any socket, with a struct apple80211req naming the interface, a request type, a value, and a buffer in the
 * caller's memory (IO80211.framework: Apple80211Get/Set and their kin end there). XNU hands an interface ioctl it does not know
 * to the interface: hakios.net.c passes them here when its link is a radio. They are answered from the station boundary
 * (sys/hakios.sta.h): power, channels, a scan and what it heard, the network joined. What happens there by itself is told as a
 * driver tells it: kernel events of class 6 (IEEE 802.11), subclass 1, code = Apple80211's event number, data = the interface's
 * name in 16 bytes and the event's (read from a PF_SYSTEM socket). Every request is logged (who, get or set, type, value, length:
 * which ones wifid needs is found that way), never what it carries. The types and layouts are Apple's: the old ones as its open
 * IO80211 headers once described them (apple80211_ioctl.h, apple80211_var.h); where Darwin userland 16.5 or 27 differs, as read out
 * of that version's IO80211.framework, which fills and reads the same structures (_getScanData, _performAssociation and kin).
 * A join: ASSOCIATE (20) carries the name, maybe the access point, the passphrase as typed, and is answered at once; when the
 * station has joined or failed, event 9 says so and ASSOCIATE_RESULT (21) gives the result: 1 success, 21 a wrong passphrase
 * ("invalid PMK"), 9 a timeout, 2 anything else.
 */
#ifdef HAKIOS_APPLE80211_27     /* iOS 27 (24A446; the ios-27 tree defines it): requests, events and the ioctl path as in 16.5, */
#define A80211_SCAN_LEN_BAD             <                       /* but SCAN_REQ is 5528 bytes, the first 5456 these; */
#define A80211_RESULT_ELEMENTS          0x8e8 - 0x8c            /* SCAN_RESULT / CURRENT_NETWORK 2280: 2048 of elements, 92 more; */
#define A80211_RESULT_SIZE              2280
#define A80211_ASSOC_AUTH               uint16_t mode, unused_0; uint32_t auth_lower, auth_upper       /* ASSOCIATE 656, its */
#define A80211_ASSOC_REST               0x290 - 0x8c            /* authentication 32 bits wide: all after it 4 bytes on */
#define A80211_ASSOC_SIZE               656
#define A80211_ASSOC_KEY                0x4c
#else                           /* Darwin userland 16.5 */
#define A80211_SCAN_LEN_BAD             !=                      /* (an operator: the line's columns stay 16.5's) */
#define A80211_RESULT_ELEMENTS          1024
#define A80211_RESULT_SIZE              1164
#define A80211_ASSOC_AUTH               uint16_t mode, auth_lower, auth_upper, unused_0
#define A80211_ASSOC_REST               0x250 - 0x88
#define A80211_ASSOC_SIZE               592
#define A80211_ASSOC_KEY                0x48
#endif
#include <kern/kalloc.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <sys/errno.h>
#include <sys/kern_event.h>
#include <sys/kernel.h>
#include <sys/proc.h>
#include <sys/hakios.input.h>
#include <sys/hakios.net.h>
#include <sys/hakios.sta.h>
#include <sys/sockio.h>
#include <sys/systm.h>
#include <kern/thread_call.h>
#include <os/atomic_private.h>

#include "hakios.apple80211_lqm.h"
#include "hakios.dev_strict.h"

#define SIOCSA80211             0x802869c8u     /* _IOW('i', 200, struct apple80211req) */
#define SIOCGA80211             0xc02869c9u     /* _IOWR('i', 201, struct apple80211req) */

struct apple80211req {
	char req_if_name[16];
	int32_t req_type;
	int32_t req_val;
	uint32_t req_len;
	user_addr_t req_data __attribute__((aligned(8)));
};

/* ---- the layouts ------------------------------------------------------------------------------------------ */

#define CHANNEL_20MHZ           0x2u
#define CHANNEL_2GHZ            0x8u
#define CHANNEL_5GHZ            0x10u
#define CHANNEL_ACTIVE          0x80u           /* the radio may send there */
#define CHANNEL_DFS             0x100u

struct apple80211_channel {
	uint32_t version, channel, flags;
};

/* SUPPORTED_CHANNELS (27) and HW_SUPPORTED_CHANNELS (254): 4824 bytes */
struct apple80211_channels {
	uint32_t version, count;
	struct apple80211_channel channels[401];
	uint32_t unused;
};

/* CHANNELS_INFO (207): 10016 bytes; of each channel a byte in each of several rows, and a word of flags */
struct apple80211_channels_info {
	uint8_t unknown_0[12];
	uint16_t count;
	uint8_t unknown_1[800];
	uint8_t number[400], indoor[400], dfs[400], passive[400], wide_40[400], wide_80[400];
	uint8_t unknown_2[1602];
	uint32_t flags[400];
	uint8_t unknown_3[3600];
} __attribute__((packed));

/* SCAN_REQ (10): 5456 bytes */
struct apple80211_scan_request {
	uint32_t version, bss_type;
	uint8_t bssid[6], unused_0[2];
	uint32_t ssid_length;
	uint8_t ssid[32];
	uint32_t scan_type;                     /* 1: asking, 2: listening only */
	uint32_t phy_mode;
	uint16_t dwell_ms, unused_1;
	uint32_t rest_ms;
	uint32_t channel_count;
	struct apple80211_channel channels[400];
	uint64_t flags;
	uint32_t unused_2;
	uint32_t name_count;                    /* networks asked for by name, each in 56 bytes */
	uint8_t names[10][56];
	uint32_t short_ssid, unused_3;
};

/* SCAN_RESULT (11) and CURRENT_NETWORK (103): 1164 bytes */
struct apple80211_scan_result {
	uint32_t version;
	struct apple80211_channel channel;
	uint16_t noise_known;
	int16_t noise, snr, rssi;
	uint16_t beacon_interval, capability;
	uint8_t bssid[6];
	uint8_t rate_count, unused_0;
	uint32_t rates[15];                     /* Mbit/s */
	uint8_t ssid_length, ssid[32], unused_1[3];
	uint32_t age_ms;
	uint8_t flags, unused_2;
	uint16_t elements_length;               /* comes in as the room there is */
	uint8_t elements[A80211_RESULT_ELEMENTS];
};

/* ASSOCIATE (20): 592 bytes; of what follows the key (the RSN element wifid built, flags) nothing is used */
struct apple80211_assoc {
	uint32_t version;
	A80211_ASSOC_AUTH;
	uint32_t ssid_length;
	uint8_t ssid[32];
	uint8_t bssid[6], unused_1[2];
	uint32_t key_version, key_length, key_cipher;   /* cipher 10: a passphrase as typed; 6: the key (from 64 hex digits) */
	uint16_t key_flags, key_index;
	uint8_t key[64];
	uint8_t rest[A80211_ASSOC_REST];
};

#define CIPHER_PMK              6
#define CIPHER_PASSPHRASE       10

/*
 * wifi_noise=1: the noise floor the radio measured, and the SNR over it, told to wifid; the RSSI event in iOS 27's layout.
 * (The S9's default line since 10 December.) Told in the network joined (CURRENT_NETWORK), the link event, NOISE (17)
 * and the RSSI event (per-core RSSI, no 16.5 rates), when the radio has measured the floor (brcmfmac's PHY_NOISE, read
 * with the RSSI every 5 s; struct hakios_sta_quality's noise). Not measured, nothing is told: NOISE is refused, the
 * flags stay clear. (Until 12 December a stand-in of -92 dBm was told; the bars never came from it: iOS 27 scales them
 * from the RSSI alone.)
 * wifi_noise=0: no noise anywhere, NOISE refused, the RSSI event in 16.5's layout with the rates.
 */
static bool
noise_told(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t value = 0;

		on = PE_parse_boot_argn("wifi_noise", &value, sizeof(value)) && value != 0 ? 1 : 0;
	}
	return on == 1;
}

static int measured_noise;      /* dBm, the last the radio measured while joined; 0: none (hakios_apple80211_quality()) */

/* The noise floor to tell, or 0 when there is none to tell. */
static int
noise_now(void)
{
	int noise = os_atomic_load(&measured_noise, relaxed);

	return noise_told() && hakios_lqm_noise_known(noise) ? noise : 0;
}

_Static_assert(sizeof(struct apple80211_assoc) == A80211_ASSOC_SIZE && offsetof(struct apple80211_assoc, key) == A80211_ASSOC_KEY,
    "the association request as Darwin userland 16.5 has it");
_Static_assert(sizeof(struct apple80211_channels) == 4824, "the channel list as Darwin userland 16.5 has it");
_Static_assert(sizeof(struct apple80211_channels_info) == 10016 && offsetof(struct apple80211_channels_info, number) == 0x32e &&
    offsetof(struct apple80211_channels_info, flags) == 0x12d0, "the channels' description as Darwin userland 16.5 has it");
_Static_assert(sizeof(struct apple80211_scan_request) == 5456 && offsetof(struct apple80211_scan_request, channels) == 0x48 &&
    offsetof(struct apple80211_scan_request, flags) == 0x1308 && offsetof(struct apple80211_scan_request, names) == 0x1318,
    "the scan request as Darwin userland 16.5 has it");
_Static_assert(sizeof(struct apple80211_scan_result) == A80211_RESULT_SIZE && offsetof(struct apple80211_scan_result, ssid_length) == 0x60 &&
    offsetof(struct apple80211_scan_result, age_ms) == 0x84 && offsetof(struct apple80211_scan_result, elements) == 0x8c,
    "a scan's result as Darwin userland 16.5 has it");

/* Apple80211's events (APPLE80211_M_...) */
enum { EVENT_POWER_CHANGED = 1, EVENT_SSID_CHANGED = 2, EVENT_BSSID_CHANGED = 3, EVENT_LINK_CHANGED = 4, EVENT_ASSOC_DONE = 9,
       EVENT_SCAN_DONE = 10, EVENT_RSSI_CHANGED = 39 };

static const char interface_name[16] = "en0";   /* (drivers/net/hakios.net.c makes one interface, and that is its name) */

static LCK_GRP_DECLARE(apple80211_lock_group, "hakios-apple80211");
static LCK_MTX_DECLARE(apple80211_lock, &apple80211_lock_group);
static unsigned result_next;                    /* which of what the last scan heard a SCAN_RESULT request gets next */
static uint32_t join_result;                    /* of the last join asked for: 0 while it runs, then Apple80211's number */

/* ---- channels ---------------------------------------------------------------------------------------- */

static unsigned
channel_number(unsigned frequency)
{
	return frequency == 2484 ? 14 : frequency < 4000 ? (frequency - 2407) / 5 : (frequency - 5000) / 5;
}

static unsigned
channel_frequency(const struct apple80211_channel *channel)
{
	bool low = channel->flags & CHANNEL_2GHZ ? true : channel->flags & CHANNEL_5GHZ ? false : channel->channel <= 14;

	if (channel->channel == 0 || channel->channel > 196 || (channel->flags & 0x2000)) {     /* (0x2000: 6 GHz) */
		return 0;
	}
	return low ? (channel->channel == 14 ? 2484 : 2407 + 5 * channel->channel) : 5000 + 5 * channel->channel;
}

static void
channel_fill(struct apple80211_channel *channel, unsigned frequency, unsigned flags)
{
	channel->version = 1;
	channel->channel = channel_number(frequency);
	channel->flags = CHANNEL_20MHZ | (frequency < 4000 ? CHANNEL_2GHZ : CHANNEL_5GHZ) | (flags & HAKIOS_STA_CHANNEL_PASSIVE ?
	    0 : CHANNEL_ACTIVE) | (flags & HAKIOS_STA_CHANNEL_RADAR ? CHANNEL_DFS : 0);
}

/* ---- what the caller is given back ------------------------------------------------------------------- */

/* At most as many bytes as it has room for. */
static int
give(const struct apple80211req *request, const void *data, size_t length)
{
	return request->req_data == USER_ADDR_NULL ? 0 : copyout(data, request->req_data, length < request->req_len ? length :
	       request->req_len);
}

/* An access point in the form a scan's result has; the caller has said how much room for elements there is. */
static int
give_network(const struct apple80211req *request, const struct hakios_sta_bss *bss)
{
	struct apple80211_scan_result *result = kalloc_data(sizeof(*result), Z_WAITOK | Z_ZERO);
	unsigned room = sizeof(result->elements);
	int error;

	if (result == NULL) {
		return ENOMEM;
	}
	if (request->req_len >= sizeof(*result) && copyin(request->req_data, result, offsetof(struct apple80211_scan_result,
	    elements)) == 0 && result->elements_length < room) {
		room = result->elements_length;
	}
	bzero(result, sizeof(*result));
	result->version = 1;
	channel_fill(&result->channel, bss->frequency, 0);
	result->rssi = bss->rssi;
	if (noise_now() != 0) {
		result->noise_known = 1;
		result->noise = (int16_t)noise_now();
		result->snr = (int16_t)hakios_lqm_snr(bss->rssi, noise_now());
	}
	result->beacon_interval = bss->beacon_interval;
	result->capability = bss->capability;
	memcpy(result->bssid, bss->bssid, sizeof(result->bssid));
	result->ssid_length = bss->ssid_length;
	memcpy(result->ssid, bss->ssid, bss->ssid_length);
	result->age_ms = bss->age_ms;
	result->elements_length = (uint16_t)(bss->elements_length <= room ? bss->elements_length : 0);
	memcpy(result->elements, bss->elements, result->elements_length);
	/* the rates it says it has (elements 1 and 50: units of 500 kbit/s, the top bit marks the ones everybody must have) */
	for (unsigned at = 0; at + 2 <= bss->elements_length && at + 2 + bss->elements[at + 1] <= bss->elements_length;
	    at += 2 + bss->elements[at + 1]) {
		for (unsigned i = 0; (bss->elements[at] == 1 || bss->elements[at] == 50) && i < bss->elements[at + 1]; i++) {
			unsigned rate = (bss->elements[at + 2 + i] & 0x7f) / 2;

			if (rate != 0 && rate <= 54 && result->rate_count < 15) {
				result->rates[result->rate_count++] = rate;
			}
		}
	}
	error = give(request, result, sizeof(*result));
	kfree_data(result, sizeof(*result));
	return error;
}

/* ---- get ---------------------------------------------------------------------------------------------- */


/*
 * RSSI_BOUNDS' answer (106), as 16.5's IO80211 reads it (seen with wifi_rssi_probe=1): word 0 a version, 1 RSSI_MIN,
 * 2 RSSI_MAX, 3 RSSI_THRESHOLD, in dBm. Auto-join leaves out networks heard below the threshold; -85 is about where a
 * link stops being usable.
 */
static void
rssi_bounds_fill(int32_t *answer, size_t words)
{
	static const int32_t bounds[] = { 1, -100, -10, -85 };

	for (size_t i = 0; i < words && i < sizeof(bounds) / sizeof(bounds[0]); i++) {
		answer[i] = bounds[i];
	}
}

static int
get(struct apple80211req *request)
{
	struct hakios_sta_state *state;
	int error = 0;

	switch (request->req_type) {
	case 43:
	case 44: {                              /* the driver's and the hardware's name: the text alone, in 256 bytes */
		static const char name[256] = "hakios: Linux Wi-Fi driver (brcmfmac or ath11k)";

		return give(request, name, sizeof(name));
	}
	case 12: {
		/*
		 * What the card can do, a bit each (apple80211_var.h: APPLE80211_CAP_*): the 13 bytes are the
		 * bits alone, from the first (the framework hands in a buffer that begins after the old
		 * header's version word). AES, AES-CCM, power management, short slot and preamble, WPA2, WME,
		 * short guard interval at 20 MHz. Read wrong, the framework sees no WPA2 and builds no join
		 * for a WPA2 network ("Unable to join").
		 */
		uint8_t bits[13] = { 0 };
		static const uint8_t has[] = { 2, 3, 6, 9, 10, 14, 17, 19 };

		for (unsigned i = 0; i < sizeof(has); i++) {
			bits[has[i] / 8] |= (uint8_t)(1u << (has[i] % 8));
		}
		return give(request, bits, sizeof(bits));
	}
	case 19: {                              /* the radio's power: one radio. Until the driver is up it counts as on: it */
		struct {                        /* is being brought up, and Darwin asks this once, early */
			uint32_t version, radios, state[4];
		} answer = { .version = 1, .radios = 1, .state = { !hakios_sta_present() || hakios_sta_powered() } };

		return give(request, &answer, sizeof(answer));
	}
	case 106: {                             /* RSSI_BOUNDS: what wifid's auto-join takes as the weakest network worth joining */
		/*
		 * wifid reads it once (Apple80211CopyValue: RSSI_MIN, RSSI_MAX, RSSI_THRESHOLD) and keeps zeros when it is refused:
		 * every network is then "below the minimum RSSI threshold" (all are negative), so auto-join finds the known
		 * network and never joins it -- only a join by hand did. wifi_rssi_probe=1 answers 1000, 1001, ... per 32-bit
		 * word instead, and says how much was asked for, to read off which word the framework takes for which.
		 */
		static uint32_t probe = 2;
		int32_t answer[16] = { 0 };
		size_t words = MIN(request->req_len / sizeof(int32_t), sizeof(answer) / sizeof(answer[0]));

		if (probe == 2) {
			probe = 0;
			PE_parse_boot_argn("wifi_rssi_probe", &probe, sizeof(probe));
		}
		if (probe) {
			for (size_t i = 0; i < words; i++) {
				answer[i] = 1000 + (int32_t)i;
			}
			printf("apple80211: RSSI_BOUNDS asked for %u bytes, value %d: answered with 1000, 1001, ...\n", request->req_len,
			    request->req_val);
		} else {
			rssi_bounds_fill(answer, words);
		}
		return give(request, answer, words * sizeof(int32_t));
	}
	case 15:                                /* the mode: a station (APPLE80211_M_STA) */
		request->req_val = 1;
		return 0;
	case 27:
	case 254: {                             /* the channels the radio may tune to */
		struct apple80211_channels *answer;
		struct hakios_sta_channel channels[96];
		unsigned count = hakios_sta_channels(channels, 96);

		if (count == 0 || (answer = kalloc_data(sizeof(*answer), Z_WAITOK | Z_ZERO)) == NULL) {
			return count == 0 ? ENXIO : ENOMEM;
		}
		answer->version = 1;
		answer->count = count;
		for (unsigned i = 0; i < count; i++) {
			channel_fill(&answer->channels[i], channels[i].frequency, channels[i].flags);
		}
		error = give(request, answer, sizeof(*answer));
		kfree_data(answer, sizeof(*answer));
		return error;
	}
	case 207: {                             /* ... and more of each */
		struct apple80211_channels_info *answer;
		struct hakios_sta_channel channels[96];
		unsigned count = hakios_sta_channels(channels, 96);

		if (count == 0 || (answer = kalloc_data(sizeof(*answer), Z_WAITOK | Z_ZERO)) == NULL) {
			return count == 0 ? ENXIO : ENOMEM;
		}
		answer->count = (uint16_t)count;
		for (unsigned i = 0; i < count; i++) {
			struct apple80211_channel channel;

			channel_fill(&channel, channels[i].frequency, channels[i].flags);
			answer->number[i] = (uint8_t)channel.channel;
			answer->dfs[i] = (channels[i].flags & HAKIOS_STA_CHANNEL_RADAR) != 0;
			answer->passive[i] = (channels[i].flags & HAKIOS_STA_CHANNEL_PASSIVE) != 0;
			answer->flags[i] = channel.flags;
		}
		error = give(request, answer, sizeof(*answer));
		kfree_data(answer, sizeof(*answer));
		return error;
	}
	case 21:                                /* how the last join went (0: not over yet) */
		lck_mtx_lock(&apple80211_lock);
		request->req_val = (int32_t)join_result;
		lck_mtx_unlock(&apple80211_lock);
		return 0;
	case 11: {                              /* what the last scan heard, one access point a request; EIO: that was all */
		struct hakios_sta_bss *bss = kalloc_data(sizeof(*bss), Z_WAITOK);
		unsigned index;
		bool there;

		if (bss == NULL) {
			return ENOMEM;
		}
		lck_mtx_lock(&apple80211_lock);
		index = result_next++;
		lck_mtx_unlock(&apple80211_lock);
		there = hakios_sta_heard(index, bss);
		error = there ? give_network(request, bss) : EIO;
		kfree_data(bss, sizeof(*bss));
		return error;
	}
	default:
		break;
	}

	/* the rest is about the network joined, and there is none unless the station says so */
	if ((state = kalloc_data(sizeof(*state), Z_WAITOK)) == NULL) {
		return ENOMEM;
	}
	hakios_sta_state(state);
	switch (request->req_type) {
	case 13:                                /* the state: APPLE80211_S_INIT 0, _SCAN 1, _AUTH 2, _ASSOC 3, _RUN 4 */
		request->req_val = state->phase == HAKIOS_STA_JOINED ? 4 : state->phase == HAKIOS_STA_JOINING ? 2 :
		    state->phase == HAKIOS_STA_SCANNING ? 1 : 0;
		break;
	case 1:                                 /* its name; the length goes back in the request */
		if (state->phase != HAKIOS_STA_JOINED) {
			error = ENXIO;
		} else if ((error = give(request, state->bss.ssid, state->bss.ssid_length)) == 0) {
			request->req_len = state->bss.ssid_length;
		}
		break;
	case 9:                                 /* its access point's address */
		error = state->phase != HAKIOS_STA_JOINED ? ENXIO : give(request, state->bss.bssid, 6);
		break;
	case 4: {                               /* its channel */
		struct {
			uint32_t version;
			struct apple80211_channel channel;
		} answer = { .version = 1 };

		if (state->phase != HAKIOS_STA_JOINED) {
			error = ENXIO;
		} else {
			channel_fill(&answer.channel, state->bss.frequency, 0);
			error = give(request, &answer, sizeof(answer));
		}
		break;
	}
	case 16: {                              /* how strongly it is heard: dBm, per radio and all together, twice over */
		struct {
			uint32_t version, radios, unit;
			int32_t each[4], all, each_ext[4], all_ext;
		} answer = { .version = 1, .radios = 1, .each = { state->bss.rssi }, .all = state->bss.rssi,
			     .each_ext = { state->bss.rssi }, .all_ext = state->bss.rssi };

		error = state->phase != HAKIOS_STA_JOINED ? ENXIO : give(request, &answer, sizeof(answer));
		break;
	}
	case 17: {                              /* the noise it is heard against, as measured: as RSSI (16), in dBm */
		int noise = noise_now();
		struct {
			uint32_t version, radios, unit;
			int32_t each[4], all, each_ext[4], all_ext;
		} answer = { .version = 1, .radios = 1, .each = { noise }, .all = noise, .each_ext = { noise }, .all_ext = noise };

		error = noise == 0 ? EOPNOTSUPP : state->phase != HAKIOS_STA_JOINED ? ENXIO : give(request, &answer, sizeof(answer));
		break;
	}
	case 103:                               /* all of it, as a scan's result */
		error = state->phase != HAKIOS_STA_JOINED ? ENXIO : give_network(request, &state->bss);
		break;
	case 2: {                               /* how it was joined: open system, then WPA2 with a passphrase -- or */
		struct {                        /* nothing more, for a network whose beacon has no RSN element (48) */
			uint32_t version, lower, upper, extended;
		} answer = { .version = 1, .lower = 1, .upper = 8 };
		bool secured = false;

		for (unsigned at = 0; at + 2 <= state->bss.elements_length; at += 2 + state->bss.elements[at + 1]) {
			secured |= state->bss.elements[at] == 48;
		}
		if (!secured && state->bss.elements_length != 0) {
			answer.upper = 0;
		}

		error = state->phase != HAKIOS_STA_JOINED ? ENXIO : give(request, &answer, sizeof(answer));
		break;
	}
	default:
		error = EOPNOTSUPP;
		break;
	}
	kfree_data(state, sizeof(*state));
	return error;
}

/* ---- set ---------------------------------------------------------------------------------------------- */

static int
set_scan(const struct apple80211req *request, char *said, size_t said_size)
{
	struct apple80211_scan_request *asked;
	struct hakios_sta_scan *what;
	unsigned unknown = 0;
	int error;

	if (request->req_len A80211_SCAN_LEN_BAD sizeof(*asked)) {
		return EINVAL;
	}
	if (!hakios_sta_present()) {
		return EBUSY;                   /* (the radio is still being brought up: the framework tries again) */
	}
	asked = kalloc_data(sizeof(*asked), Z_WAITOK);
	what = kalloc_data(sizeof(*what), Z_WAITOK | Z_ZERO);
	if (asked == NULL || what == NULL || (error = copyin(request->req_data, asked, sizeof(*asked))) != 0) {
		error = asked == NULL || what == NULL ? ENOMEM : error;
		goto out;
	}
	if (asked->ssid_length <= sizeof(what->ssid)) {
		what->ssid_length = (uint8_t)asked->ssid_length;
		memcpy(what->ssid, asked->ssid, asked->ssid_length);
	}
	what->passive = asked->scan_type == 2;
	what->dwell_ms = asked->dwell_ms;
	/* (more channels than there is room to name: every channel) */
	for (unsigned i = 0; i < asked->channel_count && i < 400 && asked->channel_count <= 64; i++) {
		unsigned frequency = channel_frequency(&asked->channels[i]);

		if (frequency != 0) {
			what->frequencies[what->frequency_count++] = (uint16_t)frequency;
		} else {
			unknown++;
		}
	}
	snprintf(said, said_size, " (a scan: type %u, %u channels of which %u are not the radio's, %u ms on each, a name of %u bytes, "
	    "%u more names, flags %#llx)", asked->scan_type, asked->channel_count, unknown, asked->dwell_ms, asked->ssid_length,
	    asked->name_count, asked->flags);
	if (asked->channel_count != 0 && asked->channel_count <= 64 && what->frequency_count == 0) {
		error = EINVAL;                 /* (nothing of what is asked for is a channel of this radio's) */
	} else {
		lck_mtx_lock(&apple80211_lock);
		result_next = 0;
		lck_mtx_unlock(&apple80211_lock);
		error = hakios_sta_ask_scan(what);
	}
out:
	if (asked != NULL) {
		kfree_data(asked, sizeof(*asked));
	}
	if (what != NULL) {
		kfree_data(what, sizeof(*what));
	}
	return error;
}

static int
set_join(const struct apple80211req *request, char *said, size_t said_size)
{
	struct apple80211_assoc *asked;
	struct hakios_sta_join *what;
	int error;

	if (request->req_len < offsetof(struct apple80211_assoc, rest)) {
		return EINVAL;
	}
	asked = kalloc_data(sizeof(*asked), Z_WAITOK | Z_ZERO);
	what = kalloc_data(sizeof(*what), Z_WAITOK | Z_ZERO);
	if (asked == NULL || what == NULL || (error = copyin(request->req_data, asked, offsetof(struct apple80211_assoc, rest))) != 0) {
		error = asked == NULL || what == NULL ? ENOMEM : error;
		goto out;
	}
	/* (lengths and kinds only: the name, the access point and the key stay out of the log) */
	snprintf(said, said_size, " (a join: a name of %u bytes, %s access point, authentication %#x/%#x, a key of %u bytes of kind %u)",
	    asked->ssid_length, asked->bssid[0] | asked->bssid[1] | asked->bssid[2] | asked->bssid[3] | asked->bssid[4] |
	    asked->bssid[5] ? "a given" : "any", asked->auth_lower, asked->auth_upper, asked->key_length, asked->key_cipher);
	if (asked->ssid_length == 0 || asked->ssid_length > sizeof(what->ssid)) {
		error = EINVAL;
		goto out;
	}
	what->ssid_length = (uint8_t)asked->ssid_length;
	memcpy(what->ssid, asked->ssid, asked->ssid_length);
	memcpy(what->bssid, asked->bssid, sizeof(what->bssid));
	if (asked->key_length == 0) {
		what->security = HAKIOS_STA_OPEN;
	} else if (asked->key_cipher == CIPHER_PASSPHRASE && asked->key_length >= 8 && asked->key_length <= 63) {
		what->security = HAKIOS_STA_WPA2_PSK;
		what->passphrase_length = (uint8_t)asked->key_length;
		memcpy(what->passphrase, asked->key, asked->key_length);
	} else if (asked->key_cipher == CIPHER_PMK && asked->key_length == sizeof(what->pmk)) {
		what->security = HAKIOS_STA_WPA2_PSK;
		memcpy(what->pmk, asked->key, sizeof(what->pmk));
	} else {
		error = EINVAL;
		goto out;
	}
	lck_mtx_lock(&apple80211_lock);
	join_result = 0;
	lck_mtx_unlock(&apple80211_lock);
	error = hakios_sta_ask_join(what);
out:
	if (asked != NULL) {
		memset_s(asked, sizeof(*asked), 0, sizeof(*asked));
		kfree_data(asked, sizeof(*asked));
	}
	if (what != NULL) {
		memset_s(what, sizeof(*what), 0, sizeof(*what));
		kfree_data(what, sizeof(*what));
	}
	return error;
}

static int
set(const struct apple80211req *request, char *said, size_t said_size)
{
	switch (request->req_type) {
	case 20:
		return set_join(request, said, said_size);
	case 22:                                /* leave the network */
		return hakios_sta_ask_leave();
	case 19: {                              /* the radio's power */
		struct {
			uint32_t version, radios, state[4];
		} asked;
		int error;

		if (request->req_len < sizeof(asked) || (error = copyin(request->req_data, &asked, sizeof(asked))) != 0) {
			return request->req_len < sizeof(asked) ? EINVAL : error;
		}
		snprintf(said, said_size, " (power: %s)", asked.state[0] ? "on" : "off");
		return hakios_sta_ask_power(asked.state[0] != 0);
	}
	case 10:
		return set_scan(request, said, said_size);
	default:
		return EOPNOTSUPP;
	}
}

/* ---- events -------------------------------------------------------------------------------------------- */

/* Of the events posted in this run, how many kev_post_msg() took and how many it refused, and the last refusal. */
static unsigned posted, refused;
static int refused_error;

static void
post(uint32_t code, const void *data, uint32_t length)
{
	static unsigned said;
	struct kev_msg message = { .vendor_code = KEV_VENDOR_APPLE, .kev_class = KEV_IEEE80211_CLASS, .kev_subclass = 1,
		                   .event_code = code };
	char name[16];
	int error;

	memcpy(name, interface_name, sizeof(name));
	message.dv[0].data_length = sizeof(name);
	message.dv[0].data_ptr = name;
	if (length != 0) {
		message.dv[1].data_length = length;
		message.dv[1].data_ptr = __DECONST(void *, data);
	}
	error = kev_post_msg(&message);
	if (error == 0) {
		os_atomic_inc(&posted, relaxed);
		return;
	}
	/* (EMSGSIZE: a kernel whose kev_post_msg() takes nothing over one mbuf, under 512 bytes; the RSSI event is 632) */
	os_atomic_inc(&refused, relaxed);
	refused_error = error;
	if (said < 20 || said % 200 == 0) {
		printf("apple80211: event %u (%u bytes as the kernel counts it) NOT POSTED: error %d%s\n", code,
		    hakios_lqm_kev_size(length), error, error == EMSGSIZE ? " (too big for the kernel's events)" : "");
	}
	said++;
}

/* What the station side says has happened (drivers/wifi/hakios.sta.c calls this, on its thread or the station's). */
void
hakios_apple80211_event(enum hakios_sta_event event, int status)
{
	static unsigned said;

	if (said < 200) {
		said++;
		printf("apple80211: the station says: %s, %d\n", event == HAKIOS_STA_POWER ? "power" : event == HAKIOS_STA_SCAN_DONE ?
		    "a scan is over" : event == HAKIOS_STA_JOIN_DONE ? "a join is over" : "the link", status);
	}
	switch (event) {
	case HAKIOS_STA_POWER:
		post(EVENT_POWER_CHANGED, NULL, 0);
		break;
	case HAKIOS_STA_SCAN_DONE:
		lck_mtx_lock(&apple80211_lock);
		result_next = 0;
		lck_mtx_unlock(&apple80211_lock);
		post(EVENT_SCAN_DONE, NULL, 0);
		break;
	case HAKIOS_STA_JOIN_DONE: {
		uint32_t result = status == 0 ? 1 : status == EAUTH ? 21 : status == ETIMEDOUT ? 9 : 2;

		lck_mtx_lock(&apple80211_lock);
		join_result = result;
		lck_mtx_unlock(&apple80211_lock);
#ifdef HAKIOS_APPLE80211_27
		struct apple80211_assoc_done done;

		hakios_assoc_done_event(&done, result);
		post(EVENT_ASSOC_DONE, &done, sizeof(done));
#else
		post(EVENT_ASSOC_DONE, NULL, 0);
#endif
		break;
	}
	case HAKIOS_STA_LINK: {
		struct apple80211_link_changed link;
		struct hakios_sta_state *state = kalloc_data(sizeof(*state), Z_WAITOK | Z_ZERO);
		int rssi = 0;

		if (state != NULL) {
			hakios_sta_state(state);
			rssi = state->bss.rssi;
			kfree_data(state, sizeof(*state));
		}
		if (status != 1) {
			os_atomic_store(&measured_noise, 0, relaxed);   /* (measured again on the next network) */
		}
		hakios_lqm_link_event(&link, status, rssi, noise_now());
		post(EVENT_SSID_CHANGED, NULL, 0);
		post(EVENT_BSSID_CHANGED, NULL, 0);
		post(EVENT_LINK_CHANGED, &link, sizeof(link));
		break;
	}
	}
}

/* How the network joined is heard now (drivers/wifi/hakios.sta.c, on its thread): what wifid scales the status bar's bars from. */
void
hakios_apple80211_quality(const struct hakios_sta_quality *quality)
{
	static unsigned said, bars_said;
	static struct apple80211_rssi_changed event;    /* (one thread calls this) */
	int noise = 0;

#ifdef HAKIOS_STA_QUALITY_NOISE
	noise = hakios_lqm_noise_known(quality->noise) ? quality->noise : 0;
#endif
	os_atomic_store(&measured_noise, noise, relaxed);
	/*
	 * As IO80211 of 27.2 reads it (__dispatchlqmChangedEvent): RSSI, the per-core RSSI (one core: the second 0x80, none),
	 * SNR and noise when the radio measured the noise, each with its flag; nothing else set. 27.2 has the CCA and the
	 * frame counts where 16.5 had its counters and rates (from 0x12; the frame counts from 0x64): the rates only in
	 * 16.5's layout (wifi_noise=0).
	 */
	hakios_lqm_rssi_event(&event, noise_told(), quality->rssi, noise_now(), quality->tx_rate, quality->rx_rate);

	/* (the first few, then now and then, and whenever the bars iOS 27 shows for it change) */
	if (said < 40 || said % 60 == 0 || hakios_lqm_bars_expected(quality->rssi) != bars_said) {
		bars_said = hakios_lqm_bars_expected(quality->rssi);
		printf("apple80211: the link as the radio hears it: %d dBm, noise %d dBm%s, %u Mbit/s out, %u in; iOS 27 should show %u "
		    "bars for it (events posted %u, refused %u)\n", quality->rssi, noise, noise == 0 ? " (not measured)" : "",
		    quality->tx_rate, quality->rx_rate, hakios_lqm_bars_expected(quality->rssi), os_atomic_load(&posted, relaxed),
		    os_atomic_load(&refused, relaxed));
	}
	said++;
	post(EVENT_RSSI_CHANGED, &event, sizeof(event));
}

/* ---- the requests as they arrive --------------------------------------------------------------------- */

/*
 * How often each kind of request came and how it fared: said when the run ends, because the
 * lines said along the way can be lost with the middle of a long log.
 */
static struct {
	int32_t type;
	bool set;
	unsigned times, answered;
	int last_error;
} kinds[96];
static unsigned kind_count;

static void
note(const struct apple80211req *request, bool is_set, int error)
{
	unsigned i;

	lck_mtx_lock(&apple80211_lock);
	for (i = 0; i < kind_count && !(kinds[i].type == request->req_type && kinds[i].set == is_set); i++) {
	}
	if (i < sizeof(kinds) / sizeof(kinds[0])) {
		if (i == kind_count) {
			kinds[kind_count++] = (typeof(kinds[0])) { .type = request->req_type, .set = is_set };
		}
		kinds[i].times++;
		kinds[i].answered += error == 0;
		kinds[i].last_error = error != 0 ? error : kinds[i].last_error;
	}
	lck_mtx_unlock(&apple80211_lock);
}

void
hakios_apple80211_summary(void)
{
	static bool said;

	if (said) {
		return;
	}
	said = true;
	printf("apple80211: in this run: events posted %u, refused %u (the last refusal: %d)\n", posted, refused, refused_error);
	for (unsigned i = 0; i < kind_count; i++) {
		printf("apple80211: in this run: %s %d (%s) %u times, answered %u times%s", kinds[i].set ? "set" : "get", kinds[i].type,
		    hakios_lqm_type_name(kinds[i].type), kinds[i].times, kinds[i].answered, kinds[i].last_error == 0 ? "\n" : "");
		if (kinds[i].last_error != 0) {
			printf("; the last refusal: %d%s\n", kinds[i].last_error, kinds[i].last_error == EOPNOTSUPP ? " (not built)" : "");
		}
	}
}

/*
 * wifi_relink=S: a wifid that started after the join is told the network is up, S s after its first request (0: off).
 * The kernel joins the standing network as soon as the radio is up, and wifid starts later (phone 1, 10 Dec: the link
 * at 00:26:11, wifid's first request at 00:26:40), so the link event of that join reaches no one: wifid's link-up
 * handling (the current network, the first RSSI) never runs -- the suspected cause of Settings' Wi-Fi row without the
 * network's name. S s after the first request of a new wifid (pid), still joined, the join's events are posted again.
 */
static void
relink(thread_call_param_t pid, __unused thread_call_param_t unused)
{
	struct hakios_sta_state *state = kalloc_data(sizeof(*state), Z_WAITOK | Z_ZERO);
	bool joined = false;

	if (state != NULL) {
		hakios_sta_state(state);
		joined = state->phase == HAKIOS_STA_JOINED;
		kfree_data(state, sizeof(*state));
	}
	printf("apple80211: wifi_relink: wifid (pid %d) %s\n", (int)(intptr_t)pid, joined ? "is told the network joined before "
	    "it listened: the link event again" : "has nothing to be told: no network joined");
	if (joined) {
		hakios_apple80211_event(HAKIOS_STA_LINK, 1);
	}
}

static void
relink_maybe(const char *who)
{
	static uint32_t after_s = UINT32_MAX;
	static thread_call_t call;
	static pid_t told;
	pid_t pid = proc_selfpid();
	uint64_t deadline;

	if (after_s == UINT32_MAX && !PE_parse_boot_argn("wifi_relink", &after_s, sizeof(after_s))) {
		after_s = 0;
	}
	if (after_s == 0 || strcmp(who, "wifid") != 0 || pid == told) {
		return;
	}
	lck_mtx_lock(&apple80211_lock);
	if (pid != told && (call != NULL || (call = thread_call_allocate(relink, NULL)) != NULL)) {
		told = pid;
		clock_interval_to_deadline(after_s, NSEC_PER_SEC, &deadline);
		thread_call_enter1_delayed(call, (thread_call_param_t)(intptr_t)pid, deadline);
	}
	lck_mtx_unlock(&apple80211_lock);
}

static const char *const set_programs[] = { "/usr/sbin/wifid", "/usr/libexec/configd", NULL };

/* An Apple80211 request for the radio's interface, from the process that is running now. */
errno_t
hakios_apple80211_ioctl(u_long command, void *data)
{
	static unsigned said;
	struct apple80211req *request = data;
	char who[32] = "?", what[200] = "";
	bool is_set = command == SIOCSA80211;
	int error;

	if (command != SIOCSA80211 && command != SIOCGA80211) {
		return EOPNOTSUPP;
	}
	/*
	 * hakios_dev_strict=1 (drivers/core/hakios.dev_strict.h): the radio is turned off, made to scan or joined to a network
	 * only by root and by wifid and configd. The stack hands this ioctl down from any process's socket without asking
	 * who it is (ifioctl()'s default case), where IO80211 asks for an entitlement.
	 */
	if (is_set && hakios_dev_open_check("an Apple80211 set request", set_programs) != 0) {
		return EPERM;
	}
	proc_selfname(who, sizeof(who));
	relink_maybe(who);
	error = is_set ? set(request, what, sizeof(what)) : get(request);
	note(request, is_set, error);
	/* (a request that is repeated for ever is said a few hundred times) */
	if (said < 800) {
		said++;
		printf("apple80211: %s %s %d (%s), value %d, %u bytes%s: %s", who, is_set ? "sets" : "gets", request->req_type,
		    hakios_lqm_type_name(request->req_type), request->req_val, request->req_len, what, error == 0 ? "answered\n" : error ==
		    EOPNOTSUPP ? "REFUSED\n" : "");
		if (error != 0 && error != EOPNOTSUPP) {
			printf("error %d\n", error);
		}
	}
	return error;
}
