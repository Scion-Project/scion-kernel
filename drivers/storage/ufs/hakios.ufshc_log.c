/*
 * hakios.ufshc_log.c: what the controller's driver says (the kernel's log, the last lines kept for the loader's log), its speed and latency figures, the report.
 */
#include "hakios.ufshc_internal.h"

void
hc_say(const char *format, ...)
{
	char line[LINE];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	if (strlen(line) == sizeof(line) - 1) {
		line[sizeof(line) - 2] = '\n';        /* (cut, but still a line of its own) */
	}
	va_end(list);
	printf("%s", line);
	if (hc_direct) {
		loader_log_line(line);  /* ufs=3: into the loader's log as it happens (printf does not reach it) */
		return;
	}
	strlcpy(hc_kept[hc_kept_count++ % KEPT_LINES], line, sizeof(hc_kept[0]));
}

/* the same, at the end: into the loader's log only */
void
hc_say_late(const char *format, ...)
{
	char line[LINE];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	if (strlen(line) == sizeof(line) - 1) {
		line[sizeof(line) - 2] = '\n';
	}
	va_end(list);
	loader_log_line(line);
}

/*
 * Throughput and latency (hc_speed_add, from hc_rw): bytes read and written per second for the last
 * HC_WIN seconds, and the time from the doorbell to the request seen done, over the run.
 */
#define HC_WIN 32
static struct {
	uint64_t sec, rd, wr;
} hc_win[HC_WIN];
static uint64_t hc_lat_n, hc_lat_sum_us, hc_lat_max_us, hc_lat4k_n, hc_lat4k_sum_us, hc_lat4k_max_us;

static uint64_t
hc_now_s(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_SEC;
}

void
hc_speed_add(struct hc_slot *s, bool write, uint64_t bytes)
{
	uint64_t ns, us, sec = hc_now_s();

	absolutetime_to_nanoseconds(s->done_at - s->rung, &ns);
	us = ns / 1000;
	lck_mtx_lock(&hc_lock);
	if (hc_win[sec % HC_WIN].sec != sec) {
		hc_win[sec % HC_WIN].sec = sec;
		hc_win[sec % HC_WIN].rd = 0;
		hc_win[sec % HC_WIN].wr = 0;
	}
	if (write) {
		hc_win[sec % HC_WIN].wr += bytes;
	} else {
		hc_win[sec % HC_WIN].rd += bytes;
	}
	hc_lat_n++;
	hc_lat_sum_us += us;
	if (us > hc_lat_max_us) {
		hc_lat_max_us = us;
	}
	if (!write && bytes == BLOCK) {
		hc_lat4k_n++;
		hc_lat4k_sum_us += us;
		if (us > hc_lat4k_max_us) {
			hc_lat4k_max_us = us;
		}
	}
	lck_mtx_unlock(&hc_lock);
}

/*
 * One line: MB/s read and written over the last 30 s, the requests' average and longest latency. No lock
 * (hakios_ufs_summary takes none: the USB console's poll, the end of the run); numbers a request apart at worst.
 */
static void
hc_speed_line(char *buf, size_t size)
{
	uint64_t now = hc_now_s(), rd = 0, wr = 0, n, sum, max, n4, sum4, max4, rkb, wkb;

	for (uint32_t i = 0; i < HC_WIN; i++) {
		if (hc_win[i].sec + 30 > now && hc_win[i].sec <= now) {
			rd += hc_win[i].rd;
			wr += hc_win[i].wr;
		}
	}
	n = hc_lat_n;
	sum = hc_lat_sum_us;
	max = hc_lat_max_us;
	n4 = hc_lat4k_n;
	sum4 = hc_lat4k_sum_us;
	max4 = hc_lat4k_max_us;
	rkb = rd / 30 / 1000;           /* (kB/s: MB/s with three decimals, said with one) */
	wkb = wr / 30 / 1000;
	snprintf(buf, size, "ufs: native: speed: the last 30 s: read %llu.%llu MB/s (%llu MB), written %llu.%llu MB/s "
	    "(%llu MB); doorbell to done: %llu requests, average %llu us, at most %llu us; 4 KB reads: %llu, average %llu "
	    "us, at most %llu us\n", rkb / 1000, rkb % 1000 / 100, rd >> 20, wkb / 1000, wkb % 1000 / 100, wr >> 20, n,
	    n ? sum / n : 0, max, n4, n4 ? sum4 / n4 : 0, max4);
}

void
hc_report(const char *when, bool late)
{
	(late ? hc_say_late : hc_say)("ufs: native: %s: %llu requests (%llu writes, %llu bytes written), %llu errors, %llu "
	    "bytes, %llu ms waiting (summed over reads), at most %llu in flight, %llu refused, %llu protocol errors, list in "
	    "%llu times and out %llu times, %llu proofs%s\n", when, hc_requests, hc_writes, hc_write_bytes, hc_errors,
	    hc_bytes, hc_wait_us / 1000, hc_most_in_flight, hc_refused, hc_protocol_errors, hc_switch_in_count,
	    hc_switch_out_count, hc_proofs, hc_dead ? "; THE PATH IS OFF" : "");
	{
		uint64_t wait_ns, lock_ns;

		absolutetime_to_nanoseconds(hc_slot_wait_ticks, &wait_ns);
		absolutetime_to_nanoseconds(hc_lock_ticks, &lock_ns);
		(late ? hc_say_late : hc_say)("ufs: native: %s: %llu doorbell reads while waiting (%llu a request), %llu waits "
		    "for a free slot (%llu ms), %llu ms taking the slots' lock; requests put in with 1 in flight %llu, 2 %llu, "
		    "3-4 %llu, 5-8 %llu, 9-16 %llu, more %llu\n", when, hc_polls, hc_requests ? hc_polls / hc_requests : 0,
		    hc_slot_waits, wait_ns / 1000000, lock_ns / 1000000, hc_flight_hist[0], hc_flight_hist[1],
		    hc_flight_hist[2], hc_flight_hist[3], hc_flight_hist[4], hc_flight_hist[5]);
		(late ? hc_say_late : hc_say)("ufs: native: %s: waiters spin %u us, then sleep in 1 ms steps: %llu slept\n",
		    when, hc_spin_us, hc_sleeps);
		{
			uint64_t copy_ns, flush_ns;

			absolutetime_to_nanoseconds(hc_copy_ticks, &copy_ns);
			absolutetime_to_nanoseconds(hc_flush_ticks, &flush_ns);
			(late ? hc_say_late : hc_say)("ufs: native: %s: slots' buffers %s: %llu ms copying, %llu ms flushing\n",
			    when, hc_carve_cached ? "cached" : "not cached", copy_ns / 1000000, flush_ns / 1000000);
		}
		(late ? hc_say_late : hc_say)("ufs: native: %s: completion: done by the doorbell bit %llu, by UTRLCNR %llu "
		    "(%s), by the descriptor and response %llu; doorbell bits cleared with UTRLCLR %llu; not finished at once "
		    "%llu\n", when, hc_done_by[HC_BY_DB], hc_done_by[HC_BY_CNR], hc_cnr_broken ? "NOT USED: a bit did not clear" :
		    hc_cnr_on() ? "used" : "not used", hc_done_by[HC_BY_OCS], hc_cleared, hc_finish_failed);
		{
			char line[320];

			hc_speed_line(line, sizeof(line));
			(late ? hc_say_late : hc_say)("%s", line);
		}
	}
}

/* The speed line of the summary (hakios_ufs_summary): false while this kernel's driver is not in use */
bool
ufshc_speed(char *buf, size_t size)
{
	if (!hc_usable || hc_mode != HC_OWN) {
		return false;
	}
	hc_speed_line(buf, size);
	return true;
}

void
ufshc_report(const char *when)
{
	if (hc_usable) {
		hc_report(when, false);
	}
}
