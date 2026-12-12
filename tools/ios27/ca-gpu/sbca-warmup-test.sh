#!/bin/sh
# Host check for userland/src/sbca_warmup.h under Address and UndefinedBehaviour sanitizers:
# sbwarm default/unrelated args leave MetalContext::warmup_shaders alone; sbwarm=1 runs it
# asynchronously on sbca.ca-warmup; sbwarm=2 skips it without background mutation.
# usage: tools/ios27/ca-gpu/sbca-warmup-test.sh
set -e
cd "$(dirname "$0")/../../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/dispatch"
cat > "$tmp/dispatch/dispatch.h" <<'H'
#ifndef MOCK_DISPATCH_H
#define MOCK_DISPATCH_H
#define DISPATCH_QUEUE_SERIAL NULL
#define QOS_CLASS_USER_INITIATED 0x19
typedef void *dispatch_queue_t;
typedef void *dispatch_queue_attr_t;
typedef long dispatch_once_t;
typedef void (*dispatch_function_t)(void *);

static int mock_dispatch_once_calls;
static int mock_dispatch_async_calls;
static const char *mock_dispatch_queue_label;
static unsigned int mock_dispatch_qos;
static dispatch_function_t mock_dispatch_pending_fn;
static void *mock_dispatch_pending_arg;

static inline dispatch_queue_attr_t
dispatch_queue_attr_make_with_qos_class(dispatch_queue_attr_t attr, unsigned int qos, int rel)
{
	(void)attr;
	(void)rel;
	mock_dispatch_qos = qos;
	return (dispatch_queue_attr_t)1;
}

static inline dispatch_queue_t
dispatch_queue_create(const char *label, dispatch_queue_attr_t attr)
{
	(void)attr;
	mock_dispatch_queue_label = label;
	return (dispatch_queue_t)1;
}

static inline void
dispatch_once_f(dispatch_once_t *pred, void *ctx, dispatch_function_t fn)
{
	if (!*pred) {
		*pred = 1;
		mock_dispatch_once_calls++;
		fn(ctx);
	}
}

static inline void
dispatch_async_f(dispatch_queue_t queue, void *ctx, dispatch_function_t fn)
{
	(void)queue;
	mock_dispatch_async_calls++;
	mock_dispatch_pending_fn = fn;
	mock_dispatch_pending_arg = ctx;
}
#endif
H

${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror \
	-fsanitize=address,undefined -fno-sanitize-recover=all \
	-I"$tmp" tools/ios27/ca-gpu/sbca_warmup_test.c -o "$tmp/sbca_warmup_test"

for c in default zero prefix suffix badslot warm1 warm2; do
	"$tmp/sbca_warmup_test" "$c"
done
echo "sbca_warmup_test: all 7 cases passed (ASan+UBSan)"
