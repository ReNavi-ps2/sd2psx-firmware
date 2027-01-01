#pragma once
/* Only one of the two "cores" runs at a time in this test, see card.c. */
typedef struct { void *spin_lock; } critical_section_t;
static inline void critical_section_init(critical_section_t *s) { s->spin_lock = s; }
static inline void critical_section_enter_blocking(critical_section_t *s) { (void)s; __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static inline void critical_section_exit(critical_section_t *s) { (void)s; __atomic_thread_fence(__ATOMIC_SEQ_CST); }
