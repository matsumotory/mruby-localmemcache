/*
 * Copyright (c) 2009, Sven C. Koehler
 */

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "lmc_lock.h"

/* How long lmc_lock_obtain() waits, in seconds */
#define LMC_LOCK_TIMEOUT 2

/* A lock on a file belongs to the whole process: this one keeps its threads apart. */
static pthread_mutex_t lmc_process_lock = PTHREAD_MUTEX_INITIALIZER;

/* 1 with the lock, 0 while someone else has it, and -1 with errno after an error */
static int lmc_lock_try(int fd)
{
  struct flock fl;
  int err;

  if (pthread_mutex_trylock(&lmc_process_lock) != 0)
    return 0;
  memset(&fl, 0, sizeof(fl));
  fl.l_type = F_WRLCK;
  fl.l_whence = SEEK_SET;
  if (fcntl(fd, F_SETLK, &fl) != -1)
    return 1;
  err = errno;
  pthread_mutex_unlock(&lmc_process_lock);
  errno = err;
  return err == EACCES || err == EAGAIN || err == EINTR ? 0 : -1;
}

int lmc_lock_obtain(int fd, char *handle, lmc_error_t *e)
{
  struct timespec start, now;
  struct timespec pause = {0, 20 * 1000};
  int r = lmc_lock_try(fd);

  if (r == 0) {
    clock_gettime(CLOCK_MONOTONIC, &start);
    do {
      /* a signal can end the pause early */
      nanosleep(&pause, NULL);
      if (pause.tv_nsec < 1000 * 1000)
        pause.tv_nsec *= 2;
      r = lmc_lock_try(fd);
      clock_gettime(CLOCK_MONOTONIC, &now);
    } while (r == 0 && (now.tv_sec - start.tv_sec) + (now.tv_nsec - start.tv_nsec) / 1e9 < LMC_LOCK_TIMEOUT);
  }
  if (r == 0)
    return lmc_handle_error_with_err_string("lock", "Another process has the lock of the memory pool", "LockTimedOut",
                                            handle, e);
  return lmc_handle_error(r == -1, "lock", "LockError", handle, e);
}

void lmc_lock_release(int fd)
{
  struct flock fl;

  memset(&fl, 0, sizeof(fl));
  fl.l_type = F_UNLCK;
  fl.l_whence = SEEK_SET;
  fcntl(fd, F_SETLK, &fl);
  pthread_mutex_unlock(&lmc_process_lock);
}

void lmc_lock_close(int fd)
{
  pthread_mutex_lock(&lmc_process_lock);
  close(fd);
  pthread_mutex_unlock(&lmc_process_lock);
}
