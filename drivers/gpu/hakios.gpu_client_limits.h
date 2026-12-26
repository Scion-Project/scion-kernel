/* SPDX-License-Identifier: MIT-0 */
/*
 * The iOS 27 fork's way to give a small daemon that draws more memory before it is killed, for a GPU's user client (C++).
 * XNU declares neither function where IOKit's files see them.
 */
#ifndef HAKIOS_GPU_CLIENT_LIMITS_H
#define HAKIOS_GPU_CLIENT_LIMITS_H

extern "C" {
void sweet_memstat_gpu_client(struct proc * p);         /* bsd/kern/kern_memorystatus.c */
void * get_bsdtask_info(task_t task);                   /* osfmk/kern/bsd_kern.c */
}

#endif /* HAKIOS_GPU_CLIENT_LIMITS_H */
