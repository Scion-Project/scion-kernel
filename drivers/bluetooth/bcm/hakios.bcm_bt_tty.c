#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/fcntl.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/proc.h>
#include <sys/systm.h>
#include <sys/tty.h>
#include <sys/ttycom.h>
#include "hakios.bcm_bt_internal.h"
#include "hakios.dev_strict.h"

/*
 * What iOS's bluetoothd opens on an iPhone whose controller is on a UART (its strings: "/dev/cu.bluetooth",
 * "/dev/uart.bluetooth", "No valid serial port found (tried cu.bluetooth and uart.bluetooth)"): a serial port, H4 on it.
 * Here a tty of XNU's own (tty.c's line discipline, so termios, select and the rest are the kernel's), whose output goes
 * to the UART and whose input is what the chip sends, moved by one thread that polls (1 ms when idle). The chip is up and
 * patched before anyone opens it (bt=7); a speed set with tcsetattr() is set on the UART too, so that a host that sends
 * the chip Broadcom's 0xFC18 itself can follow it. While it is open the console's "bt scan" is refused.
 */
static struct tty *bt_tty;

/*
 * hakios_dev_strict=1 (drivers/core/hakios.platform.c): /dev/cu.bluetooth, uart.bluetooth and tty.bluetooth are
 * opened only by root and by bluetoothd and BlueTool (both run as mobile here), and so is the kernel control
 */
const char *const bt_open_programs[] = { "/usr/sbin/bluetoothd", "/usr/sbin/BlueTool", NULL };

static void
bt_tty_start(__unused struct tty *tp)
{
	/* the pump takes t_outq within a millisecond */
}

static int
bt_tty_param(struct tty *tp, struct termios *t)
{
	if (t->c_ospeed != 0 && t->c_ospeed != (speed_t)bt_port->link.baud && t->c_ospeed >= 9600 && t->c_ospeed <= 4000000) {
		if (bt_port->link.ops->set_baud((uint32_t)t->c_ospeed)) {
			bt_port->link.baud = (uint32_t)t->c_ospeed;
		}
	}
	tp->t_ispeed = tp->t_ospeed = (speed_t)bt_port->link.baud;
	tp->t_cflag = t->c_cflag;
	return 0;
}

static void
bt_tty_pump(__unused void *arg, __unused wait_result_t w)
{
	static uint8_t buf[256];

	for (;;) {
		struct tty *tp = bt_tty;
		int out = 0, in = 0, c;

		tty_lock(tp);
		if (ISSET(tp->t_state, TS_ISOPEN)) {
			out = q_to_b(&tp->t_outq, buf, sizeof(buf));
		}
		tty_unlock(tp);
		if (out > 0 && !bt_write(buf, (size_t)out, 2000)) {
			say("bt: tty: %d bytes not sent\n", out);
		}
		tty_lock(tp);
		if (out > 0) {
			ttwwakeup(tp);
		}
		/* while the reader keeps up: else the bytes wait in the FIFO and RTS holds the chip */
		while (ISSET(tp->t_state, TS_ISOPEN) && tp->t_rawq.c_cc < TTYHOG / 2 && in < 1024 && (c = bt_getc()) >= 0) {
			(*linesw[tp->t_line].l_rint)(c, tp);
			in++;
		}
		tty_unlock(tp);
		if (bt_kctl_owns) {
			bt_kctl_pump(&in);
		}
		if (out == 0 && in == 0) {
			bt_sleep_ms(1);
		}
	}
}

static int
bt_cu_open(dev_t dev, int flag, __unused int devtype, __unused proc_t p)
{
	struct tty *tp = bt_tty;
	int error;

	if (!bt_resident) {
		return ENXIO;
	}
	tty_lock(tp);
	if (!ISSET(tp->t_state, TS_ISOPEN)) {
		if (OSCompareAndSwap(1, 0, &bt_kctl_owns)) {
			/* BlueTool's session (hakios.bcm_bt_kctl.c) gives way to bluetoothd: busy stays taken, now by the tty */
			say("bt: tty: opened by pid %d while com.apple.uart.bluetooth had the UART: the tty has it now\n",
			    proc_pid(current_proc()));
		} else if (!OSCompareAndSwap(0, 1, &bt_busy)) {
			tty_unlock(tp);
			return EBUSY;
		}
		termioschars(&tp->t_termios);
		tp->t_iflag = 0;
		tp->t_oflag = 0;
		tp->t_lflag = 0;
		tp->t_cflag = CS8 | CREAD | CLOCAL | CRTSCTS;
		tp->t_ispeed = tp->t_ospeed = (speed_t)bt_port->link.baud;
		ttsetwater(tp);
		tp->t_dev = dev;
		tp->t_oproc = bt_tty_start;
		tp->t_param = bt_tty_param;
		bt_fifo_reset();
	}
	SET(tp->t_state, TS_CARR_ON | TS_CONNECTED);
	error = (*linesw[tp->t_line].l_open)(dev, tp);
	if (error == 0) {
		say("bt: tty: opened (flags %x) by pid %d\n", flag, proc_pid(current_proc()));
	}
	tty_unlock(tp);
	return error;
}

static int
bt_cu_close(__unused dev_t dev, int flag, __unused int mode, __unused proc_t p)
{
	struct tty *tp = bt_tty;

	tty_lock(tp);
	(*linesw[tp->t_line].l_close)(tp, flag);
	(void)ttyclose(tp);
	tty_unlock(tp);
	OSCompareAndSwap(1, 0, &bt_busy);
	say("bt: tty: closed\n");
	return 0;
}

static int
bt_cu_read(__unused dev_t dev, struct uio *uio, int flag)
{
	struct tty *tp = bt_tty;
	int error;

	tty_lock(tp);
	error = (*linesw[tp->t_line].l_read)(tp, uio, flag);
	tty_unlock(tp);
	return error;
}

static int
bt_cu_write(__unused dev_t dev, struct uio *uio, int flag)
{
	struct tty *tp = bt_tty;
	int error;

	tty_lock(tp);
	error = (*linesw[tp->t_line].l_write)(tp, uio, flag);
	tty_unlock(tp);
	return error;
}

static int
bt_cu_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, int flag, proc_t p)
{
	struct tty *tp = bt_tty;
	int error;

	tty_lock(tp);
	error = (*linesw[tp->t_line].l_ioctl)(tp, cmd, data, flag, p);
	if (error == ENOTTY) {
		error = ttioctl_locked(tp, cmd, data, flag, p);
	}
	if (error == ENOTTY && (cmd == TIOCMSET || cmd == TIOCMBIS || cmd == TIOCMBIC || cmd == TIOCSBRK || cmd == TIOCCBRK)) {
		error = 0;      /* the modem lines are the UART's own (RTS/CTS by hardware) */
	}
	if (error == ENOTTY && cmd == TIOCMGET) {
		*(int *)data = TIOCM_LE | TIOCM_DTR | TIOCM_RTS | TIOCM_CAR | TIOCM_DSR |
		    (bt_port->clear_to_send() ? TIOCM_CTS : 0);
		error = 0;
	}
	tty_unlock(tp);
	return error;
}

static int
bt_cu_select(__unused dev_t dev, int rw, void *wql, proc_t p)
{
	return ttyselect(bt_tty, rw, wql, p);
}

static int
bt_cu_stop(__unused struct tty *tp, __unused int rw)
{
	return 0;
}

static int
bt_cu_open_strict(dev_t dev, int flags, int type, proc_t p)
{
	if (hakios_dev_open_check("/dev/*.bluetooth", bt_open_programs) != 0) {
		return EPERM;
	}
	return bt_cu_open(dev, flags, type, p);
}

static const struct cdevsw bt_cdevsw = {
	.d_open = bt_cu_open_strict, .d_close = bt_cu_close, .d_read = bt_cu_read, .d_write = bt_cu_write,
	.d_ioctl = bt_cu_ioctl, .d_stop = bt_cu_stop, .d_reset = eno_reset, .d_ttys = NULL, .d_select = bt_cu_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = D_TTY
};

/* the nodes, once: cu.bluetooth, uart.bluetooth and tty.bluetooth, one tty */
void
bt_tty_publish(void)
{
	static const char *const names[] = { "cu.bluetooth", "uart.bluetooth", "tty.bluetooth" };
	thread_t thread;
	int major;

	if (bt_tty != NULL) {
		return;
	}
	bt_tty = ttymalloc();
	major = cdevsw_add(-1, &bt_cdevsw);
	if (bt_tty == NULL || major < 0) {
		say("bt: tty: no tty or no device number: no /dev/cu.bluetooth\n");
		return;
	}
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666, "%s", names[i]) == NULL) {
			say("bt: tty: /dev/%s not made\n", names[i]);
		}
	}
	bt_kctl_publish();
	if (kernel_thread_start(bt_tty_pump, NULL, &thread) == KERN_SUCCESS) {
		thread_set_thread_name(thread, "bt-tty");
		thread_deallocate(thread);
	}
	say("bt: tty: /dev/cu.bluetooth, /dev/uart.bluetooth and /dev/tty.bluetooth: the chip's H4 at %u baud, for user space\n",
	    bt_port->link.baud);
}
