/*
 * Copyright (c) 2009, Sven C. Koehler
 */

#include "localmemcache.h"
#include <stdio.h>
#include <string.h>
#include "lmc_valloc.h"
#include "lmc_shm.h"
#include <errno.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void lmc_init()
{
  srand(time(NULL));
}

int lmc_release_lock_flag(void *base, lmc_error_t *e)
{
  lmc_mem_descriptor_t *md = base;
  if (md->locked != 1) {
    lmc_handle_error_with_err_string("lmc_release_lock_flag",
                                     "Shared memory appears to be unlocked already--may be corrupt!", "ShmUnlockFailed",
                                     0, e);
    return 0;
  } else {
    md->locked = 0;
  }
  return 1;
}

/* Sets result, which has room for 1024 bytes */
int lmc_namespace_or_filename(char *result, const char *ons, const char *ofn, lmc_error_t *e)
{
  if (ons) {
    lmc_clean_string(result, ons);
    return 1;
  }
  if (ofn) {
    /* lmc_file_path_for_namespace() returns up to 1022 bytes */
    const char *prefix = lmc_is_filename(ofn) ? "" : "./";
    if (strlen(prefix) + strlen(ofn) > 1022)
      return lmc_handle_error_with_err_string("lmc_namespace_or_filename", "The filename is too long", "ArgError", 0,
                                              e);
    strcpy(result, prefix);
    strcat(result, ofn);
    return 1;
  }
  lmc_handle_error_with_err_string("lmc_namespace_or_filename", "Need to supply either namespace or filename argument",
                                   "ArgError", 0, e);
  return 0;
}

int local_memcache_drop_namespace(const char *namespace, const char *filename, int force, lmc_error_t *e)
{
  char clean_ns[1024];
  if (!namespace && !filename)
    return 1;
  if (!lmc_namespace_or_filename((char *)clean_ns, namespace, filename, e))
    return 0;
  lmc_clean_namespace((char *)clean_ns, e);
  return 1;
}

static int lmc_damaged(local_memcache_t *lmc, lmc_error_t *e)
{
  return lmc_handle_error_with_err_string("local_memcache", "The memory pool is damaged, remove its file",
                                          "RecoveryFailed", lmc->namespace, e);
}

/* The size of the pool in the file: 0 when the file has none yet */
static int lmc_read_size(local_memcache_t *lmc, size_t *size, lmc_error_t *e)
{
  lmc_mem_descriptor_t md;
  struct stat st;

  *size = 0;
  if (!lmc_handle_error(fstat(lmc->shm->fd, &st) == -1, "fstat", "ShmError", lmc->namespace, e))
    return 0;
  if (pread(lmc->shm->fd, &md, sizeof(md), 0) != sizeof(md) || !is_lmc_already_initialized(&md))
    return 1;
  if (md.version > LMC_DB_VERSION)
    return lmc_handle_error_with_err_string("local_memcache_create", "DB version is incompatible",
                                            "DBVersionNotSupported", 0, e);
  if (md.total_size > (size_t)st.st_size - sizeof(md) || md.total_size < sizeof(ht_hash_t) ||
      md.va_hash > md.total_size - sizeof(ht_hash_t) || (md.va_hash != 0 && md.va_hash < sizeof(md)))
    return lmc_damaged(lmc, e);
  *size = md.total_size + sizeof(md);
  return 1;
}

static int lmc_map(local_memcache_t *lmc, size_t size, lmc_error_t *e)
{
  if (!lmc_shm_map(lmc->shm, size, e))
    return 0;
  lmc->base = lmc->shm->base;
  return 1;
}

int lmc_follow(local_memcache_t *lmc, lmc_error_t *e)
{
  size_t size;

  if (lmc_total_shm_size(lmc->base) > lmc->shm->size &&
      (!lmc_read_size(lmc, &size, e) || (size > lmc->shm->size && !lmc_map(lmc, size, e))))
    return 0;
  lmc->va_hash = ((lmc_mem_descriptor_t *)lmc->base)->va_hash;
  return 1;
}

static int lmc_init_pool(local_memcache_t *lmc, lmc_error_t *e)
{
  lmc_mem_descriptor_t *md = lmc->base;

  if (lmc_shm_reserve(0, sizeof(lmc_mem_descriptor_t) + sizeof(lmc_mem_chunk_descriptor_t))) {
    /* without a hashtable until it is ready, for lmc_recover() */
    lmc_init_memory(lmc->base, lmc->shm->size);
    if ((md->va_hash = ht_hash_create(lmc->base, e)) != 0)
      return 1;
  }
  errno = ENOSPC;
  return lmc_handle_error(1, "fallocate", "ShmError", lmc->namespace, e);
}

/*
 * Brings a pool into order whose last user has ended in the middle of an
 * operation. The hashtable has whole entries at every moment, so only the list
 * of the free memory and the number of the entries can be wrong.
 */
static int lmc_recover(local_memcache_t *lmc, lmc_error_t *e)
{
  lmc_mem_descriptor_t *md = lmc->base;
  struct timespec pause = {0, 1000 * 1000};
  int i;

  /*
   * The lock was a semaphore in earlier versions of this library. A process
   * that still runs with one of them can be in an operation just now.
   */
  for (i = 0; i < 20 && *(volatile int *)&md->locked != 0; i++)
    nanosleep(&pause, NULL);
  if (*(volatile int *)&md->locked == 0 && md->va_hash != 0)
    return 1;

  fprintf(stderr, "[localmemcache] Auto repairing namespace '%s'\n", lmc->namespace);
  if (md->va_hash == 0)
    return lmc_init_pool(lmc, e);
  lmc_log_finish(lmc->base);
  if (ht_rebuild(lmc->base, md->va_hash))
    return 1;
  return lmc_damaged(lmc, e);
}

static int lmc_lock(local_memcache_t *lmc, lmc_error_t *e)
{
  if (!lmc_lock_obtain(lmc->shm->fd, lmc->namespace, e))
    return 0;
  lmc_shm_use(lmc->shm);
  return 1;
}

static void lmc_unlock(local_memcache_t *lmc)
{
  lmc_shm_use(NULL);
  lmc_lock_release(lmc->shm->fd);
}

/* The start of an operation, with the lock of the pool */
static int lmc_begin(local_memcache_t *lmc, lmc_error_t *e)
{
  lmc_mem_descriptor_t *md;

  if (!lmc_follow(lmc, e))
    return 0;
  md = lmc->base;
  if ((md->locked || md->va_hash == 0) && !lmc_recover(lmc, e))
    return 0;
  lmc->va_hash = md->va_hash;
  md->locked = 1;
  LMC_IN_ORDER;
  return 1;
}

static local_memcache_t *__local_memcache_create(const char *namespace, size_t size, size_t min_alloc_size,
                                                 lmc_error_t *e)
{
  size_t pool_size;
  local_memcache_t *lmc = calloc(1, sizeof(local_memcache_t));
  if (!lmc) {
    STD_OUT_OF_MEMORY_ERROR("local_memcache_create");
    return NULL;
  }
  if ((lmc->namespace = strdup(namespace)) == NULL) {
    STD_OUT_OF_MEMORY_ERROR("local_memcache_create");
    goto failed;
  }
  if ((lmc->shm = lmc_shm_open(lmc->namespace, e)) == NULL)
    goto failed;
  if (!lmc_lock(lmc, e))
    goto failed;
  /* a pool keeps the size that it was made with */
  if (!lmc_read_size(lmc, &pool_size, e) || !lmc_map(lmc, pool_size > size ? pool_size : size, e))
    goto release_and_fail;
  if (pool_size == 0) {
    if (!lmc_init_pool(lmc, e))
      goto release_and_fail;
    ((lmc_mem_descriptor_t *)lmc->base)->locked = 0;
  }
  if (!lmc_begin(lmc, e))
    goto release_and_fail;
  lmc_set_min_alloc_size(lmc->base, min_alloc_size);
  lmc_unlock_shm_region("local_memcache_create", lmc);
  return lmc;

release_and_fail:
  lmc_unlock(lmc);
failed:
  local_memcache_free(lmc, NULL);
  return NULL;
}

local_memcache_t *local_memcache_create(const char *namespace, const char *filename, double size_mb,
                                        size_t min_alloc_size, lmc_error_t *e)
{
  char clean_ns[1024];
  double s = size_mb == 0.0 ? 1024.0 : size_mb;
  size_t si = s * 1024 * 1024;
  if (si < 1024 * 1024) {
    si = 1024 * 1024;
  }
  // printf("size: %f, s: %f, si: %zd, size_mb: %f, min_alloc_size: %zd\n", size_mb, s, si, size_mb, min_alloc_size);
  if (!lmc_namespace_or_filename((char *)clean_ns, namespace, filename, e))
    return 0;
  return __local_memcache_create((char *)clean_ns, si, min_alloc_size, e);
}

int lmc_lock_shm_region(const char *who, local_memcache_t *lmc)
{
  if (!lmc_lock(lmc, &lmc->error))
    return 0;
  if (!lmc_begin(lmc, &lmc->error)) {
    lmc_unlock(lmc);
    return 0;
  }
  return 1;
}

int lmc_unlock_shm_region(const char *who, local_memcache_t *lmc)
{
  int r;
  LMC_IN_ORDER;
  r = lmc_release_lock_flag(lmc->base, &lmc->error);
  lmc_unlock(lmc);
  return r;
}

int local_memcache_get(local_memcache_t *lmc, const char *key, size_t n_key, char *buf, size_t n_buf, size_t *n_value)
{
  const char *value;
  if (!lmc_lock_shm_region("local_memcache_get", lmc))
    return -1;
  value = ht_get(lmc->base, lmc->va_hash, key, n_key, n_value);
  if (value && *n_value <= n_buf)
    memcpy(buf, value, *n_value);
  if (!lmc_unlock_shm_region("local_memcache_get", lmc))
    return -1;
  return value != NULL;
}

const char *__local_memcache_get_by_no_lock(local_memcache_t *lmc, const char *key, size_t n_key, size_t *n_value)
{
  if (!lmc_follow(lmc, &lmc->error) || lmc->va_hash == 0)
    return 0;
  return ht_get(lmc->base, lmc->va_hash, key, n_key, n_value);
}

char *local_memcache_get_new(local_memcache_t *lmc, const char *key, size_t n_key, size_t *n_value)
{
  char *new_s = NULL, *p;
  size_t n = 0;
  int r = local_memcache_get(lmc, key, n_key, NULL, 0, n_value);
  /* the value can become longer before the lock is there again */
  while (r == 1 && (new_s == NULL || *n_value > n)) {
    n = *n_value;
    if ((p = realloc(new_s, n + 1)) == NULL)
      break;
    new_s = p;
    r = local_memcache_get(lmc, key, n_key, new_s, n, n_value);
  }
  if (r == 1 && new_s && *n_value <= n)
    return new_s;
  free(new_s);
  return NULL;
}

int local_memcache_random_pair_new(local_memcache_t *lmc, char **r_key, size_t *n_key, char **r_value, size_t *n_value)
{
  char *k;
  char *v;
  (*r_key) = 0;
  (*r_value) = 0;
  if (!lmc_lock_shm_region("local_memcache_random_pair", lmc))
    return 0;
  if (ht_random_pair(lmc->base, lmc->va_hash, &k, n_key, &v, n_value)) {
    (*r_key) = malloc(*n_key);
    memcpy((*r_key), k, *n_key);
    (*r_value) = malloc(*n_value);
    memcpy((*r_value), v, *n_value);
  }
  if (!lmc_unlock_shm_region("local_memcache_random_pair", lmc))
    return 0;
  return 1;
}

int local_memcache_set(local_memcache_t *lmc, const char *key, size_t n_key, const char *value, size_t n_value)
{
  if (!lmc_lock_shm_region("local_memcache_set", lmc))
    return 0;
  int r = ht_set(lmc->base, lmc->va_hash, key, n_key, value, n_value, &lmc->error);
  if (!lmc_unlock_shm_region("local_memcache_set", lmc))
    return 0;
  return r;
}

int local_memcache_clear(local_memcache_t *lmc)
{
  if (!lmc_lock_shm_region("local_memcache_clear", lmc))
    return 0;
  int r = lmc_init_pool(lmc, &lmc->error);
  if (!lmc_unlock_shm_region("local_memcache_clear", lmc))
    return 0;
  return r;
}

int local_memcache_delete(local_memcache_t *lmc, char *key, size_t n_key)
{
  if (!lmc_lock_shm_region("local_memcache_delete", lmc))
    return -1;
  int r = ht_delete(lmc->base, lmc->va_hash, key, n_key);
  if (!lmc_unlock_shm_region("local_memcache_delete", lmc))
    return -1;
  return r;
}

int local_memcache_free(local_memcache_t *lmc, lmc_error_t *e)
{
  int r = 1;
  if (lmc->shm)
    r = lmc_shm_destroy(lmc->shm, e);
  free(lmc->namespace);
  free(lmc);
  return r;
}

int local_memcache_iterate(local_memcache_t *lmc, void *ctx, ht_iter_status_t *s, LMC_ITERATOR_P(iter))
{
  if (!lmc_lock_shm_region("local_memcache_iterate", lmc))
    return 0;
  int r = ht_hash_iterate(lmc->base, lmc->va_hash, ctx, s, iter);
  if (!lmc_unlock_shm_region("local_memcache_iterate", lmc))
    return 0;
  return r;
}

int local_memcache_check_consistency(local_memcache_t *lmc, lmc_error_t *e)
{
  if (!lmc_lock_shm_region("local_memcache_check_consistency", lmc))
    return 0;
  int r = ht_check_memory(lmc->base, lmc->va_hash);
  if (!lmc_unlock_shm_region("local_memcache_check_consistency", lmc))
    return 0;
  return r;
}
