/* The C-stack guard's check (2026-12-30, be_cstack.c; not upstream Berry):
 * raise runtime_error where Berry recurses in C, before the task's stack
 * runs out. */
#ifndef BE_CSTACK_H
#define BE_CSTACK_H

#include "berry.h"

int berry_port_cstack_low(void);

#define BE_CSTACK_CHECK(vm)                                                 \
    do                                                                      \
    {                                                                       \
        if (berry_port_cstack_low())                                        \
        {                                                                   \
            be_raise((vm), "runtime_error", "nesting too deep for the stack"); \
        }                                                                   \
    } while (0)

#endif
