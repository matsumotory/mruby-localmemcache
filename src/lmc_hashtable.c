/*
 * Copyright (c) 2009, Sven C. Koehler
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lmc_hashtable.h"
#include "lmc_common.h"

#define LMC_OP_HT_SET 1

typedef struct {
  int op_id;
  size_t va_key;
  size_t va_value;
} lmc_log_ht_set;

size_t lmc_ht_strdup(void *base, const char *s, size_t l)
{
  size_t va_s = lmc_valloc(base, l + sizeof(size_t) + 1);
  if (!va_s) {
    return 0;
  }
  char *p = base + va_s;
  *(size_t *)p = l;
  p += sizeof(size_t);
  memcpy(p, s, l + 1);
  LMC_IN_ORDER;
  return va_s;
}

size_t lmc_string_len(char *s)
{
  return *(size_t *)s;
}
char *lmc_string_data(char *s)
{
  return s + sizeof(size_t);
}

unsigned long ht_hash_key(const char *s, size_t l)
{
  return lmc_hash(s, l) % LMC_HT_BUCKETS;
}

ht_hash_entry_t lmc_null_node = {0, 0, 0};

va_ht_hash_t ht_hash_create(void *base, lmc_error_t *e)
{
  va_ht_hash_t va_ht = lmc_valloc(base, sizeof(ht_hash_t));
  if (!va_ht) {
    LMC_MEMORY_POOL_FULL("ht_hash_create");
    return 0;
  }
  memset(base + va_ht, 0, sizeof(ht_hash_t));
  return va_ht;
}

int ht_hash_destroy(void *base, va_ht_hash_t ht)
{
  // ignore: Hashes are only deleted by deleting the namespace region
  return 1;
}

ht_hash_entry_t *ht_lookup(void *base, va_ht_hash_t va_ht, const char *key, size_t n_key)
{
  va_ht_hash_entry_t va_hr;
  ht_hash_entry_t *hr = &lmc_null_node;
  ht_hash_t *ht = base + va_ht;
  for (va_hr = ht->va_buckets[ht_hash_key(key, n_key)]; va_hr != 0; va_hr = hr->va_next) {
    hr = va_hr ? base + va_hr : 0;
    if (!hr)
      break;
    char *s = base + hr->va_key;
    if (lmc_string_len(s) != n_key || memcmp(lmc_string_data(s), key, n_key) != 0)
      continue;
    return hr;
  }
  return &lmc_null_node;
}

ht_hash_entry_t *ht_lookup2(void *base, va_ht_hash_t va_ht, char *k)
{
  return ht_lookup(base, va_ht, k + sizeof(size_t), *(size_t *)k);
}

const char *ht_get(void *base, va_ht_hash_t va_ht, const char *key, size_t n_key, size_t *n_value)
{
  size_t va = ht_lookup(base, va_ht, key, n_key)->va_value;
  char *r = va ? base + va : 0;
  if (!r)
    return 0;
  *n_value = lmc_string_len(r);
  return lmc_string_data(r);
}

int ht_set(void *base, va_ht_hash_t va_ht, const char *key, size_t n_key, const char *value, size_t n_value,
           lmc_error_t *e)
{
  ht_hash_t *ht = base + va_ht;
  ht_hash_entry_t *hr = ht_lookup(base, va_ht, key, n_key);
  lmc_log_ht_set *l;
  size_t va_key, va_value;
  unsigned v;
  if (hr->va_key == 0) {
    l = (lmc_log_ht_set *)lmc_log_op(base, LMC_OP_HT_SET);
    if ((l->va_value = lmc_ht_strdup(base, value, n_value)) == 0 ||
        (l->va_key = lmc_ht_strdup(base, key, n_key)) == 0) {
      LMC_MEMORY_POOL_FULL("ht_set");
      goto failed;
    }
    va_ht_hash_entry_t va = lmc_valloc(base, sizeof(ht_hash_entry_t));
    hr = va ? base + va : 0;
    if (hr == NULL) {
      LMC_MEMORY_POOL_FULL("ht_set");
      goto failed;
    }
    LMC_TEST_CRASH
    hr->va_key = l->va_key;
    v = ht_hash_key(key, n_key);
    LMC_TEST_CRASH
    hr->va_next = ht->va_buckets[v];
    hr->va_value = l->va_value;
    LMC_IN_ORDER;
    ht->va_buckets[v] = va;
    LMC_IN_ORDER;
    ht->size += 1;
    lmc_log_finish(base);
  } else {
    LMC_TEST_CRASH
    // the entry keeps its value when the pool has no room for the new one
    size_t va_new = lmc_ht_strdup(base, value, n_value);
    if (va_new == 0) {
      LMC_MEMORY_POOL_FULL("ht_set");
      return 0;
    }
    size_t va_old = hr->va_value;
    hr->va_value = va_new;
    LMC_IN_ORDER;
    lmc_free(base, va_old);
  }
  return 1;

failed:
  va_key = l->va_key;
  va_value = l->va_value;
  lmc_log_finish(base);
  LMC_IN_ORDER;
  lmc_free(base, va_key);
  lmc_free(base, va_value);
  return 0;
}

int ht_delete(void *base, va_ht_hash_t va_ht, const char *key, size_t n_key)
{
  va_ht_hash_entry_t va_hr;
  ht_hash_entry_t *hr = &lmc_null_node;
  size_t va_p = 0;
  ht_hash_t *ht = base + va_ht;
  unsigned long k = ht_hash_key(key, n_key);
  for (va_hr = ht->va_buckets[k]; va_hr != 0; va_p = va_hr, va_hr = hr->va_next) {
    hr = va_hr ? base + va_hr : 0;
    if (!hr)
      break;
    char *s = base + hr->va_key;
    if (lmc_string_len(s) != n_key || memcmp(lmc_string_data(s), key, n_key) != 0)
      continue;

    ht_hash_entry_t *p = va_p ? base + va_p : 0;
    if (p) {
      p->va_next = hr->va_next;
    } else {
      ht->va_buckets[k] = hr->va_next;
    }
    LMC_IN_ORDER;
    lmc_free(base, hr->va_key);
    lmc_free(base, hr->va_value);
    lmc_free(base, va_hr);
    ht->size -= 1;
    return 1;
  }
  return 0;
}

int ht_hash_iterate(void *base, va_ht_hash_t va_ht, void *ctx, ht_iter_status_t *s, LMC_ITERATOR_P(iter))
{
  va_ht_hash_entry_t va_hr;
  ht_hash_entry_t *hr = &lmc_null_node;
  ht_hash_t *ht = base + va_ht;
  size_t k;
  size_t item_c = 0;
  size_t slice_counter = 0;
  for (k = s->bucket_ofs; k < LMC_HT_BUCKETS; k++) {
    for (va_hr = ht->va_buckets[k]; va_hr != 0 && hr != NULL; va_hr = hr->va_next) {
      hr = va_hr ? base + va_hr : 0;
      if (s->ofs < ++item_c) {
        iter(ctx, base + hr->va_key, base + hr->va_value);
        if (++slice_counter > 999) {
          s->ofs = item_c;
          return 2;
        }
      }
    }
    ++(s->bucket_ofs);
    s->ofs = 0;
    item_c = 0;
  }
  return 1;
}

int ht_random_pair(void *base, va_ht_hash_t va_ht, char **r_key, size_t *n_key, char **r_value, size_t *n_value)
{
  va_ht_hash_entry_t va_hr;
  ht_hash_t *ht = base + va_ht;
  ht_hash_entry_t *hr = &lmc_null_node;
  size_t k;
  int rk = -1;
  int filled_buckets = 0;
  for (k = 0; k < LMC_HT_BUCKETS; k++) {
    if (ht->va_buckets[k]) {
      filled_buckets++;
    }
  }
  if (filled_buckets == 0) {
    *r_key = 0x0;
    r_value = 0x0;
    return 0;
  }
  int bnr = rand() % filled_buckets;
  for (k = 0; k < LMC_HT_BUCKETS; k++) {
    if (ht->va_buckets[k] && bnr-- < 1) {
      rk = k;
      break;
    }
  }
  if (rk == -1) {
    printf("WHOA: Bucket not found!\n");
    abort();
  }
  int pair_counter = 0;
  hr = &lmc_null_node;
  for (va_hr = ht->va_buckets[rk]; va_hr != 0 && hr != NULL; va_hr = hr->va_next) {
    hr = va_hr ? base + va_hr : 0;
    pair_counter++;
  }
  int random_pair = rand() % pair_counter;
  hr = &lmc_null_node;
  for (va_hr = ht->va_buckets[rk]; va_hr != 0 && hr != NULL; va_hr = hr->va_next) {
    hr = va_hr ? base + va_hr : 0;
    if (random_pair-- < 1) {
      char *k = base + hr->va_key;
      char *v = base + hr->va_value;
      *r_key = lmc_string_data(k);
      *n_key = lmc_string_len(k);
      *r_value = lmc_string_data(v);
      *n_value = lmc_string_len(v);
      return 1;
    }
  }
  printf("whoa no random entry found!\n");
  abort();
  return 0;
}

int ht_check_memory(void *base, va_ht_hash_t va_ht)
{
  char *bf = lmc_um_new_mem_usage_bitmap(base);
  if (!bf)
    return 0;
  va_ht_hash_entry_t va_hr;
  ht_hash_entry_t *hr = &lmc_null_node;
  ht_hash_t *ht = base + va_ht;
  if (!lmc_um_mark_allocated(base, bf, va_ht))
    goto failed;
  size_t k;
  for (k = 0; k < LMC_HT_BUCKETS; k++) {
    for (va_hr = ht->va_buckets[k]; va_hr != 0 && hr != NULL; va_hr = hr->va_next) {
      hr = va_hr ? base + va_hr : 0;
      if (!hr)
        goto next_bucket;
      if (!(lmc_um_mark_allocated(base, bf, va_hr) && lmc_um_mark_allocated(base, bf, hr->va_key) &&
            lmc_um_mark_allocated(base, bf, hr->va_value)))
        goto failed;
    }
  next_bucket:
    continue;
  }
  lmc_um_find_leaks(base, bf);
  free(bf);
  return 1;
failed:
  free(bf);
  return 0;
}

/* Marks the memory at va in the bitmap bf: false when it is not that of one string or entry */
static int ht_mark_used(void *base, char *bf, size_t va)
{
  return va >= sizeof(lmc_mem_descriptor_t) + sizeof(size_t) && lmc_is_va_valid(base, va) &&
         lmc_um_mark_allocated(base, bf, va);
}

/*
 * Makes the list of the free memory again, which can be half changed after a
 * process that ended: what the hashtable does not use is free. Counts the
 * entries as well.
 */
int ht_rebuild(void *base, va_ht_hash_t va_ht)
{
  lmc_mem_descriptor_t *md = base;
  ht_hash_t *ht = base + va_ht;
  ht_hash_entry_t *hr;
  va_ht_hash_entry_t va_hr;
  size_t k, size = 0;
  char *bf = lmc_um_new_bitmap(base);
  if (!bf)
    return 0;
  if (!ht_mark_used(base, bf, va_ht))
    goto failed;
  for (k = 0; k < LMC_HT_BUCKETS; k++) {
    for (va_hr = ht->va_buckets[k]; va_hr != 0; va_hr = hr->va_next) {
      if (!ht_mark_used(base, bf, va_hr))
        goto failed;
      hr = base + va_hr;
      if (!ht_mark_used(base, bf, hr->va_key) || !ht_mark_used(base, bf, hr->va_value))
        goto failed;
      size++;
    }
  }
  md->first_free = 0;
  lmc_um_find_leaks(base, bf);
  ht->size = size;
  free(bf);
  return 1;
failed:
  free(bf);
  return 0;
}
