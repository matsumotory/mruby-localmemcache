/*
 * Copyright (c) 2009, Sven C. Koehler
 */

#ifndef _LMC_LOCK_H_
#define _LMC_LOCK_H_
#include "lmc_error.h"

/*
 * The lock of a memory pool is a lock on its file (fcntl). The kernel releases
 * it when the process that has it ends, wherever that is, and only a process
 * that can open the file can take it. A child process does not get the locks of
 * its parent, and locks the pool with the descriptor that it inherits.
 *
 * What a process does while it has the lock is short, and calls nothing of
 * mruby: the GC can close other handles of the pool.
 */

/* Waits for the lock on the file fd for 2 seconds at most. handle names the pool in the error. */
int lmc_lock_obtain(int fd, char *handle, lmc_error_t *e);
void lmc_lock_release(int fd);
/* Closes fd. Every close of a file releases the locks of the process on it, so not while a thread has one. */
void lmc_lock_close(int fd);
#endif
