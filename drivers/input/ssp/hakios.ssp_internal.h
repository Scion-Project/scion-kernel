/*
 * hakios.ssp_internal.h: what the files of the Galaxy S9's sensor hub driver (drivers/input/ssp/) share and nothing
 * else includes: the levels of shub=N, the state one file keeps and others read, and the functions one file calls in
 * another. hakios.ssp.c's head comment says what the driver does; each file's head says what it owns.
 *
 * Included after the kernel's headers (it names vm_offset_t, lck_mtx_t and the SoC's addresses, and includes none of
 * them). Every symbol a file here gives another is linked as hakios_ssp_<name> (SSP_SYM), so that short names such as
 * rd(), tl or ssp stay short in the source and take no name of the kernel's: a new one gets SSP_SYM too.
 *
 * The files, lowest first: hakios.ssp_power.c (pins, clocks, power), hakios.ssp_link.c (SSI frames, packets, RPCs),
 * hakios.ssp_fw.c (the ROM's version, the firmware patch), hakios.ssp_proto.c (SSP), hakios.ssp_samples.c (samples,
 * their units, the queue), hakios.ssp_dev.c (/dev/hakios-sensors, rates), hakios.ssp_screen.c (shub_lcd),
 * hakios.ssp_gnss.c (/dev/hakios-gnss), hakios.ssp_console.c (the USB console), and hakios.ssp.c (the boot-args, the
 * bring-up and the hub thread).
 */
#ifndef HAKIOS_SSP_INTERNAL_H
#define HAKIOS_SSP_INTERNAL_H

#include "hakios.bcm_shub.h"
#include "hakios.gnss_meif.h"
#include "hakios.ssp_lcd.h"
#include "hakios.ssp_logmask.h"
#include "hakios.ssp_hw.h"
#include "hakios.ssp_motion.h"
#include "hakios.ssp_mag.h"
#include "hakios.ssp_baro.h"
#include "hakios.ssp_light.h"
#include "hakios.ssp_prox.h"

#define SSP_SYM_STR2(x)         #x
#define SSP_SYM_STR(x)          SSP_SYM_STR2(x)
#define SSP_SYM(name)           __asm__(SSP_SYM_STR(__USER_LABEL_PREFIX__) "hakios_ssp_" #name)

/*
 * The phone this kernel is configured for: the generated configuration's (tools/hakios-config.py, the 16.5 line). The ios-27
 * tree takes this file as it is (profiles/ios-27.copy) and has no generated configuration; its one machine is the Galaxy S9.
 */
#ifndef HAKIOS_DEVICE
#define HAKIOS_DEVICE           "starlte"
#endif

/* shub=N: how far the hub is brought up; each level includes the ones below it */
#define SHUB_LOOK               1       /* read only: CHUB's power and clocks, LDO37, the SPI's and the hub's pins */
#define SHUB_POWER              2       /* the hub powered and out of standby; what it sends read */
#define SHUB_ROM                3       /* the ROM's transport synced, its version read */
#define SHUB_FIRMWARE           4       /* the firmware patch written and started */
#define SHUB_PROTOCOL           5       /* SSP: the hub's sensors set up and listed */
#define SHUB_SENSORS            6       /* the sensors on and read for as long as the phone runs */

/* the records hakios.ssp_gnss.c puts in /dev/hakios-gnss for what hakios.ssp_link.c hands it */
#define GNSS_REC_RPC            'R'     /* an RPC from the hub that is not SSP: [id][data] */
#define GNSS_REC_SSP            'S'     /* the answer to a raw SSP request: id = the command, flags 1 = answered */
#define GNSS_REC_SENT           'A'     /* a raw RPC sent: id = the RPC, flags 1 = acknowledged (or sent, if plain) */

#define QUEUE 256                               /* samples /dev/hakios-sensors holds for its readers */

#ifndef HAKIOS_SENSOR_RATE_OFF
struct hakios_sensor_rate {             /* one write() record; the same in userland/src/hakios.sensors.h */
	uint32_t type;                  /* HAKIOS_SENSOR_* */
	uint32_t period_ms;             /* HAKIOS_SENSOR_RATE_OFF, HAKIOS_SENSOR_RATE_BOOT, or 5-1000 */
};
#define HAKIOS_SENSOR_RATE_OFF  0
#define HAKIOS_SENSOR_RATE_BOOT 0xffffffffu
#endif

struct ssp_link {
	uint8_t tx_seq, tx_rel;                 /* next to send */
	uint8_t rx_seq, rx_rel;                 /* last received */
	bool rx_rel_any;
	uint32_t unacked;                       /* payload packets received and not yet acknowledged */
	uint8_t rel_acked;                      /* last RELIABLE_ACK from the hub */
	bool rel_ack_seen, rel_nacked;
	bool synced;
	uint32_t packets, bad, internal, dup, out_of_order, rpcs, unknown_rpcs;
};

struct ssp_version {
	bool seen;
	uint32_t asic, rom, patch;
};

struct ssp_state {
	uint32_t init_done, frames, frame_errors, unexpected;
	bool answered;
	uint16_t answer_opts;
	uint8_t answer[2048];           /* large for /dev/hakios-gnss's raw reads (shub_peek) */
	uint16_t answer_len;
	uint64_t found;                 /* SENSOR_SCANNING's bitmap */
	uint32_t fw_rev;
	uint8_t accel_range;
	uint64_t enabled;
};

struct ssp_last {
	uint8_t data[24];
	uint8_t size;
	uint64_t count, hub_time, at_ns;
};

static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}

static inline void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static inline uint64_t
deadline_ms(uint32_t ms)
{
	uint64_t interval;

	nanoseconds_to_absolutetime((uint64_t)ms * NSEC_PER_MSEC, &interval);
	return mach_absolute_time() + interval;
}

static inline uint64_t
now_ns(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns;
}

/* hakios.ssp.c: the boot-args (hakios_ssp_init() reads them) and the bring-up */
extern uint32_t level SSP_SYM(level);                   /* shub=N, one of the levels above */
extern uint32_t keep SSP_SYM(keep);
extern uint32_t log_frames SSP_SYM(log_frames);
extern struct shub_logmask logmask SSP_SYM(logmask);   /* hakios.ssp_link.c: which hub log records reach the console (shub_logtext=) */
extern uint32_t div_ratio SSP_SYM(div_ratio);
extern uint32_t chub_on_ok SSP_SYM(chub_on_ok);
extern uint32_t cold_start SSP_SYM(cold_start);
extern uint32_t ap_awake SSP_SYM(ap_awake);
extern uint32_t mag_board SSP_SYM(mag_board);
extern uint32_t want_sensors SSP_SYM(want_sensors);
extern uint32_t period_ms SSP_SYM(period_ms);
extern uint32_t req_rpc SSP_SYM(req_rpc);
extern uint32_t req_len SSP_SYM(req_len);
extern uint32_t acc_position SSP_SYM(acc_position);
extern bool acc_cal_given SSP_SYM(acc_cal_given);
extern bool gyro_cal_given SSP_SYM(gyro_cal_given);
extern int32_t acc_cal[3] SSP_SYM(acc_cal);
extern int32_t gyro_cal[3] SSP_SYM(gyro_cal);
extern bool acc_cal_subtract SSP_SYM(acc_cal_subtract);
extern bool powered SSP_SYM(powered);
extern const char *state SSP_SYM(state);
bool bring_up(void) SSP_SYM(bring_up);

/* hakios.ssp_power.c */
extern struct hakios_exynos_spi bus SSP_SYM(bus);
extern vm_offset_t pmu SSP_SYM(pmu);
extern vm_offset_t cmu_top SSP_SYM(cmu_top);
extern vm_offset_t cmu_chub SSP_SYM(cmu_chub);
extern vm_offset_t gpio_chub SSP_SYM(gpio_chub);
extern vm_offset_t alive SSP_SYM(alive);
extern vm_offset_t peric0 SSP_SYM(peric0);
uint32_t pin_dat(vm_offset_t gpio, uint32_t bank, unsigned pin) SSP_SYM(pin_dat);
bool host_req(void) SSP_SYM(host_req);
bool mcu_resp(void) SSP_SYM(mcu_resp);
void mcu_req(bool high) SSP_SYM(mcu_req);
bool look(void) SSP_SYM(look);
void power_off(const char *why) SSP_SYM(power_off);
bool power_on(void) SSP_SYM(power_on);

/* hakios.ssp_link.c */
extern uint8_t txf[SHUB_SSI_FRAME + 8] SSP_SYM(txf);
extern uint8_t rxf[SHUB_SSI_FRAME + 8] SSP_SYM(rxf);
extern struct shub_tl_rx tlrx SSP_SYM(tlrx);
extern uint8_t last_status SSP_SYM(last_status);
extern uint32_t frames_logged SSP_SYM(frames_logged);
extern uint32_t hello_fails SSP_SYM(hello_fails);
extern uint32_t spi_errors SSP_SYM(spi_errors);
extern uint32_t fc_retries SSP_SYM(fc_retries);
extern uint64_t bytes_in SSP_SYM(bytes_in);
extern uint64_t bytes_out SSP_SYM(bytes_out);
extern uint32_t idle_us SSP_SYM(idle_us);
extern uint32_t no_hello SSP_SYM(no_hello);
extern struct ssp_link tl SSP_SYM(tl);
extern struct ssp_version hubver SSP_SYM(hubver);
extern struct shub_ssp_rx ssprx SSP_SYM(ssprx);
bool xfer(uint32_t len) SSP_SYM(xfer);
bool hello(void) SSP_SYM(hello);
bool exchange(const uint8_t *p, size_t n) SSP_SYM(exchange);
void pump(uint32_t ms, bool (*done)(void)) SSP_SYM(pump);
bool send_packet(uint16_t flags, const uint8_t *payload, uint16_t size, bool reliable) SSP_SYM(send_packet);
bool autobaud_and_sync(const char *who) SSP_SYM(autobaud_and_sync);
bool send_reliable(const uint8_t *payload, uint16_t size) SSP_SYM(send_reliable);
void text_rpc(const char *what, const uint8_t *d, uint16_t n) SSP_SYM(text_rpc);

/* hakios.ssp_fw.c */
extern uint32_t peek SSP_SYM(peek);                     /* shub_peek= */
bool ask_version(const char *who) SSP_SYM(ask_version);
bool load_patch(void) SSP_SYM(load_patch);

/* hakios.ssp_proto.c */
extern struct ssp_state ssp SSP_SYM(ssp);
void ssp_stream(void) SSP_SYM(ssp_stream);
bool ssp_cmd(uint8_t cmd, uint16_t type, uint32_t arg, uint8_t *buf, uint16_t len) SSP_SYM(ssp_cmd);
void send_time(void) SSP_SYM(send_time);
bool ssp_init(void) SSP_SYM(ssp_init);
bool sensor_on(uint8_t id, uint32_t ms) SSP_SYM(sensor_on);
void send_calibration(void) SSP_SYM(send_calibration);
void send_board_setup(void) SSP_SYM(send_board_setup);

/* hakios.ssp_samples.c */
extern lck_grp_t shub_lck_grp SSP_SYM(shub_lck_grp);
extern lck_mtx_t shub_lock SSP_SYM(shub_lock);          /* last[], the queue: hub thread and readers */
extern struct ssp_last last[SSP_SENSORS] SSP_SYM(last);
extern uint32_t say_s SSP_SYM(say_s);
extern struct hakios_sensor_sample queue[QUEUE] SSP_SYM(queue);
extern uint32_t q_head SSP_SYM(q_head);
extern uint32_t q_tail SSP_SYM(q_tail);
extern uint32_t q_lost SSP_SYM(q_lost);
extern bool q_waiting SSP_SYM(q_waiting);
extern int q_readers SSP_SYM(q_readers);
extern volatile int32_t fake_v[3] SSP_SYM(fake_v);
extern volatile uint64_t fake_until_ns SSP_SYM(fake_until_ns);
void tally_say(uint32_t seconds) SSP_SYM(tally_say);
void on_sample(void *ctx, const struct shub_sample *s) SSP_SYM(on_sample);
void on_text(void *ctx, const uint8_t *p, size_t n) SSP_SYM(on_text);

/* hakios.ssp_dev.c */
extern uint32_t rate_ms[SSP_SENSORS] SSP_SYM(rate_ms);
extern volatile uint64_t rate_pending SSP_SYM(rate_pending);
extern bool rates_made SSP_SYM(rates_made);
void make_device(void) SSP_SYM(make_device);
void selfread_thread(void *arg, wait_result_t result) SSP_SYM(selfread_thread);
uint32_t boot_ms(uint8_t id) SSP_SYM(boot_ms);
void apply_rates(void) SSP_SYM(apply_rates);

/* hakios.ssp_screen.c */
extern uint32_t lcd_mode SSP_SYM(lcd_mode);
extern uint32_t lcd_off_ms SSP_SYM(lcd_off_ms);
extern uint32_t lcd_keep SSP_SYM(lcd_keep);
void lcd_turn(void) SSP_SYM(lcd_turn);

/* hakios.ssp_gnss.c */
extern volatile bool gnss_req_pending SSP_SYM(gnss_req_pending);
extern volatile bool gnss_live SSP_SYM(gnss_live);
extern uint32_t gnss_probe_want SSP_SYM(gnss_probe_want);
extern int gnss_probe_ask SSP_SYM(gnss_probe_ask);
extern struct gnss_probe gprobe SSP_SYM(gprobe);
void gnss_post(uint8_t kind, uint8_t flags, uint16_t id, const uint8_t *d, uint16_t len) SSP_SYM(gnss_post);
bool gnss_pending(void) SSP_SYM(gnss_pending);
void gnss_do(void) SSP_SYM(gnss_do);
void gnss_probe_run(void) SSP_SYM(gnss_probe_run);
void make_gnss_device(void) SSP_SYM(make_gnss_device);

/* hakios.ssp_console.c */
extern volatile uint64_t console_want_on SSP_SYM(console_want_on);
extern volatile uint64_t console_want_off SSP_SYM(console_want_off);
extern volatile bool console_cmd_pending SSP_SYM(console_cmd_pending);
void console_do(void) SSP_SYM(console_do);

#endif /* HAKIOS_SSP_INTERNAL_H */
