/*
 * SPDX-License-Identifier: MIT-0
 *
 * tools/ios27/appstore/src/store_threads.h: inject_store.c's list of the daemon's threads, a part of that file (it uses
 * its say(), slide and frame_ok(), and is included where they are known). Only made when HAKIOS_REPORTS=1 asks for it.
 */
#ifndef SCION_STORE_THREADS_H
#define SCION_STORE_THREADS_H

/*
 * frames_from() for another thread, which runs on meanwhile: it may end, and its stack go, between two reads. So the
 * kernel does the reading, and says so when there is nothing.
 */
static void
frames_of_other(uintptr_t fp, char *text, size_t size)
{
	size_t used = 0;

	text[0] = 0;
	for (unsigned i = 0; i < 10 && frame_ok(fp, 0) && used + 20 < size; i++) {
		uintptr_t pair[2];
		vm_size_t got = 0;

		if (vm_read_overwrite(mach_task_self(), fp, sizeof(pair), (vm_address_t)pair, &got) != KERN_SUCCESS ||
		    got != sizeof(pair) || pair[1] == 0) {
			break;
		}
		used += (size_t)snprintf(text + used, size - used, " %#lx", pair[1] - slide);
		fp = frame_ok(pair[0], fp) ? pair[0] : 0;
	}
}

/*
 * Every thread of the daemon, where it is and how it got there. Seventeen continuations are attached
 * to promises in a session and exactly one promise is ever finished, which is not a fact about the
 * bag: a promise completes when something runs its continuation, and continuations run on dispatch
 * queues, so a queue that is never serviced stops everything behind it. This says what each thread is
 * doing -- waiting in mach_msg for a reply that never comes, parked in __ulock_wait, or not there at
 * all -- and the run state and suspend count tell "blocked" from "never started", which are
 * different problems with different fixes. Nothing is suspended to read it: a snapshot taken by
 * stopping threads could stop one inside the write() this very line needs.
 */
static void
dump_threads(void)
{
	thread_act_array_t threads = NULL;
	mach_msg_type_number_t count = 0;
	mach_port_t me = mach_task_self();

	if (task_threads(me, &threads, &count) != KERN_SUCCESS) {
		say("hakios: store: task_threads() refused\n");
		return;
	}
	/*
	 * ... and where this program itself was loaded, because a thread of appstored sits in
	 * __os_unfair_lock_lock_slow in every report of a run and the frames below it are in appstored's own
	 * binary, not in the shared cache: without its load address those frames cannot be named.
	 */
	/*
	 * ... and where every one of our libraries was loaded. A thread of appstored sits in
	 * __os_unfair_lock_lock_slow under a Swift job in every report of a run, and the frames under it are
	 * neither in the shared cache nor in appstored itself; whether they are in a library of ours decides
	 * whether that deadlock is the daemon's or our own.
	 */
	say("hakios: store: %u threads (this program at %p)\n", count, _dyld_get_image_header(0));
	{
		static bool said;

		if (!said) {
			said = true;
			for (uint32_t i = 0; i < _dyld_image_count(); i++) {
				const char *name = _dyld_get_image_name(i);

				const struct mach_header *header = _dyld_get_image_header(i);
				const char *last = name != NULL ? strrchr(name, '/') : NULL;

				/*
				 * Every image, once: the frames under the blocked thread are in none of the
				 * three obvious ones (the daemon, our two), so the only way to name them is to
				 * have the whole map. The shared cache is left out -- a2s names those.
				 */
				/*
				 * /usr/lib used to be left out as noise, and that is exactly where the maker of
				 * the refusal turned out to live: a frame at 0x10090d4fc fell between two
				 * printed images and could not be named at all. Everything outside the shared
				 * cache is printed now.
				 */
				if (name != NULL && strstr(name, "dyld_shared_cache") == NULL) {
					say("hakios: store: image %p %s\n", header,
					    last != NULL ? last + 1 : name);
				}
			}
		}
	}
	for (unsigned i = 0; i < count; i++) {
		arm_thread_state64_t state;
		mach_msg_type_number_t state_count = ARM_THREAD_STATE64_COUNT;
		struct thread_basic_info basic;
		mach_msg_type_number_t basic_count = THREAD_BASIC_INFO_COUNT;
		char text[10 * 20 + 1] = "";
		int run_state = -1, suspend = -1;

		if (thread_info(threads[i], THREAD_BASIC_INFO, (thread_info_t)&basic, &basic_count) == KERN_SUCCESS) {
			run_state = basic.run_state;
			suspend = basic.suspend_count;
		}
		if (thread_get_state(threads[i], ARM_THREAD_STATE64, (thread_state_t)&state, &state_count) != KERN_SUCCESS) {
			say("hakios: store: thread %u: no state (run %d)\n", i, run_state);
			continue;
		}
		frames_of_other((uintptr_t)arm_thread_state64_get_fp(state), text, sizeof(text));
		say("hakios: store: thread %u: run %d suspend %d pc %#lx lr %#lx from%s\n", i, run_state, suspend,
		    (uintptr_t)arm_thread_state64_get_pc(state) - slide,
		    (uintptr_t)arm_thread_state64_get_lr(state) - slide, text);
	}
	for (unsigned i = 0; i < count; i++) {
		mach_port_deallocate(me, threads[i]);
	}
	vm_deallocate(me, (vm_address_t)threads, count * sizeof(threads[0]));
}

#endif /* SCION_STORE_THREADS_H */
