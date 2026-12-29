#!/bin/sh
# Host check for userland/src/sbca_warmup.h under Address and UndefinedBehaviour sanitizers:
# with no sbwarm= (or sbwarm=2, or any other value) MetalContext::warmup_shaders is skipped; sbwarm=0 leaves it
# alone; sbwarm=1 runs it asynchronously on sbca.ca-warmup. Broken copies of the header must fail.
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

cases="default zero prefix suffix badslot warm1 warm2"

# build <header dir> <binary>: the test against the header found in <header dir>
build() {
	mkdir -p "$1/userland/src" "$1/tools/ios27/ca-gpu"
	[ -f "$1/userland/src/sbca_warmup.h" ] || cp userland/src/sbca_warmup.h "$1/userland/src/"
	cp userland/src/scion_bootline.h "$1/userland/src/"
	cp tools/ios27/ca-gpu/sbca_warmup_test.c "$1/tools/ios27/ca-gpu/"
	${CC:-cc} -std=c99 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Werror \
		-fsanitize=address,undefined -fno-sanitize-recover=all \
		-I"$tmp" "$1/tools/ios27/ca-gpu/sbca_warmup_test.c" -o "$2"
}

build "$tmp/good" "$tmp/sbca_warmup_test"
for c in $cases; do
	"$tmp/sbca_warmup_test" "$c"
done

# each broken copy of the header must fail at least one case
n=0
for broken in \
	's/scion_boot_arg_is("sbwarm", "0")/scion_boot_arg_is("sbwarm", "9")/' \
	's/replacement = (void \*)warmup_skip;/return;/' \
	's/replacement = (void \*)warmup_in_the_background;/replacement = (void *)warmup_skip;/' \
	's/dispatch_async_f(queue, job, warmup_run_job);/warmup_run_job(job);/' \
	's/(void)flag;/(void)flag; if (warmup_original) warmup_original(context, flag);/'; do
	n=$((n + 1))
	d="$tmp/broken$n"
	mkdir -p "$d/userland/src"
	sed "$broken" userland/src/sbca_warmup.h > "$d/userland/src/sbca_warmup.h"
	if cmp -s userland/src/sbca_warmup.h "$d/userland/src/sbca_warmup.h"; then
		echo "broken copy $n ($broken) changed nothing" >&2
		exit 1
	fi
	build "$d" "$d/t" 2>/dev/null || { echo "broken copy $n does not build" >&2; exit 1; }
	failed=0
	for c in $cases; do
		timeout 60 "$d/t" "$c" >/dev/null 2>&1 || failed=1
	done
	if [ "$failed" = 0 ]; then
		echo "broken copy $n ($broken) passed every case" >&2
		exit 1
	fi
done
echo "sbca_warmup_test: all 7 cases passed (ASan+UBSan); $n broken copies of the header fail"
