#include "test/jemalloc_test.h"

/*
 * TOREVIEW(claude): Exercises arena.<i>.{decay,purge} on all arenas while
 * another thread creates, resets or destroys arenas.  The decaying thread
 * must only see fully initialized arenas, and none that is being reset or
 * was freed.
 */

#define NITERS 200
#define NALLOCS 64

static atomic_b_t stop;

static void
purge_all(const char *cmd) {
	size_t mib[3];
	size_t miblen = ARRAY_SIZE(mib);

	expect_d_eq(mallctlnametomib(cmd, mib, &miblen), 0,
	    "Unexpected mallctlnametomib() failure");
	mib[1] = MALLCTL_ARENAS_ALL;
	expect_d_eq(mallctlbymib(mib, miblen, NULL, NULL, NULL, 0), 0,
	    "Unexpected mallctlbymib() failure");
}

static void *
thd_purge(void *arg) {
	(void)arg;
	while (!atomic_load_b(&stop, ATOMIC_ACQUIRE)) {
		purge_all("arena.0.decay");
		purge_all("arena.0.purge");
	}
	return NULL;
}

static unsigned
arena_create(void) {
	unsigned arena_ind;
	size_t   sz = sizeof(arena_ind);

	expect_d_eq(mallctl("arenas.create", (void *)&arena_ind, &sz, NULL, 0),
	    0, "Unexpected mallctl(\"arenas.create\") failure");
	return arena_ind;
}

static void
arena_alloc_free(unsigned arena_ind) {
	int   flags = MALLOCX_ARENA(arena_ind) | MALLOCX_TCACHE_NONE;
	void *ptrs[NALLOCS];

	for (unsigned i = 0; i < NALLOCS; i++) {
		/* TOREVIEW(claude): Mix small and large size classes. */
		ptrs[i] = mallocx((i % 2 == 0) ? 64 : SC_LARGE_MINCLASS, flags);
		expect_ptr_not_null(ptrs[i], "Unexpected mallocx() failure");
	}
	for (unsigned i = 0; i < NALLOCS; i++) {
		dallocx(ptrs[i], flags);
	}
}

static void
arena_ctl(const char *cmd, unsigned arena_ind) {
	size_t mib[3];
	size_t miblen = ARRAY_SIZE(mib);

	expect_d_eq(mallctlnametomib(cmd, mib, &miblen), 0,
	    "Unexpected mallctlnametomib(\"%s\") failure", cmd);
	mib[1] = (size_t)arena_ind;
	expect_d_eq(mallctlbymib(mib, miblen, NULL, NULL, NULL, 0), 0,
	    "Unexpected mallctlbymib(\"%s\") failure", cmd);
}

static void
run_with_purger(void (*body)(void)) {
	thd_t thd;

	atomic_store_b(&stop, false, ATOMIC_RELAXED);
	thd_create(&thd, thd_purge, NULL);
	body();
	atomic_store_b(&stop, true, ATOMIC_RELEASE);
	thd_join(thd, NULL);
}

static void
destroy_loop(void) {
	for (unsigned i = 0; i < NITERS; i++) {
		unsigned arena_ind = arena_create();
		arena_alloc_free(arena_ind);
		arena_ctl("arena.0.destroy", arena_ind);
	}
}

static void
reset_loop(void) {
	unsigned arena_ind = arena_create();
	for (unsigned i = 0; i < NITERS; i++) {
		arena_alloc_free(arena_ind);
		arena_ctl("arena.0.reset", arena_ind);
	}
	arena_ctl("arena.0.destroy", arena_ind);
}

static void
auto_arena_init_loop(void) {
	unsigned narenas;
	size_t   sz = sizeof(narenas);
	unsigned old_ind;
	size_t   old_sz = sizeof(old_ind);

	expect_d_eq(mallctl("opt.narenas", (void *)&narenas, &sz, NULL, 0), 0,
	    "Unexpected mallctl(\"opt.narenas\") failure");
	expect_d_eq(mallctl("thread.arena", (void *)&old_ind, &old_sz, NULL, 0),
	    0, "Unexpected mallctl(\"thread.arena\") failure");
	/*
	 * TOREVIEW(claude): Binding to an automatic arena that was never used
	 * creates it, without holding ctl_mtx.
	 */
	for (unsigned i = 0; i < narenas; i++) {
		expect_d_eq(mallctl("thread.arena", NULL, NULL, (void *)&i,
		                sizeof(i)),
		    0, "Unexpected mallctl(\"thread.arena\") failure");
		free(mallocx(64, MALLOCX_TCACHE_NONE));
	}
	expect_d_eq(mallctl("thread.arena", NULL, NULL, (void *)&old_ind,
	                sizeof(old_ind)),
	    0, "Unexpected mallctl(\"thread.arena\") failure");
}

TEST_BEGIN(test_decay_all_concurrent_auto_arena_init) {
	run_with_purger(auto_arena_init_loop);
}
TEST_END

TEST_BEGIN(test_decay_all_concurrent_destroy) {
	run_with_purger(destroy_loop);
}
TEST_END

TEST_BEGIN(test_decay_all_concurrent_reset) {
	run_with_purger(reset_loop);
}
TEST_END

int
main(void) {
	return test(test_decay_all_concurrent_auto_arena_init,
	    test_decay_all_concurrent_destroy, test_decay_all_concurrent_reset);
}
