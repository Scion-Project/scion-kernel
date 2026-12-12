/*
 * sbca_warmup.h: CoreAnimation's shader warm-up off backboardd's main thread (included by sbca.c, backboardd only).
 *
 * The cause (upstream oosexgang/hakios-xnu-kernel 236d342, iOS 27.2.1 24B156, the S9's build): +[CAWindowServer
 * serverWithOptions:] makes CoreAnimation's renderer (AccelServer::renderer()), whose CA::OGL::MetalContext::warmup_shaders
 * queues its Metal pipelines on the pipeline queue and waits for them all; only after that does backboardd's
 * StartWindowServer let other processes see the displays. Here the pipelines are translated by the Metal plug-in, which
 * takes seconds (tens of seconds on a cold shader cache), and a process that asks +[CADisplay displays] meanwhile is
 * answered 0xfb294002 and aborts in query_displays ("Unable to query displays from server (-81182718)"). On the S9 that is
 * chronod once a boot: SIGABRT from QuartzCore under a UIKit class's +initialize, 0xfb294002 in its registers (phone 1,
 * 9 Dec 2026, every boot).
 *
 * The warm-up is a virtual function whose base (CA::OGL::Context's) does nothing, and its pipelines are built on the
 * pipeline queue as CoreAnimation builds any other asynchronously: the MetalContext table's entry is sent to a serial
 * queue of its own, where a thread waits for the pipelines instead of the main thread. Left alone unless the entry holds
 * this build's function (QC_METAL_WARMUP_SLOT / QC_METAL_WARMUP_SHADERS in tools/ios27/builds/<BUILD>-sbca.txt, checked
 * by sbca_table.py verify), and unless sbwarm=1 is on the boot line (off by default until a phone boot has shown it).
 *
 * sbwarm=1  CoreAnimation's shader warm-up waits on a queue of its own, not on backboardd's main thread (off by default)
 * sbwarm=2  skip CoreAnimation's shader warm-up cleanly (off by default; avoids concurrent MetalContext mutation)
 */
#ifndef _SBCA_WARMUP_H_
#define _SBCA_WARMUP_H_
#if defined(QC_METAL_WARMUP_SLOT) && defined(QC_METAL_WARMUP_SHADERS)
#include <dispatch/dispatch.h>
#include <stdlib.h>
#include <time.h>

static void (*warmup_original)(void *context, bool flag);

struct sbca_warmup_job {
	void *context;
	bool flag;
};

static void
warmup_run_job(void *arg)
{
	struct sbca_warmup_job *job = (struct sbca_warmup_job *)arg;
	uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);

	if (warmup_original) {
		warmup_original(job->context, job->flag);
	}
	say("sbca: sbwarm=1: CoreAnimation's shader warm-up done in %.2f s\n",
	    (double)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 1e9);
	free(job);
}

static void
warmup_init_queue(void *ctx)
{
	dispatch_queue_t *q = (dispatch_queue_t *)ctx;

	*q = dispatch_queue_create("sbca.ca-warmup",
	    dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
}

static void
warmup_in_the_background(void *context, bool flag)
{
	static dispatch_queue_t queue;
	static dispatch_once_t once;
	struct sbca_warmup_job *job;

	dispatch_once_f(&once, &queue, warmup_init_queue);
	say("sbca: sbwarm=1: CoreAnimation's shader warm-up goes on off the window server's main thread\n");
	job = (struct sbca_warmup_job *)malloc(sizeof(*job));
	if (!job || !queue) {
		free(job);
		if (warmup_original) {
			warmup_original(context, flag);
		}
		return;
	}
	job->context = context;
	job->flag = flag;
	dispatch_async_f(queue, job, warmup_run_job);
}

static void
warmup_skip(void *context, bool flag)
{
	static int said;

	(void)context;
	(void)flag;
	if (!said) {
		said = 1;
		say("sbca: sbwarm=2: CoreAnimation's shader warm-up skipped\n");
	}
}

static void
warmup_off_the_main_thread(void)
{
	void *replacement = NULL;

	if (scion_boot_arg_is("sbwarm", "1")) {
		replacement = (void *)warmup_in_the_background;
	} else if (scion_boot_arg_is("sbwarm", "2")) {
		replacement = (void *)warmup_skip;
	} else {
		return;
	}
	warmup_original = (void (*)(void *, bool))replace_virtual("MetalContext::warmup_shaders", QC_METAL_WARMUP_SLOT,
	    QC_METAL_WARMUP_SHADERS, replacement);
}
#else
static void
warmup_off_the_main_thread(void)
{
}
#endif
#endif /* _SBCA_WARMUP_H_ */
