// SPDX-License-Identifier: MIT
#include "bgyield.h"

#include <nds.h>

volatile bool bg_hold;

void bg_yield(void)
{
    if (!bg_hold)
    {
        cothread_yield();
        return;
    }
    for (int i = 0; i < 30 && bg_hold; i++)
        cothread_yield_irq(IRQ_VBLANK);
}
