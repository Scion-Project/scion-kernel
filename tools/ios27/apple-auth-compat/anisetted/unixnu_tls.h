/*
 * unixnu_tls.h -- Standalone MbedTLS 3.6.x TLS client for unixnu-anisetted.
 *
 * Verifies Apple HTTPS endpoints against the embedded public Apple + DigiCert
 * root CA bundle (unixnu_root_cas.h, generated from apple-services/apple-roots.pem)
 * without calling Security.framework / SecureTransport / com.apple.trustd XPC.
 * This allows unixnu-anisetted to provision ADI from inside launchd's System
 * session on iOS 27 where user/foreground XPC services (trustd) are unreachable.
 */
#ifndef UNIXNU_TLS_H
#define UNIXNU_TLS_H

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>

#include "unixnu_root_cas.h"

struct unixnu_tls_conn {
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config conf;
	int fd;
};

static pthread_once_t g_unixnu_tls_once = PTHREAD_ONCE_INIT;
static mbedtls_x509_crt g_unixnu_ca_chain;
static int g_unixnu_tls_init_rc = -1;

static void
unixnu_tls_global_init_impl(void)
{
	psa_status_t pst = psa_crypto_init();
	if (pst != PSA_SUCCESS) {
		g_unixnu_tls_init_rc = (int)pst;
		return;
	}
	mbedtls_x509_crt_init(&g_unixnu_ca_chain);
	/* mbedtls_x509_crt_parse requires buflen to include the trailing NUL for PEM. */
	int rc = mbedtls_x509_crt_parse(
	    &g_unixnu_ca_chain,
	    (const unsigned char *)kUnixnuRootCasPem,
	    sizeof(kUnixnuRootCasPem));
	g_unixnu_tls_init_rc = (rc >= 0) ? 0 : rc;
}

static int
unixnu_tls_rng(void *ctx, unsigned char *buf, size_t len)
{
	(void)ctx;
	arc4random_buf(buf, len);
	return 0;
}

static int
unixnu_tls_bio_send(void *ctx, const unsigned char *buf, size_t len)
{
	int fd = *(const int *)ctx;
	for (;;) {
		ssize_t n = send(fd, buf, len, 0);
		if (n >= 0) {
			return (int)n;
		}
		if (errno == EINTR) {
			continue;
		}
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return MBEDTLS_ERR_SSL_WANT_WRITE;
		}
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
}

static int
unixnu_tls_bio_recv(void *ctx, unsigned char *buf, size_t len)
{
	int fd = *(const int *)ctx;
	for (;;) {
		ssize_t n = recv(fd, buf, len, 0);
		if (n > 0) {
			return (int)n;
		}
		if (n == 0) {
			return 0;
		}
		if (errno == EINTR) {
			continue;
		}
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			/* Socket uses SO_RCVTIMEO; treat hard timeout as read error so callers never spin. */
			return MBEDTLS_ERR_SSL_TIMEOUT;
		}
		return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
	}
}

static void
unixnu_tls_close(struct unixnu_tls_conn *conn)
{
	if (conn == NULL) {
		return;
	}
	(void)mbedtls_ssl_close_notify(&conn->ssl);
	mbedtls_ssl_free(&conn->ssl);
	mbedtls_ssl_config_free(&conn->conf);
	free(conn);
}

static struct unixnu_tls_conn *
unixnu_tls_connect(int fd, const char *hostname, int *err_out)
{
	if (err_out != NULL) {
		*err_out = 0;
	}
	pthread_once(&g_unixnu_tls_once, unixnu_tls_global_init_impl);
	if (g_unixnu_tls_init_rc != 0) {
		if (err_out != NULL) {
			*err_out = g_unixnu_tls_init_rc;
		}
		return NULL;
	}

	struct unixnu_tls_conn *conn = (struct unixnu_tls_conn *)calloc(1, sizeof(*conn));
	if (conn == NULL) {
		if (err_out != NULL) {
			*err_out = -1;
		}
		return NULL;
	}
	conn->fd = fd;
	mbedtls_ssl_init(&conn->ssl);
	mbedtls_ssl_config_init(&conn->conf);

	int rc = mbedtls_ssl_config_defaults(
	    &conn->conf,
	    MBEDTLS_SSL_IS_CLIENT,
	    MBEDTLS_SSL_TRANSPORT_STREAM,
	    MBEDTLS_SSL_PRESET_DEFAULT);
	if (rc != 0) {
		goto fail;
	}
	mbedtls_ssl_conf_min_tls_version(&conn->conf, MBEDTLS_SSL_VERSION_TLS1_2);
	mbedtls_ssl_conf_authmode(&conn->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
	mbedtls_ssl_conf_ca_chain(&conn->conf, &g_unixnu_ca_chain, NULL);
	mbedtls_ssl_conf_rng(&conn->conf, unixnu_tls_rng, NULL);

	rc = mbedtls_ssl_setup(&conn->ssl, &conn->conf);
	if (rc != 0) {
		goto fail;
	}
	rc = mbedtls_ssl_set_hostname(&conn->ssl, hostname);
	if (rc != 0) {
		goto fail;
	}
	mbedtls_ssl_set_bio(&conn->ssl, &conn->fd, unixnu_tls_bio_send, unixnu_tls_bio_recv, NULL);

	while ((rc = mbedtls_ssl_handshake(&conn->ssl)) != 0) {
		if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
			continue;
		}
		goto fail;
	}
	return conn;

fail:
	if (err_out != NULL) {
		*err_out = rc;
	}
	mbedtls_ssl_free(&conn->ssl);
	mbedtls_ssl_config_free(&conn->conf);
	free(conn);
	return NULL;
}

static bool
unixnu_tls_write_all(struct unixnu_tls_conn *conn, const void *data, size_t len)
{
	const unsigned char *p = (const unsigned char *)data;
	size_t off = 0;
	while (off < len) {
		int n = mbedtls_ssl_write(&conn->ssl, p + off, len - off);
		if (n > 0) {
			off += (size_t)n;
			continue;
		}
		if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) {
			continue;
		}
		return false;
	}
	return true;
}

static int
unixnu_tls_read(struct unixnu_tls_conn *conn, void *buf, size_t cap)
{
	for (;;) {
		int n = mbedtls_ssl_read(&conn->ssl, (unsigned char *)buf, cap);
		if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE ||
		    n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
			continue;
		}
		return n;
	}
}

#endif /* UNIXNU_TLS_H */
