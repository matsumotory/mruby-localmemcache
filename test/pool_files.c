/*
** pool_files.c - test helper: the files that the pools of Cache are in
**
** The tests in cache.rb use the module PoolFiles to choose the directory of
** the namespaces (LMC_NAMESPACES_ROOT_PATH), and to make and look at the files
** and links in it.
*/

#include <mruby.h>
#include <mruby/string.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../src/lmc_shm.h"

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
  return pool_files_check(mrb, chown(path, uid, -1), path);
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

void mrb_mruby_cache_gem_test(mrb_state *mrb)
{
  struct RClass *m = mrb_define_module(mrb, "PoolFiles");

  mrb_define_module_function(mrb, m, "setup", pool_files_setup, MRB_ARGS_NONE());
  mrb_define_module_function(mrb, m, "reset", pool_files_reset, MRB_ARGS_NONE());
  mrb_define_module_function(mrb, m, "write", pool_files_write, MRB_ARGS_REQ(3));
  mrb_define_module_function(mrb, m, "read", pool_files_read, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "symlink", pool_files_symlink, MRB_ARGS_REQ(2));
  mrb_define_module_function(mrb, m, "link", pool_files_link, MRB_ARGS_REQ(2));
  mrb_define_module_function(mrb, m, "mkdir", pool_files_mkdir, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "remove", pool_files_remove, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "chown", pool_files_chown, MRB_ARGS_REQ(2));
  mrb_define_module_function(mrb, m, "mode", pool_files_mode, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "umask", pool_files_umask, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "shared_directory?", pool_files_shared_directory_p, MRB_ARGS_REQ(1));
  mrb_define_module_function(mrb, m, "root?", pool_files_root_p, MRB_ARGS_NONE());
}
