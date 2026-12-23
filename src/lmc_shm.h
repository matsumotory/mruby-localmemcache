/*
 * Copyright (c) 2009, Sven C. Koehler
 */

#ifndef _LMC_SHM_H_INCLUDED_
#define _LMC_SHM_H_INCLUDED_
#include "lmc_error.h"

typedef struct {
  int fd;
  void *base;
  size_t size;
  char namespace[1024];
} lmc_shm_t;

/* Opens the file of a pool, and makes it when there is none. It is mapped with lmc_shm_map(). */
lmc_shm_t *lmc_shm_open(const char *namespace, lmc_error_t *e);
/*
 * Maps the first size bytes of the file, in place of what was mapped before,
 * and makes a shorter file longer. The process has the lock of the pool.
 */
int lmc_shm_map(lmc_shm_t *mc, size_t size, lmc_error_t *e);
int lmc_shm_destroy(lmc_shm_t *mc, lmc_error_t *e);
int lmc_shm_open_shared_directory(const char *path, lmc_error_t *e);
int lmc_does_namespace_exist(const char *ns);
int lmc_namespace_size(const char *ns);
int lmc_clean_namespace(const char *ns, lmc_error_t *e);
#endif
