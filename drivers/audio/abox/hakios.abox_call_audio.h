/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.abox_call_audio.h: a call's voice through ABOX: the route, the two "call" DMAs calliope is told of, the volume, the
 * microphone and the loudspeaker. Included by hakios.exynos_abox.c after hakios.abox_fw.h, not built alone. The modem's driver
 * asks for it through hakios.abox_call.h. Seen on an SM-G960F, 25 December 2026: both sides hear each other.
 */
/*
 * A call's voice, as Android makes it. The audio HAL (mixer_paths.xml "incall_nb-handset" and "-mic") routes
 * SIFS0 -> UAIF1 (the amplifiers; "One Stop Mode" Receiver), UAIF0 (the codec's AIF1: the microphones) -> NSRC1 ->
 * SIFM1 -> WDMA2, and opens its "baseband" PCMs (pcmdai baseband_link 4, baseband_capture_link 10): RDMA4 and WDMA2, the
 * DT's type = "call" DMAs. Those PCMs carry no data from the AP; abox_rdma.c/abox_wdma.c only tell calliope (IPC_PCMPLAYBACK
 * 2 / IPC_PCMCAPTURE 3, channel 4 / 2: PCM_PLTDAI_OPEN 11, PCM_SET_BUFFER 20 at IOVA_RDMA_BUFFER(4) / IOVA_WDMA_BUFFER(2),
 * PCM_PLTDAI_HW_PARAMS 14, _PREPARE 16, _TRIGGER 17 with 1), and VSS then moves the modem's voice through them. For a
 * call they also raise ABOX's CPU gear to its highest (pm_qos_aud 1180000 kHz: ACPM's AUD DVFS here), and the mixer's
 * rate and format are calliope's from abox_restore_data() (IPC_ABOX_CONFIG 0xA: SET_MIXER_SAMPLE_RATE 1, _FORMAT 0x10).
 */
#define FW_CALL_PERIOD          1920u           /* 480 frames of 2 x 16 bits: 10 ms at 48 kHz */
#define FW_CALL_PERIODS         4u
#define FW_SPUS_CHAIN4_MASK     (0xFu << 16)    /* SPUS_CTRL0 chain 4: ASRC [16], OUT [18:17], IN [19] */
#define FW_SPUS_CHAIN4_SIFS0    ((1u << 16) | (1u << 17))       /* ASRC on, out to SIFS0 (mixer_paths: SPUS ASRC4 On, OUT4 SIFS0) */
#define FW_NSRC1_MASK           (0xFu << 4)     /* ROUTE_CTRL1 NSRC1 [7:4] */
#define FW_NSRC1_UAIF0          (8u << 4)
#define FW_SPUM_SIFM1_MASK      ((1u << 8) | (1u << 11))        /* SPUM_CTRL0 NSRC1's ASRC [8], OUT [11] (0: WDMA) */
#define FW_SPUM_SIFM1_ASRC      (1u << 8)       /* mixer_paths.xml's defaults: "ABOX SPUM ASRC2" On (NSRC1's; ASRC0 is RSRC0's) */
#define FW_SBANK_SPUS_RDMA4     (ABOX_SPUS_SBANK_RDMA(4))
#define FW_SBANK_SPUM_NSRC1     (ABOX_SPUM_SBANK_NSRC0 + 4u)
static uint32_t fw_was_route0, fw_was_route1, fw_was_spus0, fw_was_spum0, fw_was_route2, fw_was_spum1;
#define FW_ROUTE_CTRL2          0x0048u         /* RSRC0 [3:0]: 1 SIFS0 (the echo canceller's reference, "route-sifs0-to-rsrc0") */
#define FW_SPUM_CTRL1           0x0304u         /* RECP_SRC_VALID [1:0]: bit 0 PIFS0 ("route-rsrc0-to-wdma0": RECP PIFS0 1) */
static bool fw_call_on;
static volatile bool fw_muted, fw_loud;  /* the call's microphone muted; the call on the loudspeaker */
static bool fw_loud_told;                /* what calliope was last told */

static void
fw_pcm(uint32_t ipcid, uint32_t ch, uint32_t msgtype, uint32_t a, uint32_t b, uint32_t c)
{
	(void)fw_send_task(ipcid, ch, msgtype, ch, a, b, c);
}

/*
 * The call's volume: iOS's (sys/hakios.audio.h, what the volume keys set, as for its own sound) as RDMA4's VOL_FACTOR
 * (0x800000 unity), the downlink's DMA; at most 48 dB down, so that a call is never inaudible. Looked at by the poller.
 */
#define FW_RDMA4_VOL            (0x1000u + 0x100u * 4 + RDMA_VOL_FACTOR)
#define FW_CALL_BELOW_MOST      (48u * 8)
static uint32_t fw_vol_generation = ~0u;
static volatile int fw_call_pct = -1;   /* kern.hakios.call_volume, 0 to 100; -1: iOS's own volume is taken */
static int fw_call_pct_done = -1;

static void
fw_call_volume(bool force)
{
	uint32_t below = 0, generation = 0, factor;
	bool muted = false;

	if (fw_call_pct >= 0) {
		/* the keys' volume, 100 the loudest, 0 the quietest (48 dB down): linear in dB between */
		if (!force && fw_call_pct == fw_call_pct_done) {
			return;
		}
		fw_call_pct_done = fw_call_pct;
		below = (uint32_t)(100 - fw_call_pct) * FW_CALL_BELOW_MOST / 100;
		generation = 1000 + (uint32_t)fw_call_pct;
	} else if (!hakios_audio_volume(&below, &muted, &generation) || (!force && generation == fw_vol_generation)) {
		return;
	}
	fw_vol_generation = generation;
	if (below > FW_CALL_BELOW_MOST) {
		below = FW_CALL_BELOW_MOST;
	}
	factor = sound_below_gain(below) << 7;
	if (factor > RDMA_VOL_MASK) {
		factor = RDMA_VOL_MASK;
	}
	(void)poke_bits(&abox, "RDMA4_VOL_FACTOR (the call's volume)", FW_RDMA4_VOL, RDMA_VOL_MASK, factor);
	say("abox: fw: call: the volume %u.%03u dB down (iOS's, gen %u): RDMA4 VOL_FACTOR %#x\n", below / 8, below % 8 * 125,
	    generation, factor);
}

/* during a call, every 3 s: which DMAs calliope runs, UAIF0 (the microphones), and the peaks in the call's buffers */
static uint64_t fw_diag_at;

static uint32_t
fw_peak(vm_offset_t at, uint32_t bytes)
{
	uint32_t peak = 0;

	for (uint32_t i = 0; i < bytes / 2; i++) {
		int32_t v = ((volatile int16_t *)at)[i];

		v = v < 0 ? -v : v;
		peak = (uint32_t)v > peak ? (uint32_t)v : peak;
	}
	return peak;
}

/* a DMA's buffer in ABOX's SRAM (calliope puts the call's there): the peak of its first 0x780 bytes */
static uint32_t
fw_sram_peak(uint32_t pa)
{
	if (fwsram.va == 0 || pa < FW_SRAM_PA || pa + 0x780u > FW_SRAM_PA + FW_SRAM_SIZE) {
		return 0;
	}
	return fw_peak(fwsram.va + (pa - FW_SRAM_PA), 0x780u);
}

static void
fw_call_diag(void)
{
	uint64_t now = mach_absolute_time(), ns;
	char line[400];
	int n = 0;

	absolutetime_to_nanoseconds(now - fw_diag_at, &ns);
	if (fw_diag_at != 0 && ns < 3000000000ull) {
		return;
	}
	fw_diag_at = now;
	for (uint32_t i = 0; i < 8 && n < (int)sizeof(line) - 40; i++) {
		uint32_t c = rd(&abox, 0x1000 + 0x100 * i);

		if (c & 1) {
			n += snprintf(line + n, sizeof(line) - n, " RDMA%u %#x/%#x", i, c, rd(&abox, 0x1000 + 0x100 * i + RDMA_STATUS));
		}
	}
	for (uint32_t i = 0; i < 5 && n < (int)sizeof(line) - 40; i++) {
		uint32_t c = rd(&abox, ABOX_WDMA(i));

		if (c & 1) {
			n += snprintf(line + n, sizeof(line) - n, " WDMA%u %#x/%#x", i, c, rd(&abox, ABOX_WDMA(i) + RDMA_STATUS));
		}
	}
	say("abox: fw: call diag: on:%s; UAIF0 %#x/%#x UAIF1 %#x; RDMA4 VOL %#x BUF %#x; WDMA2 BUF %#x; ROUTE %#x %#x SPUS %#x SPUM %#x; "
	    "peaks: RDMA4's buffer (the voice heard) %u, WDMA2's (the microphones) %u (of 32768)\n", line, rd(&abox, ABOX_UAIF_CTRL0(0)), rd(&abox, ABOX_UAIF_STATUS(0)),
	    rd(&abox, ABOX_UAIF_STATUS(1)), rd(&abox, FW_RDMA4_VOL), rd(&abox, 0x1000 + 0x100 * 4 + RDMA_BUF_STR),
	    rd(&abox, ABOX_WDMA(2) + RDMA_BUF_STR), rd(&abox, ABOX_ROUTE_CTRL0), rd(&abox, ABOX_ROUTE_CTRL1),
	    rd(&abox, ABOX_SPUS_CTRL0), rd(&abox, ABOX_SPUM_CTRL0),
	    fw_sram_peak(rd(&abox, 0x1000 + 0x100 * 4 + RDMA_BUF_STR)), fw_sram_peak(rd(&abox, ABOX_WDMA(2) + RDMA_BUF_STR)));
}

static void
fw_call_audio(bool on)
{
	if (on == fw_call_on || fwsram.va == 0) {
		return;
	}
	if (on) {
		fw_call_on = true;
		fw_was_route0 = rd(&abox, ABOX_ROUTE_CTRL0);
		fw_was_route1 = rd(&abox, ABOX_ROUTE_CTRL1);
		fw_was_spus0 = rd(&abox, ABOX_SPUS_CTRL0);
		fw_was_spum0 = rd(&abox, ABOX_SPUM_CTRL0);
		fw_was_route2 = rd(&abox, FW_ROUTE_CTRL2);
		fw_was_spum1 = rd(&abox, FW_SPUM_CTRL1);
		hakios_max98512_call(HAKIOS_CALL_EARPIECE);
		say("abox: fw: call: the route (incall_nb-handset): RDMA4 -> SPUS 4 -> SIFS0 -> UAIF1, UAIF0 -> NSRC1 -> WDMA2\n");
		(void)poke_bits(&abox, "SPUS_CTRL0 (chain 4: ASRC, SIFS0)", ABOX_SPUS_CTRL0, FW_SPUS_CHAIN4_MASK, FW_SPUS_CHAIN4_SIFS0);
		/* iOS's own sounds in the call (the keypad's tones, alerts): RDMA0 into the mixer too, beside the voice, as Android
		 * mixes them; out of the call it goes straight to SIFS1, which UAIF1 does not take now */
		(void)poke_bits(&abox, "SPUS_CTRL0 (chain 0: RDMA0 into the mixer, SIFS0)", ABOX_SPUS_CTRL0, SPUS_CHAIN_MASK, SPUS_OUT_SIFS0);
		(void)poke_bits(&abox, "SPUS_CTRL1 (MIXP_FORMAT)", ABOX_SPUS_CTRL1, SPUS_MIXP_FORMAT_MASK,
		    ABOX_FORMAT(HAKIOS_ABOX_SLOT_BITS, HAKIOS_ABOX_CHANNELS));
		(void)poke_bits(&abox, "ROUTE_CTRL0 (UAIF1 SPK from SIFS0)", ABOX_ROUTE_CTRL0, 0xFu << ROUTE_SPK_SHIFT,
		    ROUTE_SIFS0 << ROUTE_SPK_SHIFT);
		(void)poke_bits(&abox, "ROUTE_CTRL1 (NSRC1 from UAIF0)", ABOX_ROUTE_CTRL1, FW_NSRC1_MASK, FW_NSRC1_UAIF0);
		(void)poke_bits(&abox, "SPUM_CTRL0 (NSRC1: ASRC on, out to WDMA)", ABOX_SPUM_CTRL0, FW_SPUM_SIFM1_MASK, FW_SPUM_SIFM1_ASRC);
		(void)poke_bits(&abox, "ROUTE_CTRL2 (RSRC0 from SIFS0: the echo reference)", FW_ROUTE_CTRL2, 0xFu, 1u);
		(void)poke_bits(&abox, "SPUM_CTRL1 (RECP PIFS0)", FW_SPUM_CTRL1, 1u, 1u);
		(void)poke_bits(&abox, "SPUS_CTRL2 (MIXP_FLUSH)", ABOX_SPUS_CTRL2, 1, 1);
		/* the microphones: UAIF0 the master taking them, the codec's AIF1 sending (as "abox rec" and /dev/hakios-mic) */
		if (uaif0_on) {
			say("abox: fw: call: UAIF0 runs already (iOS's microphone): shared\n");
		} else if (uaif0_prepare()) {
			hakios_cs47l93_capture(live_word(hakios_audio_input_select()));
			(void)poke_bits(&abox, "UAIF0_CTRL0 (MIC_ENABLE)", ABOX_UAIF_CTRL0(0), UAIF_MIC_ENABLE, UAIF_MIC_ENABLE);
		}
		(void)fw_send(0xA /* IPC_ABOX_CONFIG */, 1 /* SET_MIXER_SAMPLE_RATE */, 48000, 0, 0);
		(void)fw_send(0xA, 0x10 /* SET_MIXER_FORMAT */, 16, 2, 0);
		(void)fw_send(0xA, 4 /* SET_RECP_SAMPLE_RATE */, 48000, 0, 0);
		(void)fw_send(0xA, 0x13 /* SET_RECP_FORMAT */, 16, 2, 0);
		/* the HAL's order: the playback (RDMA4) then the capture (WDMA2); each open, buffer, params, prepare, start */
		fw_pcm(2, 4, 11, 0, 0, 0);
		fw_pcm(2, 4, 20, FW_IOVA_RDMA4, FW_CALL_PERIOD, FW_CALL_PERIODS);
		fw_pcm(2, 4, 14, 48000, 16, 2);
		fw_pcm(2, 4, 16, 0, 0, 0);
		fw_pcm(3, 2, 11, 0, 0, 0);
		fw_pcm(3, 2, 20, FW_IOVA_WDMA2, FW_CALL_PERIOD, FW_CALL_PERIODS);
		fw_pcm(3, 2, 14, 48000, 16, 2);
		fw_pcm(3, 2, 16, 0, 0, 0);
		fw_pcm(2, 4, 17, 1, 0, 0);
		fw_pcm(3, 2, 17, 1, 0, 0);
		call_audio = true;
		delay(200000);
		fw_call_volume(true);
		say("abox: fw: call: 200 ms on: RDMA4 CTRL0 %#x STATUS %#x, WDMA2 CTRL0 %#x STATUS %#x, SBANK RDMA4 %#x NSRC1 %#x, "
		    "UAIF0 STATUS %#x, UAIF1 STATUS %#x, ROUTE_CTRL0 %#x, SPUS_CTRL0 %#x\n",
		    rd(&abox, 0x1000 + 0x100 * 4), rd(&abox, 0x1000 + 0x100 * 4 + RDMA_STATUS),
		    rd(&abox, ABOX_WDMA(2)), rd(&abox, ABOX_WDMA(2) + RDMA_STATUS),
		    rd(&abox, FW_SBANK_SPUS_RDMA4), rd(&abox, FW_SBANK_SPUM_NSRC1),
		    rd(&abox, ABOX_UAIF_STATUS(0)), rd(&abox, ABOX_UAIF_STATUS(1)), rd(&abox, ABOX_ROUTE_CTRL0), rd(&abox, ABOX_SPUS_CTRL0));
	} else {
		fw_call_on = false;
		call_audio = false;
		fw_pcm(2, 4, 17, 0, 0, 0);
		fw_pcm(3, 2, 17, 0, 0, 0);
		fw_pcm(2, 4, 15, 0, 0, 0);
		fw_pcm(3, 2, 15, 0, 0, 0);
		fw_pcm(2, 4, 12, 0, 0, 0);
		fw_pcm(3, 2, 12, 0, 0, 0);
		if (!uaif0_on) {
			(void)poke_bits(&abox, "UAIF0_CTRL0 (MIC_ENABLE off)", ABOX_UAIF_CTRL0(0), UAIF_MIC_ENABLE, 0);
			hakios_cs47l93_capture(0);
		}
		(void)poke(&abox, "ROUTE_CTRL0 (as before the call)", ABOX_ROUTE_CTRL0, fw_was_route0);
		(void)poke(&abox, "ROUTE_CTRL1 (as before)", ABOX_ROUTE_CTRL1, fw_was_route1);
		(void)poke(&abox, "SPUS_CTRL0 (as before)", ABOX_SPUS_CTRL0, fw_was_spus0);
		(void)poke(&abox, "SPUM_CTRL0 (as before)", ABOX_SPUM_CTRL0, fw_was_spum0);
		(void)poke(&abox, "ROUTE_CTRL2 (as before)", FW_ROUTE_CTRL2, fw_was_route2);
		(void)poke(&abox, "SPUM_CTRL1 (as before)", FW_SPUM_CTRL1, fw_was_spum1);
		hakios_max98512_call(HAKIOS_CALL_NONE);
		fw_muted = fw_loud = false;             /* the next call begins on the earpiece, not muted */
		hakios_cs47l93_mic_call(false, false);
		say("abox: fw: call: ended, the route as before\n");
	}
}

static volatile bool fw_call_wanted;    /* a call is on, as the modem's driver says */

/* in the poller: a call begun or over since the last look, its volume */
static void
fw_call_poll(void)
{
	bool on = fw_call_wanted;

	if (fw_state != FW_VSS) {
		return;
	}
	if (on != fw_call_on) {
		if (on) {
			fw_loud_told = false;
			(void)fw_send(1, 0x60 /* ABOX_SET_TYPE */, 0 /* SOUND_TYPE_VOICE: the earpiece */, 0, 0);
			(void)fw_send(1, 0x50 /* ABOX_SET_MODE */, 2 /* MODE_IN_CALL */, 0, 0);
			fw_call_audio(true);
		} else {
			fw_call_audio(false);
			(void)fw_send(1, 0x50 /* ABOX_SET_MODE */, 0 /* MODE_NORMAL */, 0, 0);
		}
	}
	if (fw_call_on) {
		if (fw_loud != fw_loud_told) {
			fw_loud_told = !fw_loud_told;
			(void)fw_send(1, 0x60, fw_loud_told ? 1 /* SOUND_TYPE_SPEAKER, as Android's route does */ : 0, 0, 0);
		}
		fw_call_volume(false);
		fw_call_diag();
	}
}

bool
hakios_abox_call_ready(void)
{
	return fw_state == FW_VSS && fw_faults == 0;
}

/* only a flag: the modem's thread must not wait on ABOX */
void
hakios_abox_call(int on)
{
	fw_call_wanted = on != 0;
	if (on == 0) {
		dtmf_key(0);
	}
}

void
hakios_abox_call_volume(int percent)
{
	fw_call_pct = percent < 0 ? 0 : percent > 100 ? 100 : percent;
}

void
hakios_abox_call_tone(int key)
{
	dtmf_key(call_audio ? key : 0);
}

int
hakios_abox_call_mute(bool on)
{
	if (!call_audio) {
		return EINVAL;
	}
	fw_muted = on;
	hakios_cs47l93_mic_call(fw_muted, fw_loud);
	return 0;
}

int
hakios_abox_call_speaker(bool on)
{
	if (!call_audio) {
		return EINVAL;
	}
	fw_loud = on;
	if (on) {
		hakios_cs47l93_mic_call(fw_muted, true);        /* before the loudspeaker plays */
	}
	hakios_max98512_call(on ? HAKIOS_CALL_LOUD : HAKIOS_CALL_EARPIECE);
	if (!on) {
		hakios_cs47l93_mic_call(fw_muted, false);
	}
	return 0;
}
