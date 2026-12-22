/*
 * Included after lx_prelude.h, before every file of brcmfmac as it is built for the BCM4383 (tools/mk-brcmfmac.sh bcm4383):
 * the few names of Linux's headers that Asahi's patches use and LinuxKPI's (FreeBSD 15.1) lack. The bits of the 802.11 standard's
 * fields are the standard's; the scan's flags are only passed between the station above (lx_cfg.c, which sets none of these) and
 * brcmfmac, so they need only be bits nothing else has.
 */
#ifndef _LX_BCM4383_H_
#define _LX_BCM4383_H_

/* the phone's own address is in no line of the log, not even its first half (lx_cfg.c) */
#define LX_ADDRESS_NEVER_SAID

#include <linux/nl80211.h>
#include <net/cfg80211.h>

#define NL80211_SCAN_FLAG_LOW_PRIORITY		BIT(16)
#define NL80211_SCAN_FLAG_LOW_SPAN		BIT(17)
#define NL80211_SCAN_FLAG_LOW_POWER		BIT(18)
#define NL80211_SCAN_FLAG_HIGH_ACCURACY		BIT(19)

/* what the wiphy says it can do: nobody asks here. The last three bits of the array's word */
#define NL80211_EXT_FEATURE_LOW_SPAN_SCAN	((enum nl80211_ext_feature)61)
#define NL80211_EXT_FEATURE_LOW_POWER_SCAN	((enum nl80211_ext_feature)62)
#define NL80211_EXT_FEATURE_HIGH_ACCURACY_SCAN	((enum nl80211_ext_feature)63)
_Static_assert(NUM_NL80211_EXT_FEATURES > 0 && NUM_NL80211_EXT_FEATURES <= 61, "the bits above are in use");

/* VHT capabilities: where the number of streams received with STBC is (IEEE80211_VHT_CAP_RXSTBC_MASK's lowest bit) */
#define IEEE80211_VHT_CAP_RXSTBC_SHIFT		8
/* HE MAC capabilities, byte 1: the padding a trigger frame needs, bits 2 and 3 */
#ifndef IEEE80211_HE_MAC_CAP1_TF_MAC_PAD_DUR_8US
#define IEEE80211_HE_MAC_CAP1_TF_MAC_PAD_DUR_8US	0x04
#endif

/* a copy whose bounds the compiler is told not to check: the reason is a comment */
#define unsafe_memcpy(to, from, length, why)	memcpy(to, from, length)

#endif
