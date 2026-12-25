#include "mruby.h"
#include "mruby/class.h"
#include "mruby/value.h"
#include "mruby/hash.h"
#include "mruby/data.h"
#include "mruby/gc.h"
#include "mruby/variable.h"
#include "mruby/string.h"
#include "mruby/array.h"
#if MRUBY_RELEASE_MAJOR > 3 || (MRUBY_RELEASE_MAJOR == 3 && MRUBY_RELEASE_MINOR >= 2)
#include "mruby/internal.h"
#endif
#include <sys/types.h>
#include <unistd.h>
#include "localmemcache.h"

#define DONE mrb_gc_arena_restore(mrb, 0)

/* :nodoc: */
static size_t size_t_value(mrb_state *mrb, mrb_value i)
{
  if (mrb_nil_p(i)) {
    return 0;
  }
  if (!mrb_fixnum_p(i)) {
    mrb_raise(mrb, E_TYPE_ERROR, "expected an Integer");
  }
  return (size_t)mrb_fixnum(i);
}
/* :nodoc: */
static double double_value(mrb_state *mrb, mrb_value i)
{
  return mrb_nil_p(i) ? 0.0 : mrb_float(mrb_funcall(mrb, i, "to_f", 0));
}

/* :nodoc: */
/*
static char *rstring_ptr(mrb_value s)
{
  char *r = mrb_nil_p(s) ? "nil" : RSTRING_PTR(s);
  return r ? r : "nil";
}
*/

/* :nodoc: */
static char *rstring_ptr_null(mrb_state *mrb, mrb_value s)
{
  if (mrb_nil_p(s)) {
    return NULL;
  }
  if (!mrb_string_p(s)) {
    mrb_raise(mrb, E_TYPE_ERROR, "expected a String");
  }
  return RSTRING_PTR(s);
}

/* :nodoc: */
static int bool_value(mrb_value v)
{
  return (mrb_type(v));
}

/* :nodoc: */
static mrb_value lmc_ruby_string2(mrb_state *mrb, const char *s, size_t l)
{
  return s ? mrb_str_new(mrb, s, l) : mrb_nil_value();
}

/* :nodoc: */
/*
static mrb_value lmc_ruby_string(mrb_state *mrb, const char *s)
{
  return lmc_ruby_string2(mrb, s + sizeof(size_t), *(size_t *)s);
}
*/

typedef struct {
  local_memcache_t *lmc;
  int open;
} rb_lmc_handle_t;

typedef struct {
  char *base;
  mrb_int len;
} mrb_cache_iovec_t;

#define lmc_rb_sym_namespace(mrb) mrb_symbol_value(mrb_intern_lit(mrb, "namespace"))
#define lmc_rb_sym_filename(mrb) mrb_symbol_value(mrb_intern_lit(mrb, "filename"))
#define lmc_rb_sym_size_mb(mrb) mrb_symbol_value(mrb_intern_lit(mrb, "size_mb"))
#define lmc_rb_sym_min_alloc_size(mrb) mrb_symbol_value(mrb_intern_lit(mrb, "min_alloc_size"))
#define lmc_rb_sym_force(mrb) mrb_symbol_value(mrb_intern_lit(mrb, "force"))

static void mrb_cache_str_to_iovec(mrb_state *mrb, mrb_value str, mrb_cache_iovec_t *io)
{
  io->base = mrb_str_to_cstr(mrb, str);
  io->len = RSTRING_LEN(str);
}

/* :nodoc: */
static void __rb_lmc_raise_exception(mrb_state *mrb, const char *error_type, const char *m)
{
  mrb_sym eid;
  mrb_value k;
  eid = mrb_intern_cstr(mrb, error_type);
  k = mrb_mod_cv_get(mrb, mrb_class_get(mrb, "Cache"), eid);
  mrb_raise(mrb, mrb_class_ptr(k), m);
}

/* :nodoc: */
static void rb_lmc_raise_exception(mrb_state *mrb, lmc_error_t *e)
{
  __rb_lmc_raise_exception(mrb, e->error_type, e->error_str);
}

/* :nodoc: */
static local_memcache_t *rb_lmc_check_handle_access(mrb_state *mrb, rb_lmc_handle_t *h)
{
  if (!h || (h->open == 0) || !h->lmc) {
    __rb_lmc_raise_exception(mrb, "MemoryPoolClosed", "Pool is closed");
    return 0;
  }
  return h->lmc;
}

/* :nodoc: */
static void rb_lmc_cache_destructor(mrb_state *mrb, void *p)
{
  rb_lmc_handle_t *h = (rb_lmc_handle_t *)p;

  if (!h)
    return;

  /* The GC calls this. It does not wait for the lock of the pool, and an error cannot be raised here. */
  if (h->open && h->lmc)
    local_memcache_free(h->lmc, NULL);

  mrb_free(mrb, h);
}

#define LMC_CACHE_KEY "$lmc_cache"

static const struct mrb_data_type lmc_cache_type = {LMC_CACHE_KEY, rb_lmc_cache_destructor};

/* :nodoc: */
static void lmc_check_dict(mrb_state *mrb, mrb_value o)
{
  if (mrb_type(o) != MRB_TT_HASH) {
    mrb_raise(mrb, E_ARGUMENT_ERROR, "expected a Hash");
  }
}

/* :nodoc: */
static mrb_value Cache_init(mrb_state *mrb, mrb_value self)
{
  mrb_value o;
  mrb_get_args(mrb, "o", &o);
  lmc_check_dict(mrb, o);
  lmc_error_t e;
  rb_lmc_handle_t *h;

  // size_mb first, because to_f can run Ruby code
  double size_mb = double_value(mrb, mrb_hash_get(mrb, o, lmc_rb_sym_size_mb(mrb)));
  size_t min_alloc_size = size_t_value(mrb, mrb_hash_get(mrb, o, lmc_rb_sym_min_alloc_size(mrb)));
  local_memcache_t *l =
      local_memcache_create(rstring_ptr_null(mrb, mrb_hash_get(mrb, o, lmc_rb_sym_namespace(mrb))),
                            rstring_ptr_null(mrb, mrb_hash_get(mrb, o, lmc_rb_sym_filename(mrb))), size_mb,
                            min_alloc_size, &e);

  if (!l)
    rb_lmc_raise_exception(mrb, &e);

  rb_lmc_cache_destructor(mrb, DATA_PTR(self));
  DATA_TYPE(self) = &lmc_cache_type;
  DATA_PTR(self) = NULL;

  h = (rb_lmc_handle_t *)mrb_malloc(mrb, sizeof(rb_lmc_handle_t));
  if (!h) {
    mrb_raise(mrb, E_RUNTIME_ERROR, "memory allocation error");
  }

  h->lmc = l;
  h->open = 1;

  DATA_PTR(self) = h;

  return self;
}

/* :nodoc: */
static local_memcache_t *get_Cache(mrb_state *mrb, mrb_value self)
{
  rb_lmc_handle_t *h = DATA_PTR(self);
  return rb_lmc_check_handle_access(mrb, h);
}

/*
 * call-seq: Cache.drop(*args)
 *
 * Deletes a memory pool.
 *
 * If you delete a pool and other processes still have handles open on it, the
 * status of these handles becomes undefined.  There's no way for a process to
 * know when a handle is not valid anymore, so only delete a memory pool if
 * you are sure that all handles are closed.
 *
 * valid options for drop are
 * [:namespace]
 * [:filename]
 * [:force]
 *
 * The memory pool must be specified by either setting the :filename or
 * :namespace option.  :force has no effect: it removed locked semaphores,
 * which a pool no longer has.
 */
static mrb_value Cache__drop(mrb_state *mrb, mrb_value self)
{
  mrb_value o;
  mrb_get_args(mrb, "o", &o);
  lmc_check_dict(mrb, o);
  lmc_error_t e;
  if (!local_memcache_drop_namespace(rstring_ptr_null(mrb, mrb_hash_get(mrb, o, lmc_rb_sym_namespace(mrb))),
                                     rstring_ptr_null(mrb, mrb_hash_get(mrb, o, lmc_rb_sym_filename(mrb))),
                                     bool_value(mrb_hash_get(mrb, o, lmc_rb_sym_force(mrb))), &e)) {
    rb_lmc_raise_exception(mrb, &e);
  }
  return mrb_nil_value();
}

/* :nodoc: */
static mrb_value Cache__enable_test_crash(mrb_state *mrb, mrb_value self)
{
  srand(getpid());
  lmc_test_crash_enabled = 1;
  return mrb_nil_value();
}

/* :nodoc: */
static mrb_value Cache__disable_test_crash(mrb_state *mrb, mrb_value self)
{
  lmc_test_crash_enabled = 0;
  return mrb_nil_value();
}

/*
 *  call-seq:
 *     lmc.get(key)   ->   string value or nil
 *     lmc[key]       ->   string value or nil
 *
 *  Retrieve string value from hashtable.
 */
static mrb_value Cache__get(mrb_state *mrb, mrb_value self)
{
  local_memcache_t *lmc = get_Cache(mrb, self);
  size_t l, room;
  char *key;
  char buf[1024];
  mrb_int n_key;
  mrb_value value = mrb_nil_value();

  mrb_get_args(mrb, "s", &key, &n_key);
  /* The String is made without the lock of the pool, because that can call the GC and raise */
  int r = local_memcache_get(lmc, key, n_key, buf, sizeof(buf), &l);
  if (r == 1 && l <= sizeof(buf))
    return mrb_str_new(mrb, buf, l);
  for (room = 0; r == 1 && l > room;) {
    room = l;
    value = mrb_str_new(mrb, NULL, room);
    r = local_memcache_get(lmc, key, n_key, RSTRING_PTR(value), room, &l);
  }
  if (r == -1)
    rb_lmc_raise_exception(mrb, &lmc->error);
  return r == 1 ? mrb_str_resize(mrb, value, l) : mrb_nil_value();
}

/*
 *  call-seq:
 *     lmc.get_by_no_lock(key)   ->   string value or nil
 *
 *  Retrieve string value from hashtable without obtain a semaphore.
 */
static mrb_value Cache__get_by_no_lock(mrb_state *mrb, mrb_value self)
{
  local_memcache_t *lmc = get_Cache(mrb, self);
  size_t l;
  char *key;
  mrb_int n_key;

  mrb_get_args(mrb, "s", &key, &n_key);
  const char *r = __local_memcache_get_by_no_lock(lmc, key, n_key, &l);
  mrb_value rr = lmc_ruby_string2(mrb, r, l);
  return rr;
}

/*
 *  call-seq:
 *     lmc.set(key, value)   ->   Qnil
 *     lmc[key]=value        ->   Qnil
 *
 *  Set value for key in hashtable.  Value and key will be converted to
 *  string.
 */
static mrb_value Cache__set(mrb_state *mrb, mrb_value self)
{
  local_memcache_t *lmc = get_Cache(mrb, self);
  mrb_value key, value;
  mrb_cache_iovec_t k, v;

  mrb_get_args(mrb, "oo", &key, &value);
  if (mrb_type(key) != MRB_TT_STRING || mrb_type(value) != MRB_TT_STRING) {
    mrb_raise(mrb, E_TYPE_ERROR, "both key and value must be STRING");
  }

  mrb_cache_str_to_iovec(mrb, key, &k);
  mrb_cache_str_to_iovec(mrb, value, &v);

  if (!local_memcache_set(lmc, k.base, k.len, v.base, v.len)) {
    rb_lmc_raise_exception(mrb, &lmc->error);
  }
  return mrb_nil_value();
}

/*
 *  call-seq:
 *     lmc.clear -> Qnil
 *
 *  Clears content of hashtable.
 */
static mrb_value Cache__clear(mrb_state *mrb, mrb_value self)
{
  local_memcache_t *lmc = get_Cache(mrb, self);
  if (!local_memcache_clear(lmc))
    rb_lmc_raise_exception(mrb, &lmc->error);
  return mrb_nil_value();
}

/*
 *  call-seq:
 *     lmc.delete(key)   ->   Qnil
 *
 *  Deletes key from hashtable.  The key is converted to string.
 */
static mrb_value Cache__delete(mrb_state *mrb, mrb_value self)
{
  local_memcache_t *lmc = get_Cache(mrb, self);
  char *key;
  mrb_int n_key;

  mrb_get_args(mrb, "s", &key, &n_key);
  int r = local_memcache_delete(lmc, key, n_key);
  if (r == -1)
    rb_lmc_raise_exception(mrb, &lmc->error);
  return mrb_bool_value(r);
}

/*
 *  call-seq:
 *     lmc.close()   ->   Qnil
 *
 *  Releases hashtable.
 */
static mrb_value Cache__close(mrb_state *mrb, mrb_value self)
{
  lmc_error_t e;
  rb_lmc_handle_t *h = DATA_PTR(self);
  local_memcache_t *lmc = rb_lmc_check_handle_access(mrb, h);
  h->open = 0;
  if (!local_memcache_free(lmc, &e))
    rb_lmc_raise_exception(mrb, &e);
  return mrb_nil_value();
}

/*
 *  call-seq:
 *     lmc.size -> number
 *
 *  Number of pairs in the hashtable.
 */
static mrb_value Cache__size(mrb_state *mrb, mrb_value self)
{
  local_memcache_t *lmc = get_Cache(mrb, self);
  if (!lmc_follow(lmc, &lmc->error))
    rb_lmc_raise_exception(mrb, &lmc->error);
  /* another process is about to clear it */
  if (lmc->va_hash == 0)
    return mrb_fixnum_value(0);
  ht_hash_t *ht = lmc->base + lmc->va_hash;
  return mrb_fixnum_value(ht->size);
}

/*
 *  call-seq:
 *     lmc.shm_status -> hash
 *
 *  Some status information on the shared memory:
 *
 *    :total_bytes # the total size of the shm in bytes
 *    :used_bytes  # how many bytes are used in this shm
 *                 # For exmpty namespaces this will reflect the amount
 *                 # of memory used for the hash buckets and some other
 *                 # administrative data structures.
 *    :free_bytes  # how many bytes are free
 */

static mrb_value Cache__shm_status(mrb_state *mrb, mrb_value self)
{
  mrb_value hash = mrb_hash_new(mrb);

  local_memcache_t *lmc = get_Cache(mrb, self);
  if (!lmc_lock_shm_region("shm_status", lmc))
    rb_lmc_raise_exception(mrb, &lmc->error);
  lmc_mem_status_t ms = lmc_status(lmc->base, "shm_status");
  if (!lmc_unlock_shm_region("shm_status", lmc))
    rb_lmc_raise_exception(mrb, &lmc->error);

  mrb_hash_set(mrb, hash, mrb_symbol_value(mrb_intern_cstr(mrb, "free_bytes")), mrb_fixnum_value(ms.total_free_mem));
  mrb_hash_set(mrb, hash, mrb_symbol_value(mrb_intern_cstr(mrb, "total_bytes")), mrb_fixnum_value(ms.total_shm_size));
  mrb_hash_set(mrb, hash, mrb_symbol_value(mrb_intern_cstr(mrb, "used_bytes")),
               mrb_fixnum_value(ms.total_shm_size - ms.total_free_mem));
  mrb_hash_set(mrb, hash, mrb_symbol_value(mrb_intern_cstr(mrb, "free_chunks")), mrb_fixnum_value(ms.free_chunks));
  mrb_hash_set(mrb, hash, mrb_symbol_value(mrb_intern_cstr(mrb, "largest_chunk")), mrb_fixnum_value(ms.largest_chunk));
  return hash;
}

/*
 * internal, do not use
 */
static mrb_value Cache__check_consistency(mrb_state *mrb, mrb_value self)
{
  lmc_error_t e;
  rb_lmc_handle_t *h = DATA_PTR(self);

  return local_memcache_check_consistency(rb_lmc_check_handle_access(mrb, h), &e) ? mrb_true_value()
                                                                                  : mrb_false_value();
}

/*
 * Document-class: Cache
 *
 * <code>Cache</code> provides for a Hashtable of strings in shared
 * memory (via a memory mapped file), which thus can be shared between
 * processes on a computer.  Here is an example of its usage:
 *
 *   $lm = Cache.new :namespace => "viewcounters"
 *   $lm[:foo] = 1
 *   $lm[:foo]          # -> "1"
 *   $lm.delete(:foo)
 *
 * <code>Cache</code> can also be used as a persistent key value
 * database, just use the :filename instead of the :namespace parameter.
 *
 *   $lm = Cache.new :filename => "my-database.lmc"
 *   $lm[:foo] = 1
 *   $lm[:foo]          # -> "1"
 *   $lm.delete(:foo)
 *
 *  == Default sizes of memory pools
 *
 *  The default size for memory pools is 1024 (MB). A pool keeps the size that
 *  it was made with, whatever size a later handle asks for, so choose a size
 *  that will provide enough space for all your data.  You
 *  might consider setting this size to the maximum filesize of your
 *  filesystem.  Also note that while these memory pools may look large on your
 *  disk, they really aren't, because with sparse files only those parts of the
 *  file which contain non-null data actually use disk space.
 *
 *  == Automatic recovery from crashes
 *
 *  In case a process is terminated while accessing a memory pool, the kernel
 *  releases the lock of the pool, and the next process that accesses the pool
 *  resumes the aborted operation first.
 *
 *  == Clearing memory pools
 *
 *  Removing memory pools can be done with Cache.drop(options).
 *
 *  == Environment
 *
 *  If you use the :namespace parameter, the .lmc file for your namespace will
 *  reside in /var/tmp/localmemcache.  This can be overriden by setting the
 *  LMC_NAMESPACES_ROOT_PATH variable in the environment.
 *
 *  == Storing Ruby Objects
 *
 *  If you want to store Ruby objects instead of just strings, consider
 *  using Cache::SharedObjectStorage.
 *
 */
void mrb_mruby_cache_gem_init(mrb_state *mrb)
{
  struct RClass *Cache;
  lmc_init();
  Cache = mrb_define_class(mrb, "Cache", mrb->object_class);
  MRB_SET_INSTANCE_TT(Cache, MRB_TT_DATA);

  mrb_define_method(mrb, Cache, "initialize", Cache_init, MRB_ARGS_REQ(1));

  mrb_define_singleton_method(mrb, (struct RObject *)Cache, "drop", Cache__drop, MRB_ARGS_REQ(1));
  mrb_define_singleton_method(mrb, (struct RObject *)Cache, "disable_test_crash", Cache__disable_test_crash,
                              MRB_ARGS_NONE());
  mrb_define_singleton_method(mrb, (struct RObject *)Cache, "enable_test_crash", Cache__enable_test_crash,
                              MRB_ARGS_NONE());

  mrb_define_method(mrb, Cache, "get", Cache__get, MRB_ARGS_REQ(1));
  mrb_define_method(mrb, Cache, "[]", Cache__get, MRB_ARGS_REQ(1));
  mrb_define_method(mrb, Cache, "get_by_no_lock", Cache__get_by_no_lock, MRB_ARGS_REQ(1));
  mrb_define_method(mrb, Cache, "delete", Cache__delete, MRB_ARGS_REQ(1));
  mrb_define_method(mrb, Cache, "set", Cache__set, MRB_ARGS_REQ(2));
  mrb_define_method(mrb, Cache, "clear", Cache__clear, MRB_ARGS_NONE());
  mrb_define_method(mrb, Cache, "[]=", Cache__set, MRB_ARGS_REQ(2));
  mrb_define_method(mrb, Cache, "close", Cache__close, MRB_ARGS_NONE());
  mrb_define_method(mrb, Cache, "size", Cache__size, MRB_ARGS_NONE());
  mrb_define_method(mrb, Cache, "shm_status", Cache__shm_status, MRB_ARGS_NONE());
  mrb_define_method(mrb, Cache, "check_consistency", Cache__check_consistency, MRB_ARGS_NONE());
  // mrb_define_method(mrb, Cache, "keys", Cache__keys, MRB_ARGS_NONE());
  DONE;
}

void mrb_mruby_cache_gem_final(mrb_state *mrb)
{
}
