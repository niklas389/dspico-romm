// SPDX-License-Identifier: MIT
#ifndef ROMM_BGYIELD_H
#define ROMM_BGYIELD_H

// Background work (artwork decoding, save hashing, cache writes) gives way to
// the UI: the threads are cooperative, so a strip animation only runs
// smoothly if nothing else takes long turns while it moves.

#include <stdbool.h>

// Set by the UI while an animation runs. Must be false whenever the UI thread
// itself does long work (it calls the same functions).
extern volatile bool bg_hold;

// Yields. While bg_hold is set, sleeps frame by frame until it clears (at
// most about half a second, so a forgotten flag can't block anything).
void bg_yield(void);

#endif
