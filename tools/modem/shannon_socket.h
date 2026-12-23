// SPDX-License-Identifier: MIT-0
/*
 * Part of tools/modem/shannon_test.c: the kernel's sockets as pdp_ip0 uses them, for its address: the last request and the
 * IPv4 address in it. There is no socket unless a check asks for one.
 */
struct ifreq { char ifr_name[16]; struct sockaddr ifr_addr; };
#ifndef SIOCDIFADDR
#define SIOCDIFADDR 0x1019
#endif

static struct {
	bool there;
	unsigned opened, closed;
	unsigned long request;
	uint8_t address[4];
} sockets;

static errno_t
sock_socket(int a, int b, int c, void *d, void *e, socket_t *s)
{
	(void)a; (void)b; (void)c; (void)d; (void)e; (void)s;
	sockets.opened += sockets.there;
	return sockets.there ? 0 : EPERM;
}

static errno_t
sock_ioctl(socket_t s, unsigned long c, void *a)
{
	(void)s;
	sockets.request = c;
	/* (behind the interface's name in both requests that carry one) */
	memcpy(sockets.address, (uint8_t *)a + 16 + 4, 4);
	return strcmp(a, "pdp_ip0") == 0 ? 0 : ENXIO;
}

static void sock_close(socket_t s) { (void)s; sockets.closed++; }
static errno_t sock_send(socket_t s, const struct msghdr *m, int f, size_t *n) { (void)s; (void)m; (void)f; (void)n; return 0; }
