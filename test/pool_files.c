/*
** pool_files.c - test helper: the files that the pools of Cache are in
**
** The tests in cache.rb use the module PoolFiles to choose the directory of
** the namespaces (LMC_NAMESPACES_ROOT_PATH), to make and look at the files and
** links in it, and to use a pool from other processes.
*/

#include <mruby.h>
#include <mruby/string.h>
#include <mruby/array.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include "../src/lmc_shm.h"
#include "../src/localmemcache.h"

static mrb_value pool_files_check(mrb_state *mrb, int ret, const char *what)
{
  if (ret == -1) {
    mrb_raisef(mrb, E_RUNTIME_ERROR, "%S: %S", mrb_str_new_cstr(mrb, what), mrb_str_new_cstr(mrb, strerror(errno)));
  }
  return mrb_nil_value();
}

/* A new directory, which is also the one of the namespaces until reset */
static mrb_value pool_files_setup(mrb_state *mrb, mrb_value self)
{
  char dir[] = "/tmp/mruby-localmemcache-test.XXXXXX";

  if (!mkdtemp(dir)) {
    pool_files_check(mrb, -1, "mkdtemp");
  }
  pool_files_check(mrb, setenv("LMC_NAMESPACES_ROOT_PATH", dir, 1), "setenv");
  return mrb_str_new_cstr(mrb, dir);
}

static mrb_value pool_files_reset(mrb_state *mrb, mrb_value self)
{
  return pool_files_check(mrb, unsetenv("LMC_NAMESPACES_ROOT_PATH"), "unsetenv");
}

static mrb_value pool_files_write(mrb_state *mrb, mrb_value self)
{
  const char *path;
  char *data;
  mrb_int len, mode;
  int fd;

  mrb_get_args(mrb, "zsi", &path, &data, &len, &mode);
  fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  pool_files_check(mrb, fd, path);
  pool_files_check(mrb, write(fd, data, len) == len ? 0 : -1, path);
  pool_files_check(mrb, fchmod(fd, mode), path);
  close(fd);
  return mrb_nil_value();
}

/* The first 64 bytes at most */
static mrb_value pool_files_read(mrb_state *mrb, mrb_value self)
{
  const char *path;
  char data[64];
  int fd, len;

  mrb_get_args(mrb, "z", &path);
  fd = open(path, O_RDONLY);
  pool_files_check(mrb, fd, path);
  len = read(fd, data, sizeof(data));
  close(fd);
  pool_files_check(mrb, len, path);
  return mrb_str_new(mrb, data, len);
}

/* Writes data over the bytes at offset; without data, the file ends there */
static mrb_value pool_files_patch(mrb_state *mrb, mrb_value self)
{
  const char *path;
  char *data = NULL;
  mrb_int offset, len = 0;
  int fd;

  mrb_get_args(mrb, "zi|s", &path, &offset, &data, &len);
  fd = open(path, O_WRONLY);
  pool_files_check(mrb, fd, path);
  if (data)
    pool_files_check(mrb, pwrite(fd, data, len, offset) == len ? 0 : -1, path);
  else
    pool_files_check(mrb, ftruncate(fd, offset), path);
  close(fd);
  return mrb_nil_value();
}

static mrb_value pool_files_symlink(mrb_state *mrb, mrb_value self)
{
  const char *target, *path;

  mrb_get_args(mrb, "zz", &target, &path);
  return pool_files_check(mrb, symlink(target, path), path);
}

static mrb_value pool_files_link(mrb_state *mrb, mrb_value self)
{
  const char *target, *path;

  mrb_get_args(mrb, "zz", &target, &path);
  return pool_files_check(mrb, link(target, path), path);
}

static mrb_value pool_files_mkdir(mrb_state *mrb, mrb_value self)
{
  const char *path;

  mrb_get_args(mrb, "z", &path);
  return pool_files_check(mrb, mkdir(path, 0755), path);
}

static mrb_value pool_files_remove(mrb_state *mrb, mrb_value self)
{
  const char *path;

  mrb_get_args(mrb, "z", &path);
  return mrb_bool_value(remove(path) == 0);
}

static mrb_value pool_files_chown(mrb_state *mrb, mrb_value self)
{
  const char *path;
  mrb_int uid;

  mrb_get_args(mrb, "zi", &path, &uid);
  return pool_files_check(mrb, lchown(path, uid, -1), path);
}

static mrb_value pool_files_mode(mrb_state *mrb, mrb_value self)
{
  const char *path;
  struct stat st;

  mrb_get_args(mrb, "z", &path);
  pool_files_check(mrb, lstat(path, &st), path);
  return mrb_fixnum_value(st.st_mode & 07777);
}

static mrb_value pool_files_umask(mrb_state *mrb, mrb_value self)
{
  mrb_int mask;

  mrb_get_args(mrb, "i", &mask);
  return mrb_fixnum_value(umask(mask));
}

/* Whether the pool takes path as the default directory of the namespaces, which it makes when there is none */
static mrb_value pool_files_shared_directory_p(mrb_state *mrb, mrb_value self)
{
  const char *path;
  int fd;
  lmc_error_t e;

  mrb_get_args(mrb, "z", &path);
  fd = lmc_shm_open_shared_directory(path, &e);
  if (fd != -1) {
    close(fd);
  }
  return mrb_bool_value(fd != -1);
}

static mrb_value pool_files_root_p(mrb_state *mrb, mrb_value self)
{
  return mrb_bool_value(geteuid() == 0);
}

/* The pipe with which a child process tells its parent to go on */
static int pool_files_ready_fd = -1;

/*
 * Runs the block in a child process, as the user uid unless it is nil, and
 * goes on when the child calls PoolFiles.ready or ends. The block must not
 * raise. PoolFiles.result has the String that it returns.
 */
static mrb_value pool_files_start(mrb_state *mrb, mrb_value self)
{
  mrb_value uid, block, ret, values[2];
  int ready[2], out[2];
  char c;
  pid_t pid;

  mrb_get_args(mrb, "o&!", &uid, &block);
  pool_files_check(mrb, pipe(ready), "pipe");
  pool_files_check(mrb, pipe(out), "pipe");
  pid = fork();
  pool_files_check(mrb, pid, "fork");
  if (pid == 0) {
    close(ready[0]);
    close(out[0]);
    pool_files_ready_fd = ready[1];
    if (mrb_nil_p(uid) || (setgid(mrb_fixnum(uid)) == 0 && setuid(mrb_fixnum(uid)) == 0)) {
      ret = mrb_obj_as_string(mrb, mrb_yield(mrb, block, mrb_nil_value()));
      if (write(out[1], RSTRING_PTR(ret), RSTRING_LEN(ret)) == RSTRING_LEN(ret))
        _exit(0);
    }
    _exit(1);
  }
  close(ready[1]);
  close(out[1]);
  while (read(ready[0], &c, 1) == -1 && errno == EINTR)
    ;
  close(ready[0]);
  values[0] = mrb_fixnum_value(pid);
  values[1] = mrb_fixnum_value(out[0]);
  return mrb_ary_new_from_values(mrb, 2, values);
}

static mrb_value pool_files_ready(mrb_state *mrb, mrb_value self)
{
  close(pool_files_ready_fd);
  pool_files_ready_fd = -1;
  return mrb_nil_value();
}

/* Waits for a child of PoolFiles.start: nil when it did not end by itself */
static mrb_value pool_files_result(mrb_state *mrb, mrb_value self)
{
  mrb_value *child;
  mrb_int len;
  char data[256];
  int fd, n, size = 0, status = 0;

  mrb_get_args(mrb, "a", &child, &len);
  fd = mrb_fixnum(child[1]);
  while (size < (int)sizeof(data)) {
    n = read(fd, data + size, sizeof(data) - size);
    if (n == -1 && errno == EINTR)
      continue;
    if (n <= 0)
      break;
    size += n;
  }
  close(fd);
  while (waitpid(mrb_fixnum(child[0]), &status, 0) == -1 && errno == EINTR)
    ;
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    return mrb_nil_value();
  }
  return mrb_str_new(mrb, data, size);
}

static mrb_value pool_files_kill(mrb_state *mrb, mrb_value self)
{
  mrb_value *child;
  mrb_int len;

  mrb_get_args(mrb, "a", &child, &len);
  return pool_files_check(mrb, kill(mrb_fixnum(child[0]), SIGKILL), "kill");
}

static mrb_value pool_files_sleep(mrb_state *mrb, mrb_value self)
{
  mrb_int ms;
  struct timespec left;

  mrb_get_args(mrb, "i", &ms);
  left.tv_sec = ms / 1000;
  left.tv_nsec = ms % 1000 * 1000000;
  while (nanosleep(&left, &left) == -1 && errno == EINTR)
    ;
  return mrb_nil_value();
}

/* Milliseconds */
static mrb_value pool_files_clock(mrb_state *mrb, mrb_value self)
{
  struct timespec now;

  clock_gettime(CLOCK_MONOTONIC, &now);
  return mrb_fixnum_value((mrb_int)now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

static void pool_files_on_alarm(int sig)
{
}

/* SIGALRM each ms milliseconds, as from timer_resolution of nginx; 0 ends it */
static mrb_value pool_files_alarm(mrb_state *mrb, mrb_value self)
{
  mrb_int ms;
  struct sigaction sa;
  struct itimerval it;

  mrb_get_args(mrb, "i", &ms);
  memset(&sa, 0, sizeof(sa));
  sa.sa_handler = pool_files_on_alarm;
  pool_files_check(mrb, sigaction(SIGALRM, &sa, NULL), "sigaction");
  it.it_value.tv_sec = it.it_interval.tv_sec = ms / 1000;
  it.it_value.tv_usec = it.it_interval.tv_usec = ms % 1000 * 1000;
  return pool_files_check(mrb, setitimer(ITIMER_REAL, &it, NULL), "setitimer");
}

/* The pool that this process has locked with PoolFiles.hold */
static local_memcache_t *pool_files_held;

/* Leaves the pool of the namespace name in the middle of an operation */
static mrb_value pool_files_hold(mrb_state *mrb, mrb_value self)
{
  const char *name;
  lmc_error_t e;

  mrb_get_args(mrb, "z", &name);
  pool_files_held = local_memcache_create(name, 0, 1, 0, &e);
  return mrb_bool_value(pool_files_held && lmc_lock_shm_region("test", pool_files_held));
}

/* Ends the operation: false when the pool was not locked any more */
static mrb_value pool_files_release(mrb_state *mrb, mrb_value self)
{
  lmc_error_t e;
  int r = lmc_unlock_shm_region("test", pool_files_held);

  local_memcache_free(pool_files_held, &e);
  pool_files_held = NULL;
  return mrb_bool_value(r);
}

void mrb_mruby_cache_gem_test(mrb_state *mrb)
{
  struct RClass *m = mrb_define_module(mrb, "PoolFiles");

  mrb_define_module_function(mrb, m, "setup", pool_files_setup, MRB_ARGS_NONE());
  mrb_define_module_function(mrb, m, "reset", pool_files_reset, MRB_ARGS_NONE());
  mrb_define_module_function(mrb, m, "write", pool_files_write, MRB_ARGS_REQ(3));
  mrb_define_module_function(mrb, m, "read", pool_files_read, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "patch", pool_files_patch, MRB_ARGS_ARG(2, 1));
  mrb_define_module_function(mrb, m, "symlink", pool_files_symlink, MRB_ARGS_REQ(2));
  mrb_define_module_function(mrb, m, "link", pool_files_link, MRB_ARGS_REQ(2));
  mrb_define_module_function(mrb, m, "mkdir", pool_files_mkdir, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "remove", pool_files_remove, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "chown", pool_files_chown, MRB_ARGS_REQ(2));
  mrb_define_module_function(mrb, m, "mode", pool_files_mode, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "umask", pool_files_umask, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "shared_directory?", pool_files_shared_directory_p, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "root?", pool_files_root_p, MRB_ARGS_NONE());
  mrb_define_module_function(mrb, m, "start", pool_files_start, MRB_ARGS_REQ(1) | MRB_ARGS_BLOCK());
  mrb_define_module_function(mrb, m, "ready", pool_files_ready, MRB_ARGS_NONE());
  mrb_define_module_function(mrb, m, "result", pool_files_result, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "kill", pool_files_kill, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "sleep", pool_files_sleep, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "clock", pool_files_clock, MRB_ARGS_NONE());
  mrb_define_module_function(mrb, m, "alarm", pool_files_alarm, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "hold", pool_files_hold, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "release", pool_files_release, MRB_ARGS_NONE());
}
