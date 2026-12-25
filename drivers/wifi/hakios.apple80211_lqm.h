/* SPDX-License-Identifier: MIT-0 */
/*
 * The link's quality as the kernel tells it to wifid: Apple80211's link event (4) and RSSI event (39), filled from what
 * the radio's firmware measured and nothing else; and the outcome of a join (event 9). Plain C over integers, no kernel:
 * bsd/dev/hakios.apple80211.c (drivers/wifi/hakios.apple80211.c) includes it, tools/apple80211_lqm_test.c checks it on a host
 * (tools/apple80211-lqm-test.sh).
 *
 * What iOS 27 (24B156) does with these, read from its IO80211.framework, wifid and SpringBoard (behaviour only):
 * - IO80211's event reader takes kernel events of class 6, subclass 1 from a PF_SYSTEM socket (a 4 KB buffer); the RSSI
 *   event's payload (after the interface's name) has to be at least 0x250 bytes or it is dropped. It reads RSSI (at 4,
 *   flag at 0), the per-core RSSI (9 and 10, flag at 8, 0x80: no such core), SNR (at 0xc, flag at 0xb), noise (at 0x10,
 *   flag at 0xe) and CCA (at 0x13, flag at 0x12), each only when its flag is set, and gives wifid a dictionary of them.
 * - wifid keeps the raw RSSI and a "scaled RSSI" between 0 and 1 that is a function of the raw RSSI alone (noise, SNR
 *   and CCA do not enter it). It is set from the link event when a network comes up, and from every RSSI event after.
 * - SpringBoard's status bar shows ceil(3 x scaled RSSI) bars, at least 1 while associated. Worked out from wifid's
 *   scaling, that is: 3 bars at -69 dBm and above, 2 from -84 to -70 dBm, 1 at -85 dBm and below. Nothing else moves
 *   the bars; Settings' Wi-Fi list uses the same scaled RSSI.
 * - The kernel event is 24 bytes of header, the interface's name (16) and the payload: the RSSI event is 632 bytes.
 *   XNU's kev_post_msg() refused any event over one mbuf's data (MLEN, under MSIZE: 512 bytes in the fork's build)
 *   with EMSGSIZE, so until the fork posts larger ones in a cluster (Scion-Project/xnu, kern_event.c) the RSSI event
 *   never left the kernel, and the bars stayed at what the link event said when the network came up (the last
 *   scan's RSSI before the join).
 *
 * And the request types' names, for the log.
 *
 * Nothing here is made up: a noise floor the firmware did not give (brcmfmac's PHY_NOISE, 0 when it was not read) is
 * not told, and neither is the SNR that would come from it.
 */
#ifndef HAKIOS_APPLE80211_LQM_H
#define HAKIOS_APPLE80211_LQM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* the link event's data (at least 32 bytes, or the framework drops the event) */
struct apple80211_link_changed {
	uint8_t down, unused_0[3];
	int32_t rssi;
	uint16_t snr, noise;
	uint8_t unused_1[4];
	uint8_t involuntary, unused_2[3];
	uint32_t reason, subreason;
	uint8_t unused_3[4];
};

/*
 * The RSSI event's data (event 39), at least 0x250 bytes. The fields up to 0x14 are where 16.5 and 27 agree; from 0x14
 * 16.5 had its counters and rates (the layout given with wifi_noise=0), 27 its CCA and frame counts.
 */
struct apple80211_rssi_changed {
	uint8_t has_rssi, unused_0[3];
	int32_t rssi;
	uint8_t has_per_core, per_core[2];
	uint8_t has_snr;
	int16_t snr;
	uint8_t has_noise, unused_1;
	int16_t noise;
	uint8_t has_cca, cca;
	uint32_t tx_fail, tx_retrans, tx_frames, rx_retries, rx_frames, rx_beacons, beacons_due;
	uint8_t has_beacons, has_firmware_counts, unused_2[2];
	uint32_t firmware_tx_fail, firmware_tx_retrans, firmware_tx_frames;
	uint32_t tx_rate, tx_fallback_rate, rx_rate;    /* Mbit/s (16.5's layout only) */
	uint8_t rest[0x250 - 0x4c];             /* iOS 27's LQM fields after these (0x250 bytes in all) */
};

_Static_assert(sizeof(struct apple80211_rssi_changed) == 0x250 && offsetof(struct apple80211_rssi_changed, has_snr) == 0xb &&
    offsetof(struct apple80211_rssi_changed, snr) == 0xc && offsetof(struct apple80211_rssi_changed, has_noise) == 0xe &&
    offsetof(struct apple80211_rssi_changed, noise) == 0x10 && offsetof(struct apple80211_rssi_changed, has_cca) == 0x12 &&
    offsetof(struct apple80211_rssi_changed, tx_fail) == 0x14 && offsetof(struct apple80211_rssi_changed, has_beacons) == 0x30 &&
    offsetof(struct apple80211_rssi_changed, tx_rate) == 0x40, "the RSSI event as iOS 27 reads it, 0x250 bytes at least");
_Static_assert(sizeof(struct apple80211_link_changed) == 32 && offsetof(struct apple80211_link_changed, snr) == 8 &&
    offsetof(struct apple80211_link_changed, involuntary) == 0x10 && offsetof(struct apple80211_link_changed, reason) == 0x14,
    "the link event as Darwin userland reads it");

/*
 * The outcome of a join, the data of iOS 27's event 9 (ASSOC_DONE). IO80211.framework (27.2) reads it without a look at the
 * event's length: with nothing in the event it reads the 0xaa its own buffer is filled with, and wifid takes the join for
 * failed, does not keep the network among the known ones and never joins it by itself. Found and tested by danstronics on
 * a Galaxy S9+ (docs/star2lte-absorb.md). 16.5 reads nothing here: its event stays empty.
 */
struct apple80211_assoc_done {
	uint8_t steps[10][52];                  /* how each step of the join went: zero, nothing told */
	uint32_t flags, unused;
	uint32_t extended_status;
	uint32_t status;                        /* as ASSOCIATE_RESULT's: 1 joined, 2, 9, 21 why not */
	uint32_t status_here;                   /* 1: the two above are the answer; 0: it asks with ASSOCIATE_RESULT */
};

_Static_assert(sizeof(struct apple80211_assoc_done) == 0x21c && offsetof(struct apple80211_assoc_done, extended_status) == 0x210 &&
    offsetof(struct apple80211_assoc_done, status) == 0x214 && offsetof(struct apple80211_assoc_done, status_here) == 0x218,
    "the outcome of a join as iOS 27 reads it");

static inline void
hakios_assoc_done_event(struct apple80211_assoc_done *done, uint32_t result)
{
	memset(done, 0, sizeof(*done));
	done->status = result;
	done->status_here = 1;
}

/* A kernel event's size as kev_post_msg() counts it: its header, the interface's name, the payload. */
#define HAKIOS_LQM_KEV_HEADER   24u
#define HAKIOS_LQM_KEV_NAME     16u
#define HAKIOS_LQM_KEV_MBUF     512u    /* MSIZE of the fork's build: more than kev_post_msg() took before clusters */
#define HAKIOS_LQM_KEV_CLUSTER  2048u   /* MCLBYTES: what it takes with them */

static inline uint32_t
hakios_lqm_kev_size(uint32_t payload)
{
	return HAKIOS_LQM_KEV_HEADER + HAKIOS_LQM_KEV_NAME + payload;
}

/* An RSSI the firmware can mean: dBm, below 0 (brcmfmac's get_station() gives 0 or more for "no signal known"). */
static inline bool
hakios_lqm_rssi_known(int rssi)
{
	return rssi < 0 && rssi >= -127;
}

/*
 * A noise floor the firmware measured: dBm. brcmfmac's PHY_NOISE answers 0 when the radio has not measured one; a
 * phone's floor is near -90 dBm, and anything outside -120 .. -40 dBm is taken as not measured.
 */
static inline bool
hakios_lqm_noise_known(int noise)
{
	return noise >= -120 && noise <= -40;
}

/* dB above the noise floor (0 when the signal is at or under it); only with a known noise. */
static inline int
hakios_lqm_snr(int rssi, int noise)
{
	return rssi > noise ? rssi - noise : 0;
}

/* The bars iOS 27's status bar shows for an RSSI while a network is associated (see above; for the log and tests). */
static inline unsigned
hakios_lqm_bars_expected(int rssi)
{
	return rssi >= -69 ? 3u : rssi >= -84 ? 2u : 1u;
}

/*
 * The RSSI event for an RSSI and a noise floor (0: none measured). layout_27: as iOS 27 reads it (RSSI, one core's RSSI,
 * SNR and noise when known, nothing else); otherwise as 16.5 read it (with the rates, Mbit/s).
 */
static inline void
hakios_lqm_rssi_event(struct apple80211_rssi_changed *event, bool layout_27, int rssi, int noise, unsigned tx_rate,
    unsigned rx_rate)
{
	memset(event, 0, sizeof(*event));
	event->has_rssi = 1;
	event->rssi = rssi;
	if (hakios_lqm_noise_known(noise)) {
		event->has_snr = 1;
		event->snr = (int16_t)hakios_lqm_snr(rssi, noise);
		event->has_noise = 1;
		event->noise = (int16_t)noise;
	}
	if (layout_27) {
		event->has_per_core = 1;
		event->per_core[0] = (uint8_t)(int8_t)rssi;
		event->per_core[1] = 0x80;      /* no second core */
	} else {
		event->tx_rate = tx_rate;
		event->tx_fallback_rate = tx_rate;
		event->rx_rate = rx_rate;
	}
}

/*
 * The link event for the station's status (1: a network is joined, 0: left when asked, an errno: lost), the RSSI
 * then, and the noise floor (0: none measured).
 */
static inline void
hakios_lqm_link_event(struct apple80211_link_changed *link, int status, int rssi, int noise)
{
	memset(link, 0, sizeof(*link));
	link->down = status != 1;
	link->involuntary = status != 1 && status != 0;
	link->reason = status != 1 && status != 0 ? 4u : 0u;    /* (4: gone, not asked) */
	if (status == 1) {
		link->rssi = rssi;
		if (hakios_lqm_noise_known(noise)) {
			link->noise = (uint16_t)(int16_t)noise;
			link->snr = (uint16_t)hakios_lqm_snr(rssi, noise);
		}
	}
}

/* Apple80211's request types by name, as far as they have come by (for the log: hakios.apple80211.c says each request) */
static inline const char *
hakios_lqm_type_name(int32_t type)
{
	static const struct {
		int32_t type;
		const char *name;
	} names[] = {
		{ 1, "SSID" }, { 2, "AUTH_TYPE" }, { 3, "CIPHER_KEY" }, { 4, "CHANNEL" }, { 5, "POWERSAVE" }, { 6, "PROTMODE" },
		{ 7, "TXPOWER" }, { 8, "RATE" }, { 9, "BSSID" }, { 10, "SCAN_REQ" }, { 11, "SCAN_RESULT" }, { 12, "CARD_CAPABILITIES" },
		{ 13, "STATE" }, { 14, "PHY_MODE" }, { 15, "OP_MODE" }, { 16, "RSSI" }, { 17, "NOISE" }, { 18, "INT_MIT" }, { 19, "POWER" },
		{ 20, "ASSOCIATE" }, { 21, "ASSOCIATE_RESULT" }, { 22, "DISASSOCIATE" }, { 23, "STATUS_DEV_NAME" }, { 24, "IBSS_MODE" },
		{ 25, "HOST_AP_MODE" }, { 26, "AP_MODE" }, { 27, "SUPPORTED_CHANNELS" }, { 28, "LOCALE" }, { 29, "DEAUTH" },
		{ 30, "COUNTERMEASURES" }, { 32, "RATE_SET" }, { 42, "STATION_LIST" }, { 43, "DRIVER_VERSION" },
		{ 44, "HARDWARE_VERSION" }, { 46, "RSN_IE" }, { 47, "BACKGROUND_SCAN" }, { 48, "AP_IE_LIST" }, { 49, "STATS" },
		{ 50, "ASSOCIATION_STATUS" }, { 51, "COUNTRY_CODE" }, { 54, "RADIO_INFO" }, { 57, "MCS" }, { 66, "MCS_INDEX_SET" },
		{ 79, "STA_STATS" }, { 80, "ROAM_THRESH" }, { 85, "IE" }, { 86, "SCAN_REQ_MULTIPLE" }, { 87, "BTCOEX_MODE" },
		{ 90, "SCANCACHE_CLEAR" }, { 94, "VIRTUAL_IF_CREATE" }, { 95, "VIRTUAL_IF_DELETE" }, { 103, "CURRENT_NETWORK" },
		{ 106, "RSSI_BOUNDS" }, { 107, "ROAM" }, { 207, "CHANNELS_INFO" }, { 254, "HW_SUPPORTED_CHANNELS" },
	};

	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (names[i].type == type) {
			return names[i].name;
		}
	}
	return "?";
}

#endif
