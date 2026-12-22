/*
 * hakios.ufs.c: the storage driver's start: boot arguments, the loader's page found, the mode chosen and started, the variables saved on the way out.
 */
#include "hakios.ufs_internal.h"

_Static_assert(__builtin_offsetof(struct loader_block, ask) == 128,
    "the loader's page must stay the size it was: what is before ask has to fit in its padding");
volatile struct loader_block *ufs_page;
uint8_t *ufs_buffer;             /* the loader's data buffer: filled by it for a read, here for a write */
uint32_t ufs_buffer_size, ufs_parts, ufs_seq;
int ufs_bmajor = -1, ufs_cmajor = -1;
bool ufs_ready, ufs_dead;
uint64_t ufs_requests, ufs_errors, ufs_bytes, ufs_wait_us;
uint64_t ufs_copy_us;                    /* copying out of the loader's buffer */
uint8_t ufs_lun[BLOCK_MAX_PARTS];         /* 0xff: not known, read through the loader */
uint64_t ufs_lun_offset[BLOCK_MAX_PARTS];
bool ufs_native_mapped;
uint32_t ufs_native_luns;                /* how many units are mapped (LUN 0..n-1) */
volatile bool ufs_native_on;
uint64_t ufs_native_fallbacks, ufs_mailbox_refused;
bool ufs_nufs;                           /* ufs=3 asked for */
volatile bool ufs_nufs_on;               /* switched: this kernel's own driver has the controller */
bool ufs_nufs_ro;                        /* ufs_native_ro=1 */
uint64_t ufs_nufs_unmapped, ufs_nufs_verify_bad;
struct nufs_summary nufs_sum;
bool ufs_own;
int ufs_own_write_part = -1;             /* the partition ufs_native_write= names (or the first of ufs_native_allow='s); -1: none */
bool ufs_native_ro_present;
uint32_t ufs_native_ro_value;
bool ufs_filevol_selected;
LCK_GRP_DECLARE(ufs_lck_grp, "hakios-ufs");
LCK_MTX_DECLARE(ufs_lock, &ufs_lck_grp);
LCK_MTX_DECLARE(ufs_write_mtx, &ufs_lck_grp);
static volatile int ufs_var_save = VAR_SAVE_NONE;
int ufs_var_busy_pid;
int ufs_write_part = -1;
uint64_t ufs_write_first = UFS_WRITE_FIRST;     /* its first block a write may reach: darwin's, or 0 (USERDATA) */
uint64_t ufs_write_boot_blocks;
uint32_t ufs_write_boot_bs;
uint64_t ufs_writes, ufs_write_bytes, ufs_write_errors, ufs_write_refused;
uint32_t ufs_data_bsize = 4096;
bool ufs_data_used;                      /* opened for writing this run: the packed store is not */
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_requests, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_requests,
    "requests the phone's storage has answered through the loader");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_errors, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_errors,
    "requests the phone's storage has refused or not answered");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_bytes, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_bytes,
    "bytes read from the phone's storage");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_wait_us, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_wait_us,
    "microseconds spent waiting for core 0's answers");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_copy_us, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_copy_us,
    "microseconds spent copying out of the loader's buffer");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_writes, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_writes,
    "requests written into darwin and read back by the loader");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_write_bytes, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_write_bytes,
    "bytes written into darwin");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_write_errors, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_write_errors,
    "writes the loader refused or did not finish");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_write_refused, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_write_refused,
    "writes refused here: not darwin, or not past what the build writes");
static int
ufs_sysctl_var_save(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int value = ufs_var_save, error;

	error = sysctl_io_number(req, value, sizeof(value), &value, NULL);
	if (error != 0 || req->newptr == 0) {
		return error;
	}
	if (value == VAR_SAVE_IDLE && ufs_var_save != VAR_SAVE_WANTED) {
		ufs_var_save = VAR_SAVE_IDLE;           /* a saver is there; it is the one that will be asked */
	} else if (value == VAR_SAVE_DONE && ufs_var_save == VAR_SAVE_WANTED) {
		ufs_var_save = VAR_SAVE_DONE;           /* and it has finished: the way out may go on */
	} else if (value == VAR_SAVE_NONE) {
		ufs_var_save = VAR_SAVE_NONE;
	} else {
		return EINVAL;
	}
	return 0;
}

SYSCTL_PROC(_kern_hakios, OID_AUTO, var_save, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    ufs_sysctl_var_save, "I", "the data volume's saver: 1 registers, 2 is the kernel asking, 3 is done");

/* The claim on the store: 1 takes it, 0 gives it back; reading says which process holds it. */
int
ufs_sysctl_var_busy(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int value = ufs_var_busy_pid, error, me = proc_selfpid();

	error = sysctl_io_number(req, value, sizeof(value), &value, NULL);
	if (error != 0 || req->newptr == 0) {
		return error;
	}
	lck_mtx_lock(&ufs_write_mtx);
	if (value == 1 && ufs_data_used) {
		error = EBUSY;          /* the data volume is mounted from darwin this run: no packed store into it */
	} else if (value == 1) {
		if (ufs_var_busy_pid != 0 && ufs_var_busy_pid != me) {
			proc_t held = proc_find(ufs_var_busy_pid);

			if (held != NULL) {
				proc_rele(held);
				lck_mtx_unlock(&ufs_write_mtx);
				return EBUSY;   /* another saver has it and is alive: one at a time */
			}
			printf("var_store: the claim on the store was left by process %d, which is gone\n",
			    ufs_var_busy_pid);
		}
		ufs_var_busy_pid = me;
	} else if (value == 0) {
		if (ufs_var_busy_pid == me || ufs_var_busy_pid == 0) {
			ufs_var_busy_pid = 0;
		} else {
			error = EPERM;
		}
	} else {
		error = EINVAL;
	}
	lck_mtx_unlock(&ufs_write_mtx);
	return error;
}

const struct bdevsw ufs_bdevsw = {
	.d_open     = ufs_open,
	.d_close    = ufs_close,
	.d_strategy = ufs_strategy,
	.d_ioctl    = ufs_ioctl,
	.d_dump     = eno_dump,
	.d_psize    = ufs_psize,
	.d_type     = D_DISK,
};

const struct cdevsw ufs_cdevsw = {
	.d_open       = ufs_copen,
	.d_close      = ufs_cclose,
	.d_read       = ufs_cread,
	.d_write      = ufs_cwrite,
	.d_ioctl      = ufs_ioctl,
	.d_stop       = eno_stop,
	.d_reset      = eno_reset,
	.d_ttys       = NULL,
	.d_select     = eno_select,
	.d_mmap       = eno_mmap,
	.d_strategy   = eno_strat,
	.d_reserved_1 = eno_getc,
	.d_reserved_2 = eno_putc,
	.d_type       = D_DISK,
};

/*
 * The summary for the rest of the kernel (the USB console's poll, loader_return). On FRANKEL the fork builds this file
 * and hakios.ufshc.c alone with -Dhakios_ufs_summary=hakios_ufs_summary_frankel (starlte_usbcon.c has a no-op of that
 * name), so the driver's other files call ufs_summary() and never this name.
 */
void
hakios_ufs_summary(const char *when, int how)
{
	ufs_summary(when, how);
}

/*
 * The orderly end of a run, from osfmk/arm64/loader_return.c, in the thread that is about to hand
 * control back: ask the saver for the data volume and wait for it, so that a run need not have
 * been told to save. Bounded, and only when a saver registered -- the loader goes on feeding the
 * watchdog for a minute past the run's own budget, and the host waits a hundred seconds past it,
 * so twenty seconds here is well inside both. Nothing else of the way out has happened yet: the
 * GPU, the DSPs and this kernel's transfer list are still as the run had them.
 */
void
hakios_var_save_on_return(void)
{
	uint32_t ms = VAR_SAVE_MS;
	uint64_t waited = 0;

	ufs_summary("the run is ending", HAKIOS_UFS_SAY_LOG | HAKIOS_UFS_SAY_PRINTF | HAKIOS_UFS_SAY_NUFS_ONLY);

	/*
	 * The data volume mounted (/dev/ufs_NAME_data opened for writing): what HFS Plus still holds in memory goes
	 * into the flash before the run hands back, as a shutdown's sync would -- bounded by the kernel's own
	 * sync_timeout_seconds, and whatever it did not reach the journal makes whole at the next mount.
	 */
	if (ufs_ready && ufs_write_part >= 0 && ufs_data_used) {
		int e;

		printf("ufs: the run is ending: the file systems synced, the data volume's last writes into %s\n",
		    (const char *)ufs_page->part[ufs_write_part].name);
		e = sync_internal();
		printf("ufs: synced (%d); %llu writes, %llu MB this run\n", e, ufs_writes, ufs_write_bytes >> 20);
	}
	if (!ufs_ready || ufs_write_part < 0 || ufs_var_save != VAR_SAVE_IDLE) {
		return;
	}
	PE_parse_boot_argn("var_save_ms", &ms, sizeof(ms));
	printf("var_store: the run is ending: the data volume is asked for\n");
	ufs_var_save = VAR_SAVE_WANTED;
	while (ufs_var_save != VAR_SAVE_DONE && waited < ms) {
		IOSleep(20);
		waited += 20;
	}
	if (ufs_var_save == VAR_SAVE_DONE) {
		/* what it made of it is in its own lines: this only says it answered */
		printf("var_store: the saver has finished after %llu ms\n", waited);
	} else {
		printf("var_store: the saver did not answer in %u ms: the store keeps what it had\n", ms);
	}
}

void
hakios_ufs_init(void)
{
	uint64_t pa = 0, buffer_pa;
	uint32_t check = 0, made = 0, native = 0;
	char system_apfs[32] = "";
	vm_offset_t base;
	static bool started;

	/* a kernel that roots on a partition brings the storage up before the drivers' own turn (hakios_ufs_rootdev) */
	if (started) {
		return;
	}
	started = true;
	/* ufs_native=4: this kernel's own UFS driver has the controller for the run, no loader (1: beside UEFI's; 5: only look) */
	PE_parse_boot_argn("ufs_native", &native, sizeof(native));
	// ufs_native_ro  Explicitly setting 1 forces all UFS writes off; 0, or nothing, still writes only what a write argument names (ufs_native_allow=, ufs_native_write=).
	ufs_native_ro_present = PE_parse_boot_argn("ufs_native_ro", &ufs_native_ro_value, sizeof(ufs_native_ro_value));
	ufs_filevol_selected = PE_parse_boot_arg_str("system_apfs", system_apfs, sizeof(system_apfs)) &&
	    strcmp(system_apfs, "filevol") == 0;
	/* ufs=3: the loader serves as with ufs=2, and this kernel's own driver takes over after its self-test */
	check = 0;
	ufs_nufs = PE_parse_boot_argn("ufs", &check, sizeof(check)) && check == 3;
	check = 0;
	ufs_nufs_ro = PE_parse_boot_argn("ufs_native_ro", &check, sizeof(check)) && check != 0;
	if (!PE_parse_boot_argn("ufs_shared_pa", &pa, sizeof(pa)) || pa == 0) {
		if (ufs_nufs) {
			nufs_say("ufs: nufs: ufs=3, but the loader published no page (a loader older than ufs=3?): no storage\n");
			nufs_why("the loader published no page (ufs_shared_pa): no storage");
			return;
		}
		/* the loader was not asked for ufs=2: nothing to read through, unless this kernel has the controller */
		if (native == 4 || native == 5) {
			ufs_own_init(native);
			if (native == 4) {
				hakios_filevol_init();
			}
		}
		return;
	}
	if (native == 4 || native == 5) {
		printf("ufs: ufs_native=%u refused: the loader serves the storage (ufs=2), and the two would drive one "
		    "controller; through the loader\n", native);
		native = 0;
	}
	if (ufs_nufs && native != 0) {
		nufs_say("ufs: nufs: ufs_native=%u ignored: ufs=3 is its own way of taking the controller\n", native);
		native = 0;
	}
	base = ml_io_map_unmappable((vm_offset_t)(pa & ~(UFS_PAGE - 1)),
	    ((pa & (UFS_PAGE - 1)) + sizeof(struct loader_block) + UFS_PAGE - 1) & ~(UFS_PAGE - 1), VM_WIMG_WCOMB);
	ufs_page = (volatile struct loader_block *)(base + (pa & (UFS_PAGE - 1)));
	if (ufs_page->magic != BLOCK_MAGIC || ufs_page->version != BLOCK_VERSION ||
	    ufs_page->size != sizeof(struct loader_block) || ufs_page->parts > BLOCK_MAX_PARTS) {
		printf("ufs: the loader's page at %llx is not one this kernel knows (magic %llx, version %u, size %u)\n",
		    pa, ufs_page->magic, ufs_page->version, ufs_page->size);
		return;
	}
	ufs_parts = ufs_page->parts;
	ufs_buffer_size = ufs_page->buffer_size;
	buffer_pa = ufs_page->buffer_pa;
	ufs_buffer = (const uint8_t *)(ml_io_map_unmappable((vm_offset_t)(buffer_pa & ~(UFS_PAGE - 1)),
	    ((buffer_pa & (UFS_PAGE - 1)) + ufs_buffer_size + UFS_PAGE - 1) & ~(UFS_PAGE - 1), VM_WIMG_DEFAULT) +
	    (buffer_pa & (UFS_PAGE - 1)));
	ufs_seq = ufs_page->answer.answered;      /* a loader that served an earlier kernel counts on from there */

	made = ufs_make_nodes();
	if (ufs_cmajor < 0) {
		return;
	}
	ufs_ready = true;
	printf("ufs: %u partitions of the phone's storage as /dev/ufs_NAME and /dev/rufs_NAME, read only, "
	    "through the loader's page at %llx and its %u KB buffer\n", made, pa, ufs_buffer_size >> 10);

	/*
	 * ufs_write=1: /dev/rufs_darwin takes writes, past the Darwin volume and the cryptexes. darwin
	 * has to be the partition the port was set up with, in everything the loader's table says of
	 * it; the loader looks at its GUIDs besides, and refuses the same bounds of its own accord.
	 * Or, on a port with no darwin, the partition its loader offers by name (UFS_DATA_PART), all
	 * of it: the loader's offer has to say block 0 and this name, and nothing else is taken.
	 */
	check = 0;
	if (PE_parse_boot_argn("ufs_write", &check, sizeof(check)) && check == 1 && ufs_nufs && ufs_nufs_ro) {
		nufs_say("ufs: nufs: ufs_write=1 ignored: ufs_native_ro=1 makes the whole run read only\n");
		check = 0;
	}
	if (check == 1) {
		uint32_t offered = ufs_page->write_part_plus_one;

		if (offered == 0 || offered > ufs_parts) {
			printf("ufs: the loader offers no partition to write into (ufs_write=1 on its command "
			    "line too, and a loader that knows about writes)\n");
		}
		/* the decision is ufs_wf_select()'s (hakios.ufs_wfilter.h): the table copied out of the loader's page once */
		static struct ufs_wf_part wf[BLOCK_MAX_PARTS];
		static char wf_names[BLOCK_MAX_PARTS][sizeof(ufs_page->part[0].name) + 1];

		for (uint32_t i = 0; i < ufs_parts && i < BLOCK_MAX_PARTS; i++) {
			memcpy(wf_names[i], (const char *)ufs_page->part[i].name, sizeof(ufs_page->part[0].name));
			wf_names[i][sizeof(ufs_page->part[0].name)] = 0;
			wf[i].name = wf_names[i];
			wf[i].block_size = ufs_page->part[i].block_size;
			wf[i].blocks = ufs_page->part[i].blocks;
			wf[i].start_lba = ufs_page->part[i].start_lba;
			wf[i].unit = ufs_page->part[i].unit;
			wf[i].flags = ufs_page->part[i].flags;
		}
		for (uint32_t i = 0; offered != 0 && i < ufs_parts; i++) {
			const char *name = wf[i].name, *why;
			bool darwin = strncmp(name, "darwin", 7) == 0, skip;

			why = ufs_wf_select(wf, ufs_parts, i, offered, ufs_page->write_first, &skip);
			if (skip) {
				continue;
			}
			if (why != NULL) {
				printf("ufs: %s: no write will be asked for: %s\n", name, why);
				continue;
			}
			ufs_write_part = (int)i;
			ufs_write_first = darwin ? UFS_WRITE_FIRST : 0;
			ufs_write_boot_blocks = wf[i].blocks;
			ufs_write_boot_bs = wf[i].block_size;
		}
		if (ufs_write_part >= 0) {
			const char *name = (const char *)ufs_page->part[ufs_write_part].name;

			printf("ufs: /dev/rufs_%s takes writes, whole blocks from %llu on (%llu MB of it); "
			    "everything else of the storage is read only\n", name, ufs_write_first,
			    (ufs_page->part[ufs_write_part].blocks - ufs_write_first) * 4096 >> 20);
			if (devfs_make_node(makedev(ufs_bmajor, UFS_DATA_MINOR), DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0640,
			    "ufs_%s_data", name) != NULL) {
				printf("ufs: /dev/ufs_%s_data: the same %llu MB as a block device, for the data volume; "
				    "%s\n", name, ufs_data_bytes() >> 20, ufs_data_op() == BLOCK_OP_WRITE_FAST ?
				    "writes flushed when the file system asks" : "every write flushed and read back (an older loader)");
			}
		} else {
			printf("ufs: nothing takes writes: neither darwin nor " UFS_DATA_PART " is offered as it should be\n");
		}
	}

	if (ufs_nufs) {
		/* (nothing answers from the devices meanwhile: the loader's mailbox and the controller change hands here) */
		uint32_t every = 0, fps = 0;
		thread_t thread;

		ufs_ready = false;
		ufs_nufs_start();
		ufs_ready = true;
		ufs_summary("after the start", HAKIOS_UFS_SAY_LOG | HAKIOS_UFS_SAY_PRINTF);
		PE_parse_boot_argn("ufs_native_log", &every, sizeof(every));
		PE_parse_boot_argn("fps_log", &fps, sizeof(fps));
		if ((every != 0 || fps != 0) && kernel_thread_start(nufs_summary_thread, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}

	/*
	 * ufs_native=1: through this kernel's own driver instead, its own transfer list in the
	 * controller for the run, if all is as expected; 2: only look; 3: a dry run -- the list in and
	 * out again, and in once more for the end of the run to take out, no command sent.
	 * (Not with ufs=3: ufs_nufs_start has mapped the units, and its map is the one the reads use.)
	 */
	check = native;
	if (!ufs_nufs) {
		memset(ufs_lun, 0xff, sizeof(ufs_lun));
	}
	if (check >= 1 && check <= 3) {
		struct ufshc_loader offer = {
			.hc_pa = ufs_page->native.hc_pa, .area_pa = ufs_page->native.area_pa,
			.area_size = ufs_page->native.area_size, .ucd_offset = ufs_page->native.ucd_offset,
			.ucd_size = ufs_page->native.ucd_size, .slots = ufs_page->native.slots,
			.uefi_lo = ufs_page->native.uefi_utrlba, .uefi_hi = ufs_page->native.uefi_utrlbau,
			.take_back = &ufs_page->loader_native.take_back, .list_in = &ufs_page->kernel_native.list_in,
			.switched_in = (uint32_t *)&ufs_page->kernel_native.switched_in,
			.switched_out = (uint32_t *)&ufs_page->kernel_native.switched_out,
			.cnr_at_switch = &ufs_page->kernel_native.cnr_at_switch,
		};
		uint32_t mode = check, compare = 0;

		/* ufs_native_check=1: what this kernel's own driver reads is what the loader reads, byte for byte */
		PE_parse_boot_argn("ufs_native_check", &compare, sizeof(compare));
		if (!ufshc_probe(&offer, mode == 2)) {
			if (mode != 2) {
				printf("ufs: this kernel's own UFS driver is not used: through the loader\n");
			}
		} else if (mode == 3) {
			printf("ufs: native: dry run: this kernel's list in and out, no command\n");
			if (ufs_native_in(false) == 0) {
				IOSleep(1000);
				ufs_native_out("dry run");
				IOSleep(500);
				ufs_native_in(false);
				printf("ufs: native: dry run: the list stays in for the end of the run\n");
			}
		} else if (ufs_native_map(true)) {
			ufs_native_mapped = true;
			if (compare != 0) {
				/* right here, in bsd_init's thread, and then back to the loader */
				ufs_native_check();
				hakios_ufs_report("after the check");
				loader_return();
			}
			ufs_native_on = true;
			compare = 0;
			if (PE_parse_boot_argn("ufs_native_bench", &compare, sizeof(compare)) && compare != 0) {
				ufs_native_bench();
				hakios_ufs_report("after the bench");
				loader_return();
			}
			printf("ufs: the partitions (LUN 0-%u) are read by this kernel's own UFS driver, its list in the "
			    "controller (kern.hakios.ufs_native=0: through the loader)\n", ufs_native_luns - 1);
		} else {
			printf("ufs: this kernel's own UFS driver is not used: through the loader\n");
		}
	}

	/* ufs_bench=1: what one request through the loader costs, by size */
	if (PE_parse_boot_argn("ufs_bench", &check, sizeof(check)) && check != 0) {
		/* right here, in bsd_init's thread, and then back to the loader: nothing else is wanted */
		ufs_bench(NULL, THREAD_AWAKENED);
		loader_return();
	}
	check = 0;
	if (PE_parse_boot_argn("ufs_check", &check, sizeof(check)) && check == 2) {
		/* right here, whichever way the partitions are read (ufs_native=), and back to the loader */
		ufs_check((void *)1, THREAD_AWAKENED);
		hakios_ufs_report("after the check");
		loader_return();
	}
	if (check == 1) {
		thread_t thread;

		if (kernel_thread_start(ufs_check, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
}
