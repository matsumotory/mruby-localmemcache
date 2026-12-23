/*
 * Copyright (c) 2009, Sven C. Koehler
 */

/* for fallocate() of Linux */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>

#include "lmc_common.h"
#include "lmc_lock.h"
#include "lmc_shm.h"

const char *lmc_namespace_root_path()
{
  const char *ep = getenv("LMC_NAMESPACES_ROOT_PATH");
  if (ep) {
    return ep;
  }
  return "/var/tmp/localmemcache";
}

int lmc_does_file_exist(const char *fn)
{
  struct stat st;
  return stat(fn, &st) != -1;
}

int lmc_file_size(const char *fn)
{
  struct stat st;
  if (stat(fn, &st) == -1)
    return 0;
  return st.st_size;
}

void lmc_file_path_for_namespace(char *result, const char *ns)
{
  if (lmc_is_filename(ns)) {
    snprintf(result, 1023, "%s", ns);
  } else {
    snprintf(result, 1023, "%s/%s.lmc", lmc_namespace_root_path(), ns);
  }
}

int lmc_does_namespace_exist(const char *ns)
{
  char fn[1024];
  lmc_file_path_for_namespace((char *)&fn, ns);
  return lmc_does_file_exist(fn);
}

int lmc_namespace_size(const char *ns)
{
  char fn[1024];
  lmc_file_path_for_namespace((char *)&fn, ns);
  if (!lmc_does_file_exist(fn)) {
    return 0;
  }
  return lmc_file_size(fn);
}

/*
 * Opens the directory path, and makes it for all users when there is none. Each
 * user of the machine can make the default one of the namespaces first, so a
 * symbolic link with its name is followed only when root or this user has made
 * it, for example to use another disk.
 */
int lmc_shm_open_shared_directory(const char *path, lmc_error_t *e)
{
  struct stat st;
  int created = mkdir(path, 01777) == 0;
  int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
  int err = errno;
  if (fd == -1 && lstat(path, &st) == 0 && S_ISLNK(st.st_mode) && (st.st_uid == 0 || st.st_uid == geteuid())) {
    fd = open(path, O_RDONLY | O_DIRECTORY);
    err = errno;
  }
  errno = err;
  if (!lmc_handle_error(fd == -1, "open", "ShmError", (char *)path, e))
    return -1;
  if (created) {
    /* mkdir() applies the umask, and FreeBSD ignores the sticky bit passed to it for some reason... */
    fchmod(fd, 01777);
  }
  return fd;
}

/*
 * Finds the file of a namespace: returns the directory and sets name for
 * openat() and unlinkat(). LMC_NAMESPACES_ROOT_PATH is the choice of who runs
 * the process, and its path is used as it is.
 */
static int lmc_shm_open_directory(char *name, const char *ns, lmc_error_t *e)
{
  const char *path = getenv("LMC_NAMESPACES_ROOT_PATH");
  if (path) {
    if (mkdir(path, 01777) == 0)
      chmod(path, 01777);
    lmc_file_path_for_namespace(name, ns);
    return AT_FDCWD;
  }
  snprintf(name, 1023, "%s.lmc", ns);
  return lmc_shm_open_shared_directory(lmc_namespace_root_path(), e);
}

static void lmc_shm_close_directory(int dir)
{
  if (dir != AT_FDCWD)
    close(dir);
}

int lmc_clean_namespace(const char *ns, lmc_error_t *e)
{
  char fn[1024];
  char name[1024];
  lmc_file_path_for_namespace((char *)&fn, ns);
  if (lmc_is_filename(ns)) {
    return lmc_handle_error(unlink(fn) == -1 && errno != ENOENT, "unlink", "ShmError", fn, e);
  }
  int dir = lmc_shm_open_directory((char *)&name, ns, e);
  if (dir == -1)
    return 0;
  int r = lmc_handle_error(unlinkat(dir, name, 0) == -1 && errno != ENOENT, "unlink", "ShmError", fn, e);
  lmc_shm_close_directory(dir);
  return r;
}

/*
 * Opens the file name in the directory dir, and makes it when there is none.
 * Only the user of the process can open the new file.
 */
static int lmc_shm_open_or_create(int dir, const char *name, int open_flags, int create_flags)
{
  int fd, i;
  for (i = 0; i < 10; i++) {
    fd = openat(dir, name, O_RDWR | open_flags);
    if (fd != -1 || errno != ENOENT)
      break;
    fd = openat(dir, name, O_RDWR | O_CREAT | create_flags, 0600);
    /* with O_EXCL, another process can make it in between */
    if (fd != -1 || errno != EEXIST)
      break;
  }
  return fd;
}

/*
 * Opens the file of a namespace. Other users can make files in the directory,
 * and the pool relies on the offsets in its file. So the file has to be one
 * that this user or root has made there: not a symbolic link, not another name
 * of a file from elsewhere, and not a file of another user.
 */
static int lmc_shm_open_namespace(const char *ns, char *fn, lmc_error_t *e)
{
  char name[1024];
  struct stat st;
  int fd;
  int dir = lmc_shm_open_directory((char *)&name, ns, e);
  if (dir == -1)
    return -1;
  fd = lmc_shm_open_or_create(dir, name, O_NOFOLLOW | O_NONBLOCK, O_EXCL);
  if (!lmc_handle_error(fd == -1, "open", "ShmError", fn, e)) {
    lmc_shm_close_directory(dir);
    return -1;
  }
  lmc_shm_close_directory(dir);
  if (!lmc_handle_error(fstat(fd, &st) == -1, "fstat", "ShmError", fn, e))
    goto failed;
  if (!S_ISREG(st.st_mode) || st.st_nlink > 1 || (st.st_uid != geteuid() && st.st_uid != 0)) {
    lmc_handle_error_with_err_string("open", "Not a file that this user or root has made", "ShmError", fn, e);
    goto failed;
  }
  /* other users could open the files that earlier versions made */
  if (st.st_uid == geteuid() && (st.st_mode & 077) != 0)
    fchmod(fd, 0600);
  return fd;

failed:
  close(fd);
  return -1;
}

lmc_shm_t *lmc_shm_open(const char *namespace, lmc_error_t *e)
{
  lmc_shm_t *mc = calloc(1, sizeof(lmc_shm_t));
  if (!mc) {
    STD_OUT_OF_MEMORY_ERROR("lmc_shm_open");
    return NULL;
  }
  snprintf((char *)&mc->namespace, 1023, "%s", namespace);

  char fn[1024];
  lmc_file_path_for_namespace((char *)&fn, mc->namespace);
  if (lmc_is_filename(mc->namespace)) {
    /* the file that the program names, wherever it is */
    mc->fd = lmc_shm_open_or_create(AT_FDCWD, fn, 0, 0);
    if (!lmc_handle_error(mc->fd == -1, "open", "ShmError", fn, e))
      goto failed;
  } else if ((mc->fd = lmc_shm_open_namespace(mc->namespace, fn, e)) == -1) {
    goto failed;
  }
  return mc;

failed:
  free(mc);
  return NULL;
}

int lmc_shm_map(lmc_shm_t *mc, size_t size, lmc_error_t *e)
{
  struct stat st;
  void *base;
  unsigned char *reserved;
  if (!lmc_handle_error(fstat(mc->fd, &st) == -1, "fstat", "ShmError", mc->namespace, e))
    return 0;
  if ((size_t)st.st_size < size) {
    if (!lmc_handle_error(lseek(mc->fd, size - 1, SEEK_SET) == -1, "lseek", "ShmError", mc->namespace, e))
      return 0;
    if (!lmc_handle_error(write(mc->fd, "", 1) != 1, "write", "ShmError", mc->namespace, e))
      return 0;
  }
  reserved = calloc(1, size / LMC_SHM_STEP / 8 + 1);
  if (!reserved)
    return STD_OUT_OF_MEMORY_ERROR("lmc_shm_map");
  base = mmap(0, size, PROT_READ | PROT_WRITE, MAP_SHARED, mc->fd, (off_t)0);
  if (!lmc_handle_error(base == MAP_FAILED, "mmap", "ShmError", mc->namespace, e)) {
    free(reserved);
    return 0;
  }
  free(mc->reserved);
  mc->reserved = reserved;
  if (mc->base)
    munmap(mc->base, mc->size);
  mc->base = base;
  mc->size = size;
  return 1;
}

/* The pool that this process has locked */
static lmc_shm_t *lmc_shm_locked;

void lmc_shm_use(lmc_shm_t *mc)
{
  lmc_shm_locked = mc;
}

#ifdef FALLOC_FL_KEEP_SIZE
static int lmc_shm_is_reserved(const lmc_shm_t *mc, size_t step)
{
  return (mc->reserved[step / 8] >> (step % 8)) & 1;
}
#endif

int lmc_shm_reserve(size_t offset, size_t size)
{
#ifdef FALLOC_FL_KEEP_SIZE
  lmc_shm_t *mc = lmc_shm_locked;
  size_t first, step, end = (offset + size - 1) / LMC_SHM_STEP + 1;
  int r;

  for (step = offset / LMC_SHM_STEP; mc && step < end; step++) {
    if (lmc_shm_is_reserved(mc, step))
      continue;
    for (first = step; step + 1 < end && !lmc_shm_is_reserved(mc, step + 1);)
      step++;
    offset = first * LMC_SHM_STEP;
    size = (step + 1) * LMC_SHM_STEP;
    size = (size > mc->size ? mc->size : size) - offset;
    do {
      r = fallocate(mc->fd, 0, offset, size);
    } while (r == -1 && errno == EINTR);
    /* a file system that cannot do this returns another error, and is used as it is */
    if (r == -1 && (errno == ENOSPC || errno == EDQUOT))
      return 0;
    for (; first <= step; first++)
      mc->reserved[first / 8] |= 1 << (first % 8);
  }
#endif
  return 1;
}

int lmc_shm_destroy(lmc_shm_t *mc, lmc_error_t *e)
{
  int r = lmc_handle_error(mc->base && munmap(mc->base, mc->size) == -1, "munmap", "ShmError", 0, e);
  lmc_lock_close(mc->fd);
  free(mc->reserved);
  free(mc);
  return r;
}
