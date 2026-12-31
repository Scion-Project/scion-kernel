// SPDX-License-Identifier: MIT-0
/*
 * Part of tools/modem/shannon_test.c: the kernel's sysctl calls as the driver's handlers use them. What a handler writes
 * out lands in the request's own buffer.
 */
struct sysctl_oid;
struct sysctl_req { user_addr_t newptr; char out[256]; size_t outlen; };
#define SYSCTL_HANDLER_ARGS (__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
#define SYSCTL_DECL(n) extern int hk_sysctl_decl_##n
#define SYSCTL_NODE(...) extern int hk_sysctl_node
#define SYSCTL_INT(...) extern int hk_sysctl_int
#define SYSCTL_PROC(...) extern int hk_sysctl_proc

static int
SYSCTL_OUT(struct sysctl_req *r, const void *p, size_t n)
{
	if (n > sizeof(r->out)) {
		return ENOMEM;
	}
	memcpy(r->out, p, n);
	r->outlen = n;
	return 0;
}
/* named by handlers this test does not run; clang refuses to build without them (gcc only warned) */
static int sysctl_handle_int(void *o, void *v, int n, struct sysctl_req *r) { (void)o; (void)v; (void)n; (void)r; return ENOTSUP; }
static int sysctl_handle_quad(void *o, void *v, int n, struct sysctl_req *r) { (void)o; (void)v; (void)n; (void)r; return ENOTSUP; }
static int sysctl_handle_string(void *o, void *v, int n, struct sysctl_req *r) { (void)o; (void)v; (void)n; (void)r; return ENOTSUP; }
