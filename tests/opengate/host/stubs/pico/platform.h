#pragma once
#define __time_critical_func(name) name
#define __not_in_flash(group)
#define __not_in_flash_func(name) name
#define __no_inline_not_in_flash_func(name) name
static inline void tight_loop_contents(void) {}
