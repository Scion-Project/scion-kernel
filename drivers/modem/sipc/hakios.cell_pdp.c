// SPDX-License-Identifier: MIT-0
/*
 * hakios.cell_pdp.c: a modem's data context as the network interface pdp_ip0 (its queue up, its packets down, its address and
 * default route): hakios.cell_pdp.h. It was the Galaxy S9's (hakios.shannon_pdp.c, cp_if=1), and is the same code with the
 * modem's own parts taken out.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.physmap.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include <net/kpi_interface.h>
#include <net/kpi_protocol.h>
#include <net/if_types.h>
#include <net/route.h>
#include <net/if_dl.h>
#include <netinet/in.h>
#include <netinet/in_var.h>
#include <sys/kpi_mbuf.h>
#include <sys/kpi_socket.h>
#include <sys/sockio.h>
#include <sys/socket.h>
#include "hakios.cell_pdp.h"

static LCK_GRP_DECLARE(pdp_lck_grp, "hakios.pdp");
static LCK_MTX_DECLARE(pdp_lock, &pdp_lck_grp);

/* the boot's budget through pdp_ip0, both ways; past it everything is dropped */
static bool
pdp_over_budget(struct cell_pdp *pdp, uint32_t n)
{
	if (pdp->in_bytes + pdp->out_bytes + n <= (uint64_t)pdp->budget_kb * 1024) {
		return false;
	}
	if (!pdp->capped) {
		pdp->capped = true;
		say("%s: pdp_ip0: the boot's budget of %u KB is used up (%s): everything is dropped from now on\n", pdp->who, pdp->budget_kb,
		    pdp->budget_arg);
	}
	return true;
}

static errno_t
pdp_output(ifnet_t ifp, mbuf_t m)
{
	struct cell_pdp *pdp = ifnet_softc(ifp);
	size_t n = mbuf_pkthdr_len(m);
	uint16_t next;

	lck_mtx_lock(&pdp_lock);
	next = (uint16_t)((pdp->tail + 1) % PDP_QUEUE);
	if (n < 20 || n > PDP_PACKET_MAX || next == pdp->head || mbuf_copydata(m, 0, n, pdp->pkt[pdp->tail]) != 0) {
		pdp->dropped_out++;
		lck_mtx_unlock(&pdp_lock);
		ifnet_stat_increment_out(ifp, 0, 0, 1);
		mbuf_freem(m);
		return 0;
	}
	pdp->len[pdp->tail] = (uint16_t)n;
	pdp->tail = next;
	lck_mtx_unlock(&pdp_lock);
	ifnet_stat_increment_out(ifp, 1, (u_int32_t)n, 0);
	mbuf_freem(m);
	return 0;
}

void
hakios_cell_pdp_drain(struct cell_pdp *pdp)
{
	static uint8_t b[PDP_PACKET_MAX];

	for (;;) {
		uint16_t n;

		lck_mtx_lock(&pdp_lock);
		if (pdp->head == pdp->tail) {
			lck_mtx_unlock(&pdp_lock);
			return;
		}
		n = pdp->len[pdp->head];
		memcpy(b, pdp->pkt[pdp->head], n);
		pdp->head = (uint16_t)((pdp->head + 1) % PDP_QUEUE);
		lck_mtx_unlock(&pdp_lock);
		if ((b[0] >> 4) != 4 || pdp->user_off || pdp_over_budget(pdp, n) || !pdp->send(b, n)) {
			pdp->dropped_out++;
		} else {
			pdp->out++;
			pdp->out_bytes += n;
		}
		bzero(b, n);
	}
}

void
hakios_cell_pdp_input(struct cell_pdp *pdp, const uint8_t *p, uint32_t n)
{
	struct ifnet_stat_increment_param st;
	unsigned int chunks = 1;
	mbuf_t m = NULL;

	if (pdp->ifp == NULL || pdp->user_off || n == 0 || n > PDP_PACKET_MAX || pdp_over_budget(pdp, n) ||
	    mbuf_allocpacket(MBUF_DONTWAIT, n, &chunks, &m) != 0) {
		pdp->dropped_in++;
		return;
	}
	if (mbuf_copyback(m, 0, n, p, MBUF_DONTWAIT) != 0) {
		mbuf_freem(m);
		pdp->dropped_in++;
		return;
	}
	mbuf_pkthdr_setrcvif(m, pdp->ifp);
	mbuf_pkthdr_setheader(m, mbuf_data(m));
	bzero(&st, sizeof(st));
	st.packets_in = 1;
	st.bytes_in = n;
	pdp->in++;
	pdp->in_bytes += n;
	ifnet_input(pdp->ifp, m, &st);
}

static errno_t
pdp_demux(__unused ifnet_t ifp, __unused mbuf_t m, __unused char *frame_header, protocol_family_t *protocol)
{
	*protocol = PF_INET;
	return 0;
}

static errno_t
pdp_add_proto(__unused ifnet_t ifp, protocol_family_t protocol, __unused const struct ifnet_demux_desc *d,
    __unused u_int32_t n)
{
	return protocol == PF_INET ? 0 : ENOPROTOOPT;
}

static errno_t
pdp_del_proto(__unused ifnet_t ifp, __unused protocol_family_t protocol)
{
	return 0;
}

static errno_t
pdp_ioctl(ifnet_t ifp, u_long command, __unused void *data)
{
	switch (command) {
	case SIOCSIFADDR:
	case SIOCAIFADDR:
	case SIOCSIFDSTADDR:
		ifnet_set_flags(ifp, IFF_UP | IFF_RUNNING, IFF_UP | IFF_RUNNING);
		return 0;
	case SIOCSIFFLAGS:
		ifnet_set_flags(ifp, (ifnet_flags(ifp) & IFF_UP) ? IFF_RUNNING : 0, IFF_RUNNING);
		return 0;
	case SIOCADDMULTI:
	case SIOCDELMULTI:
		return 0;
	default:
		return EOPNOTSUPP;
	}
}

static errno_t
pdp_proto_input(__unused ifnet_t ifp, protocol_family_t protocol, mbuf_t m, __unused char *header)
{
	if (proto_input(protocol, m) != 0) {
		mbuf_freem(m);
	}
	return 0;
}

static errno_t
pdp_proto_pre_output(__unused ifnet_t ifp, protocol_family_t protocol, __unused mbuf_t *m,
    __unused const struct sockaddr *dest, __unused void *route, char *frame_type, __unused char *link_layer_dest)
{
	*(protocol_family_t *)(void *)frame_type = protocol;
	return 0;
}

bool
hakios_cell_pdp_attach(struct cell_pdp *pdp, const uint8_t address[4], bool route)
{
	struct ifnet_init_eparams init = {
		.ver = IFNET_INIT_CURRENT_VERSION,
		.len = sizeof(init),
		.flags = IFNET_INIT_LEGACY | IFNET_INIT_NX_NOAUTO,
		.uniqueid = "hakios-pdp0",
		.uniqueid_len = 11,
		.name = "pdp_ip",
		.unit = 0,
		.family = IFNET_FAMILY_CELLULAR,
		.type = IFT_CELLULAR,
		.output = pdp_output,
		.demux = pdp_demux,
		.add_proto = pdp_add_proto,
		.del_proto = pdp_del_proto,
		.ioctl = pdp_ioctl,
		.softc = pdp,
	};
	struct ifnet_attach_proto_param proto;
	struct in_aliasreq ifra;
	socket_t so = NULL;
	ifnet_t ifp = NULL;
	errno_t e;

	if (pdp->ifp == NULL) {
		if ((e = ifnet_allocate_extended(&init, &ifp)) != 0) {
			say("%s: pdp_ip0 cannot be made: error %d\n", pdp->who, e);
			return false;
		}
		ifnet_set_mtu(ifp, PDP_MTU);
		ifnet_set_flags(ifp, IFF_POINTOPOINT | IFF_MULTICAST | IFF_NOARP, 0xffff);
		ifnet_set_hdrlen(ifp, 0);
		ifnet_set_addrlen(ifp, 0);
		ifnet_set_baudrate(ifp, 50 * 1000 * 1000);
		if ((e = ifnet_attach(ifp, NULL)) != 0) {
			say("%s: pdp_ip0 cannot be attached: error %d\n", pdp->who, e);
			ifnet_release(ifp);
			return false;
		}
		bzero(&proto, sizeof(proto));
		proto.input = pdp_proto_input;
		proto.pre_output = pdp_proto_pre_output;
		if ((e = ifnet_attach_protocol(ifp, PF_INET, &proto)) != 0) {
			say("%s: pdp_ip0: IPv4 cannot be attached: error %d\n", pdp->who, e);
		}
		pdp->ifp = ifp;
		say("%s: pdp_ip0 attached (IPv4, point to point, MTU %u): the data context %u's packets go through it\n", pdp->who, PDP_MTU,
		    pdp->context);
	}
	if (!pdp->addressed && sock_socket(PF_INET, SOCK_DGRAM, 0, NULL, NULL, &so) == 0) {
		struct sockaddr_in *a = (struct sockaddr_in *)&ifra.ifra_addr;
		struct sockaddr_in *d = (struct sockaddr_in *)&ifra.ifra_broadaddr;
		struct sockaddr_in *m = (struct sockaddr_in *)&ifra.ifra_mask;

		bzero(&ifra, sizeof(ifra));
		strlcpy(ifra.ifra_name, "pdp_ip0", sizeof(ifra.ifra_name));
		a->sin_len = d->sin_len = m->sin_len = sizeof(struct sockaddr_in);
		a->sin_family = d->sin_family = m->sin_family = AF_INET;
		memcpy(&a->sin_addr, address, 4);
		memcpy(&d->sin_addr, address, 4);       /* point to point: the peer as the modem gives it, its own address */
		m->sin_addr.s_addr = 0xffffffffu;
		e = sock_ioctl(so, SIOCAIFADDR, &ifra);
		pdp->addressed = e == 0;
		memcpy(pdp->address, address, 4);
		say("%s: pdp_ip0: the context's IPv4 address (first octet %u; the rest not logged) put on it: %s (%d)\n", pdp->who, address[0],
		    e == 0 ? "done" : "FAILED", e);
		sock_close(so);
		so = NULL;
	}
	if (pdp->addressed && route && !pdp->routed && sock_socket(PF_ROUTE, SOCK_RAW, AF_INET, NULL, NULL, &so) == 0) {
		struct {
			struct rt_msghdr h;
			struct sockaddr_in dst;
			struct sockaddr_dl gw;
			struct sockaddr_in mask;
		} msg;
		struct iovec iov = { &msg, sizeof(msg) };
		struct msghdr mh;
		size_t sent = 0;

		bzero(&msg, sizeof(msg));
		msg.h.rtm_msglen = sizeof(msg);
		msg.h.rtm_version = RTM_VERSION;
		msg.h.rtm_type = RTM_ADD;
		msg.h.rtm_flags = RTF_UP | RTF_STATIC;
		msg.h.rtm_addrs = RTA_DST | RTA_GATEWAY | RTA_NETMASK;
		msg.h.rtm_seq = 1;
		msg.dst.sin_len = msg.mask.sin_len = sizeof(struct sockaddr_in);
		msg.dst.sin_family = msg.mask.sin_family = AF_INET;
		msg.gw.sdl_len = sizeof(msg.gw);
		msg.gw.sdl_family = AF_LINK;
		msg.gw.sdl_index = (u_short)ifnet_index(pdp->ifp);
		msg.gw.sdl_type = IFT_CELLULAR;
		bzero(&mh, sizeof(mh));
		mh.msg_iov = &iov;
		mh.msg_iovlen = 1;
		e = sock_send(so, &mh, 0, &sent);
		pdp->routed = e == 0;
		say("%s: pdp_ip0: an IPv4 default route through it: %s (%d)\n", pdp->who, e == 0 ? "added" :
		    e == EEXIST ? "there is one already (Wi-Fi's?): none added" : "FAILED", e);
		sock_close(so);
	}
	return true;
}

void
hakios_cell_pdp_detach(struct cell_pdp *pdp)
{
	struct ifreq ifr;
	struct sockaddr_in *a = (struct sockaddr_in *)&ifr.ifr_addr;
	socket_t so = NULL;
	errno_t e;

	lck_mtx_lock(&pdp_lock);
	pdp->head = pdp->tail;
	lck_mtx_unlock(&pdp_lock);
	if (!pdp->addressed || sock_socket(PF_INET, SOCK_DGRAM, 0, NULL, NULL, &so) != 0) {
		return;
	}
	bzero(&ifr, sizeof(ifr));
	strlcpy(ifr.ifr_name, "pdp_ip0", sizeof(ifr.ifr_name));
	a->sin_len = sizeof(*a);
	a->sin_family = AF_INET;
	memcpy(&a->sin_addr, pdp->address, 4);
	e = sock_ioctl(so, SIOCDIFADDR, &ifr);
	sock_close(so);
	bzero(pdp->address, 4);
	pdp->addressed = pdp->routed = false;
	say("%s: pdp_ip0: the context's address taken off: %s (%d)\n", pdp->who, e == 0 ? "done" : "FAILED", e);
}
