/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.cell_pdp.h: a modem's data context as the network interface pdp_ip0 (hakios.cell_pdp.c), for every Samsung modem's
 * driver here (the Galaxy S9's, the Pixel 10's): point to point, IPv4, MTU 1400. What the stack sends waits in a queue until
 * the modem's own thread takes it; what the modem sends is given to the stack. Everything through it counts against a budget
 * for the boot, past which it drops: the owner pays for the bytes. No address is ever logged but its first octet.
 *
 * Included after the kernel's headers (it names ifnet_t, and includes none of them).
 */
#ifndef HAKIOS_CELL_PDP_H
#define HAKIOS_CELL_PDP_H

#define PDP_QUEUE               64u
#define PDP_MTU                 1400u
#define PDP_PACKET_MAX          2048u

struct cell_pdp {
	/* the modem's driver sets these before anything below is called */
	const char *who;                        /* its name in the log */
	const char *budget_arg;                 /* the boot argument budget_kb is from, for the log */
	uint32_t context;                       /* the data context's number */
	uint32_t budget_kb;
	bool (*send)(const uint8_t *packet, uint32_t n);        /* one IPv4 packet to the modem; its thread, no lock held */
	/* hakios.cell_pdp.c's */
	ifnet_t ifp;
	uint16_t head, tail;                    /* up: packets the stack gave, waiting for the modem's thread */
	uint16_t len[PDP_QUEUE];
	uint8_t pkt[PDP_QUEUE][PDP_PACKET_MAX];
	uint64_t in, in_bytes, out, out_bytes, dropped_in, dropped_out;
	bool addressed, routed, capped;
	bool user_off;                          /* the owner switched the data off (Settings): nothing goes through either way,
	                                           and the driver takes the address and the route off; the context stays */
	uint8_t address[4];                     /* on the interface, while `addressed` */
};

/* pdp_ip0 made and attached once, the context's address put on it, with `route` a default route if there is none. Called again
 * for what is still missing. False: it cannot be made. The one interface is this one pdp's */
bool hakios_cell_pdp_attach(struct cell_pdp *pdp, const uint8_t address[4], bool route);
/* the context is gone, or has another address: the old one is taken off (with it the route), and what waited is dropped. The next
 * attach puts the new one on */
void hakios_cell_pdp_detach(struct cell_pdp *pdp);
/* the modem's thread: the waiting packets to send() */
void hakios_cell_pdp_drain(struct cell_pdp *pdp);
/* down: an IPv4 packet of the context to the stack */
void hakios_cell_pdp_input(struct cell_pdp *pdp, const uint8_t *packet, uint32_t n);

#endif /* HAKIOS_CELL_PDP_H */
