/* SPDX-License-Identifier: MIT-0 */
/*
 * What the files of the shared Bluetooth half have of one another (hakios.bcm_bt.h is what a back end sees).
 */
#ifndef _HAKIOS_BCM_BT_INTERNAL_H_
#define _HAKIOS_BCM_BT_INTERNAL_H_

#include <libkern/OSAtomic.h>
#include <sys/kernel_types.h>
#include "hakios.bcm_bt.h"

/* hakios.bcm_bt.c */
extern struct hakios_bcm_bt_port *bt_port;
extern volatile bool bt_resident;       /* the chip powered, patched and answering: the console may use it */
extern volatile SInt32 bt_busy;         /* one user of the UART at a time */

/* the back end's UART and the controller on it, as this half uses them */
static inline int
bt_getc(void)
{
	return bt_port->link.ops->getc();
}

static inline bool
bt_write(const uint8_t *b, size_t n, uint32_t timeout_ms)
{
	return bt_port->link.ops->write(b, n, timeout_ms);
}

static inline void
bt_fifo_reset(void)
{
	bt_port->link.ops->fifo_reset();
}

static inline void
bt_sleep_ms(uint32_t ms)
{
	bt_port->link.ops->sleep_ms(ms);
}

static inline uint32_t
bt_errors(void)
{
	return bt_port->link.ops->errors();
}

static inline bool
bt_command(uint16_t opcode, const uint8_t *param, uint8_t plen, uint8_t *ret, uint8_t *retlen, uint32_t timeout_ms, bool quiet)
{
	return bcm_link_command(&bt_port->link, opcode, param, plen, ret, retlen, timeout_ms, quiet);
}

/* hakios.bcm_bt_scan.c */
void bt_scan(void);

/* hakios.bcm_bt_tty.c */
extern const char *const bt_open_programs[];
void bt_tty_publish(void);

/* hakios.bcm_bt_kctl.c */
extern volatile SInt32 bt_kctl_owns;    /* 1 while a com.apple.uart.bluetooth client has the UART */
void bt_kctl_publish(void);
void bt_kctl_pump(int *in);
bool bt_kctl_tx(const uint8_t *b, size_t n, uint32_t timeout_ms);       /* to the controller, traced and counted */

/* hakios.bcm_bt_host.c: hakios.bt_host.h on the kernel control */
#define BT_LAYER_OUT_MAX        260     /* the most bt_layer_receive() gives */
bool bt_layer_on(void);
bool bt_layer_ask(void);
void bt_layer_start(const uint8_t addr[6]);
void bt_layer_client(void);
bool bt_layer_send(const uint8_t *b, size_t n);
size_t bt_layer_receive(int c, uint8_t *out);
void bt_layer_pump(void);
void bt_layer_summary(void);

/* hakios.bcm_bt_trace.c (bt_trace=): what passes on the kernel control, one H4 reader for each direction */
struct h4_trace;
extern struct h4_trace bt_trace_out, bt_trace_in;
void bt_trace_start(bool say_payload);
void bt_trace_restart(void);
void bt_trace_bytes(struct h4_trace *t, const uint8_t *b, size_t n);
bool bt_trace_on(void);

/* hakios.bt_node.cpp: the "bluetooth" service bluetoothd looks for */
void HakiosBTNodeStart(const uint8_t *hci_address, uint32_t speed, bool say_address);

#endif /* _HAKIOS_BCM_BT_INTERNAL_H_ */
