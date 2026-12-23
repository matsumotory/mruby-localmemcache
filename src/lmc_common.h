/*
 * Copyright (c) 2009, Sven C. Koehler
 */

#ifndef _LMC_COMMON_H_INCLUDED_
#define _LMC_COMMON_H_INCLUDED_

#define LMC_DB_VERSION 2

extern int lmc_test_crash_enabled;
#ifdef DO_TEST_CRASH
#define LMC_TEST_CRASH lmc_test_crash(__FILE__, __LINE__, __FUNCTION__);
#else
#define LMC_TEST_CRASH
#endif

#ifdef DO_TEST_ALLOC_FAILURE
#define lmc_valloc(base, s) lmc_test_valloc_fail(__FILE__, __LINE__, __FUNCTION__, base, s)
#endif

/*
 * The process can end between any two writes to a pool, and the next one goes on
 * from there. The compiler keeps the writes before this in front of those after.
 */
#define LMC_IN_ORDER __atomic_signal_fence(__ATOMIC_SEQ_CST)

void lmc_test_crash(const char *file, int line, const char *function);
size_t lmc_test_valloc_fail(const char *file, int line, const char *function, void *base, size_t s);
void lmc_clean_string(char *result, const char *source);
int lmc_is_filename(const char *s);
unsigned long lmc_hash(const char *s, size_t l);

#endif
