// SPDX-License-Identifier: MIT
//
// The save sync decision (see savesync.h), free of I/O so it can be tested on
// the host (tools/hosttest/savesync_host.c).

#include "savesync.h"

#include <string.h>

int ss_decide(bool have_local, bool have_server, const char *local_hash,
              const char *server_hash, bool server_current, const char *base_local,
              const char *base_server)
{
    if (!have_local && !have_server)
        return SS_NONE;
    if (have_local && !have_server)
        return SS_UPLOAD;
    if (!have_local)
        return SS_DOWNLOAD;
    if (server_hash[0] && strcmp(server_hash, local_hash) == 0)
        return SS_IN_SYNC;
    if (!base_local[0])
        return SS_CONFLICT; // Both exist, never synced, different

    bool local_changed = strcmp(local_hash, base_local) != 0;
    // The server side by its own hash when both are known, else by RomM's
    // "current for this device" flag
    bool server_changed = server_hash[0] && base_server[0]
                              ? strcmp(server_hash, base_server) != 0
                              : !server_current;
    if (!local_changed && !server_changed)
        return SS_IN_SYNC;
    if (local_changed && !server_changed)
        return SS_UPLOAD;
    if (!local_changed && server_changed)
        return SS_DOWNLOAD;
    return SS_CONFLICT;
}

const ss_server_save_t *ss_newest(const ss_list_t *l, int rom_id)
{
    const ss_server_save_t *best = NULL;
    for (int i = 0; l && i < l->count; i++)
    {
        const ss_server_save_t *s = &l->v[i];
        if (s->rom_id != rom_id)
            continue;
        // RomM orders a slot by updated_at, which has a resolution of one
        // second; a tie goes to the higher id
        int c = best ? strcmp(s->updated_at, best->updated_at) : 1;
        if (c > 0 || (c == 0 && s->id > best->id))
            best = s;
    }
    return best;
}

bool ss_same_head(bool had_server, const ss_server_save_t *seen,
                  const ss_server_save_t *now)
{
    if (!had_server || !now)
        return false;
    // The same version with the same content. Its updated_at may differ:
    // RomM moves it when another device uploads identical content.
    return now->id == seen->id && strcmp(now->hash, seen->hash) == 0;
}
