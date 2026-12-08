// Halo 3's Live sessions (XSession*) on SlopBox Live, for the console (docs/ONLINE.md, step 3).
//
// The game's session calls (network_managed_session.cpp, online_session_xenon.cpp, online_session_search_xenon.cpp,
// online_arbitration_xenon.cpp, online_statistics_xenon.cpp) reach the x360_XSession* functions here through
// shim/x360_xsession.h, forced into those units (unit-flags.txt). For a player signed in to SlopBox Live a session is
// kept here and told to the SlopBox Live server through live.c (port_live_session_*), as the PC port's
// xlive_offline.cpp does, so console and PC players create, find and join the same sessions. Anything else (no
// SlopBox Live sign-in, or a handle the system made) goes to the system's own call, unchanged.
//
// How a call completes, as on the PC: the session table changes at once on the caller's thread; whatever the server
// must be told or asked is a job on live.c's worker thread, in call order. With an XOVERLAPPED the call returns
// ERROR_IO_PENDING and the job completes it once the server has answered (the game polls with XGetOverlappedResult).
// Without one, a call whose result does not depend on the server returns at once; a search or an arbitration waits
// for the server's answer.
//
// The host address sent to the server is the XNADDR upstream's xnet.c makes (XNetGetTitleXnAddr), which already keeps
// its numbers in the PC's byte order (docs/CROSSPLAY.md), so a PC can read a console's session and the reverse.
#include <xtl.h>
#include <winsockx.h>
#include <string.h>
#include <stdio.h>

extern "C" {
#include "online/live.h"
#include "online/invite.h"
#include "online/lan.h"
const char *lan_host_getenv(const char *name);
void lan_host_log(const char *text);
}

namespace {

// ---- log (HALO3_LIVE_LOG) -------------------------------------------------------------------------------------

bool log_enabled()
{
    static int s_enabled = -1;
    if (s_enabled < 0) {
        const char *log = lan_host_getenv("HALO3_LIVE_LOG");
        s_enabled = log && log[0] && log[0] != '0' ? 1 : 0;
    }
    return s_enabled != 0;
}

void log_call(const char *what, DWORD result)
{
    if (!log_enabled())
        return;
    char text[128];
    sprintf_s(text, sizeof(text), "x360: live: %s -> 0x%08lx", what, (unsigned long)result);
    lan_host_log(text);
}

void log_kid(const char *what, const unsigned char kid[8], DWORD value)
{
    if (!log_enabled())
        return;
    char text[160];
    sprintf_s(text, sizeof(text), "x360: live: %s %02x%02x%02x%02x%02x%02x%02x%02x (%lu)", what, kid[0], kid[1], kid[2],
        kid[3], kid[4], kid[5], kid[6], kid[7], (unsigned long)value);
    lan_host_log(text);
}

// ---- XOVERLAPPED completion ---------------------------------------------------------------------------------

// As XAM completes an overlapped call: XGetOverlappedResult reads InternalLow (the result) and InternalHigh.
void complete_with(PXOVERLAPPED overlapped, DWORD result, DWORD count)
{
    overlapped->InternalHigh = count;
    overlapped->dwExtendedError = result == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(result);
    MemoryBarrier();
    overlapped->InternalLow = result;
    if (overlapped->hEvent)
        SetEvent(overlapped->hEvent);
}

// A call finished on the caller's thread: its result, or ERROR_IO_PENDING with the XOVERLAPPED completed.
DWORD complete(PXOVERLAPPED overlapped, DWORD result)
{
    if (overlapped == 0)
        return result;
    complete_with(overlapped, result, 0);
    return ERROR_IO_PENDING;
}

// The head of every job: its XOVERLAPPED (0: none) and what it completes with when the server does not change it.
struct s_call {
    PXOVERLAPPED overlapped;
    DWORD result;
    const char *name;
};

s_call make_call(const char *name, PXOVERLAPPED overlapped, DWORD result)
{
    s_call call = { overlapped, result, name };
    return call;
}

void finish(const s_call &call, DWORD result)
{
    log_call(call.name, result);
    if (call.overlapped != 0)
        complete_with(call.overlapped, result, 0);
}

// Queues the job (its first member an s_call) on live.c's worker. Returns ERROR_IO_PENDING with an XOVERLAPPED;
// without one, call.result at once, or the job's answer when the caller waits for it.
template <typename T>
DWORD post(void (*run)(const void *), T &job, bool wait)
{
    typedef char job_fits[sizeof(T) <= PORT_LIVE_POST_MAX ? 1 : -1];
    (void)sizeof(job_fits);
    XOVERLAPPED waited;
    if (job.call.overlapped == 0 && wait) {
        memset(&waited, 0, sizeof(waited));
        job.call.overlapped = &waited;
    }
    const PXOVERLAPPED overlapped = job.call.overlapped;
    const DWORD result = job.call.result;
    if (overlapped != 0) {
        overlapped->InternalHigh = 0;
        overlapped->dwExtendedError = 0;
        MemoryBarrier();
        overlapped->InternalLow = ERROR_IO_PENDING;
    }
    if (port_live_on_worker())
        run(&job);
    else
        port_live_post(run, &job, sizeof(job));
    if (overlapped == &waited) {
        while (*(volatile ULONG_PTR *)&waited.InternalLow == ERROR_IO_PENDING)
            Sleep(1);
        return (DWORD)waited.InternalLow;
    }
    return overlapped != 0 ? ERROR_IO_PENDING : result;
}

// ---- the sessions kept here ---------------------------------------------------------------------------------

const DWORD k_session_capacity = 16;
const DWORD k_member_capacity = 32;

struct s_session {
    HANDLE handle;   // 0: a free slot
    DWORD flags, user_index, max_public, max_private;
    XSESSION_STATE state;
    ULONGLONG nonce;
    XSESSION_INFO info;
    DWORD member_count;
    XSESSION_MEMBER members[k_member_capacity];
};

s_session g_sessions[k_session_capacity];
CRITICAL_SECTION g_lock;
volatile LONG g_lock_state;   // 0: not made, 1: being made, 2: ready

void lock()
{
    if (g_lock_state != 2) {
        if (InterlockedCompareExchange(&g_lock_state, 1, 0) == 0) {
            InitializeCriticalSection(&g_lock);
            InterlockedExchange(&g_lock_state, 2);
        }
        while (g_lock_state != 2)
            Sleep(0);
    }
    EnterCriticalSection(&g_lock);
}

void unlock() { LeaveCriticalSection(&g_lock); }

// Under the lock.
s_session *session_of(HANDLE handle)
{
    if (handle == 0)
        return 0;
    for (DWORD i = 0; i < k_session_capacity; i++)
        if (g_sessions[i].handle == handle)
            return &g_sessions[i];
    return 0;
}

// Whether a handle is one of ours (else the system's).
bool ours(HANDLE handle)
{
    lock();
    const bool found = session_of(handle) != 0;
    unlock();
    return found;
}

// Under the lock: another live session with this id (a key shared by two handles stays registered).
bool kid_in_use(const XNKID &kid, const s_session *except)
{
    for (DWORD i = 0; i < k_session_capacity; i++)
        if (&g_sessions[i] != except && g_sessions[i].handle != 0 && g_sessions[i].state != XSESSION_STATE_DELETED &&
            memcmp(g_sessions[i].info.sessionID.ab, kid.ab, sizeof(kid.ab)) == 0)
            return true;
    return false;
}

DWORD members_in(const s_session *session, bool private_slots)
{
    DWORD count = 0;
    for (DWORD i = 0; i < session->member_count; i++)
        if (((session->members[i].dwFlags & XSESSION_MEMBER_FLAGS_PRIVATE_SLOT) != 0) == private_slots)
            count++;
    return count;
}

bool to_live_property(const XUSER_PROPERTY &from, port_live_property &to)
{
    memset(&to, 0, sizeof(to));
    to.id = from.dwPropertyId;
    switch (from.value.type) {
    case XUSER_DATA_TYPE_INT32:  to.type = PORT_LIVE_PROP_INT32;  to.int_val = from.value.nData; return true;
    case XUSER_DATA_TYPE_INT64:  to.type = PORT_LIVE_PROP_INT64;  to.int_val = from.value.i64Data; return true;
    case XUSER_DATA_TYPE_DOUBLE: to.type = PORT_LIVE_PROP_DOUBLE; to.double_val = from.value.dblData; return true;
    case XUSER_DATA_TYPE_FLOAT:  to.type = PORT_LIVE_PROP_FLOAT;  to.double_val = (double)from.value.fData; return true;
    default: return false;
    }
}

// ---- the jobs (on live.c's worker) --------------------------------------------------------------------------

struct s_create_job {
    s_call call;
    unsigned char kid[8];
    DWORD flags, user_index, max_public, max_private;
    XNADDR host;
    XNKEY key;
};

void create_job(const void *data)
{
    const s_create_job &job = *(const s_create_job *)data;
    DWORD result = job.call.result;
    if (port_live_session_create(job.kid, job.flags, job.user_index, port_live_xuid(), (const unsigned char *)&job.host,
            job.key.ab, job.max_public, job.max_private) != 0)
        result = ERROR_FUNCTION_FAILED;
    log_kid("session created on SlopBox Live", job.kid, job.flags);
    finish(job.call, result);
}

enum e_notify { _notify_delete, _notify_start, _notify_end, _notify_modify, _notify_demote };

struct s_notify_job {
    s_call call;
    e_notify kind;
    unsigned char kid[8];
    DWORD flags, max_public, max_private;
};

void notify_job(const void *data)
{
    const s_notify_job &job = *(const s_notify_job *)data;
    DWORD result = job.call.result;
    int rc = 0;
    switch (job.kind) {
    case _notify_demote: port_live_session_demote(job.kid); break;
    case _notify_delete: rc = port_live_session_delete(job.kid); break;
    case _notify_end:    rc = port_live_session_end(job.kid); break;
    case _notify_start:
        rc = port_live_session_start(job.kid);
        if (rc != 0)
            result = ERROR_FUNCTION_FAILED;
        break;
    case _notify_modify:
        rc = port_live_session_modify(job.kid, job.flags, job.max_public, job.max_private);
        if (rc != 0)
            result = ERROR_FUNCTION_FAILED;
        break;
    }
    finish(job.call, result);
}

struct s_members_job {
    s_call call;
    bool join;
    unsigned char kid[8];
    DWORD count;
    unsigned long long xuids[k_member_capacity];
    int private_slots[k_member_capacity];
};

void members_job(const void *data)
{
    const s_members_job &job = *(const s_members_job *)data;
    DWORD result = job.call.result;
    if (job.join) {
        const int rc = port_live_session_join(job.kid, job.xuids, job.private_slots, job.count);
        if (rc != 0 && result == ERROR_SUCCESS)
            result = rc == 1 ? (DWORD)XONLINE_E_SESSION_FULL : ERROR_FUNCTION_FAILED;
    } else {
        port_live_session_leave(job.kid, job.xuids, job.count);
    }
    finish(job.call, result);
}

struct s_migrate_job {
    s_call call;
    unsigned char kid[8];
    DWORD user_index;
    XNADDR host;
    XNKEY key, previous_key;
};

void migrate_job(const void *data)
{
    const s_migrate_job &job = *(const s_migrate_job *)data;
    DWORD result = job.call.result;
    if (port_live_session_migrate(job.kid, job.user_index, port_live_xuid(), (const unsigned char *)&job.host,
            job.key.ab, job.previous_key.ab) != 0)
        result = ERROR_FUNCTION_FAILED;
    finish(job.call, result);
}

// A search's or arbitration's result buffer. The size goes back to the caller only when it waits (no XOVERLAPPED):
// with one, the DWORD may be a local of a frame that is gone by the time the job runs.
struct s_results {
    void *buffer;
    DWORD capacity;
    DWORD *size_out;
};

s_results results_of(void *buffer, DWORD *size, PXOVERLAPPED overlapped)
{
    s_results results = { buffer, *size, overlapped == 0 ? size : 0 };
    return results;
}

const unsigned int k_arbitration_capacity = 16;

struct s_arbitration_job {
    s_call call;
    unsigned char kid[8];
    ULONGLONG nonce;
    s_results results;
};

void arbitration_job(const void *data)
{
    const s_arbitration_job &job = *(const s_arbitration_job *)data;
    port_live_arb_machine machines[k_arbitration_capacity];
    unsigned int machine_count = 0, player_count = 0;
    if (port_live_session_arbitrate(job.kid, job.nonce, machines, k_arbitration_capacity, &machine_count,
            &player_count) != 0) {
        finish(job.call, ERROR_FUNCTION_FAILED);
        return;
    }
    const DWORD needed = (DWORD)sizeof(XSESSION_REGISTRATION_RESULTS) + machine_count * (DWORD)sizeof(XSESSION_REGISTRANT) +
        player_count * (DWORD)sizeof(XUID);
    if (job.results.size_out)
        *job.results.size_out = needed;
    if (job.results.buffer == 0 || job.results.capacity < needed) {
        finish(job.call, ERROR_INSUFFICIENT_BUFFER);
        return;
    }
    PXSESSION_REGISTRATION_RESULTS results = (PXSESSION_REGISTRATION_RESULTS)job.results.buffer;
    XSESSION_REGISTRANT *registrants = (XSESSION_REGISTRANT *)(results + 1);
    XUID *users = (XUID *)(registrants + machine_count);
    results->wNumRegistrants = (WORD)machine_count;
    results->rgRegistrants = machine_count ? registrants : 0;
    for (unsigned int i = 0; i < machine_count; i++) {
        registrants[i].qwMachineID = machines[i].machine_id;
        registrants[i].bTrustworthiness = 1;
        registrants[i].bNumUsers = (BYTE)machines[i].player_count;
        registrants[i].rgUsers = machines[i].player_count ? users : 0;
        for (unsigned int j = 0; j < machines[i].player_count; j++)
            *users++ = machines[i].xuids[j];
    }
    log_kid("arbitration: machines", job.kid, machine_count);
    finish(job.call, ERROR_SUCCESS);
}

const unsigned int k_stats_view_capacity = 16;
const unsigned int k_stats_property_capacity = 128;

struct s_write_stats_job {
    s_call call;
    unsigned char kid[8];
    XUID xuid;
    unsigned int view_count;
    unsigned int view_ids[k_stats_view_capacity];
    unsigned int property_counts[k_stats_view_capacity];
    port_live_property properties[k_stats_property_capacity];
};

void write_stats_job(const void *data)
{
    const s_write_stats_job &job = *(const s_write_stats_job *)data;
    port_live_session_write_stats(job.kid, job.xuid, job.view_count, job.view_ids, job.property_counts, job.properties);
    finish(job.call, job.call.result);
}

const unsigned int k_search_capacity = 50;
const unsigned int k_search_term_capacity = 32;

struct s_search_job {
    s_call call;
    bool by_id;
    unsigned char kid[8];
    DWORD procedure, wanted, users;
    unsigned int property_count, context_count;
    port_live_property properties[k_search_term_capacity];
    port_live_context contexts[k_search_term_capacity];
    s_results results;
};

void search_job(const void *data)
{
    const s_search_job &job = *(const s_search_job *)data;
    // the results are large: kept off the worker's 64 KB stack
    static port_live_search_result s_found[k_search_capacity];
    unsigned int count = 0;
    int ok;
    if (job.by_id) {
        int exists = 0;
        ok = port_live_session_search_by_id(job.kid, &s_found[0], &exists) == 0;
        count = exists ? 1u : 0u;
    } else {
        ok = port_live_session_search(job.procedure, job.wanted, job.users, port_live_xuid(), job.properties,
                 job.property_count, job.contexts, job.context_count, s_found, job.wanted, &count) == 0;
    }
    if (!ok) {
        finish(job.call, ERROR_FUNCTION_FAILED);
        return;
    }
    const DWORD needed = (DWORD)sizeof(XSESSION_SEARCHRESULT_HEADER) + count * (DWORD)sizeof(XSESSION_SEARCHRESULT);
    if (job.results.size_out)
        *job.results.size_out = needed;
    PXSESSION_SEARCHRESULT_HEADER header = (PXSESSION_SEARCHRESULT_HEADER)job.results.buffer;
    if (header == 0 || job.results.capacity < needed) {
        finish(job.call, ERROR_INSUFFICIENT_BUFFER);
        return;
    }
    header->dwSearchResults = count;
    header->pResults = count ? (XSESSION_SEARCHRESULT *)(header + 1) : 0;
    for (unsigned int i = 0; i < count; i++) {
        XSESSION_SEARCHRESULT &result = header->pResults[i];
        memset(&result, 0, sizeof(result));
        memcpy(result.info.sessionID.ab, s_found[i].xnkid, sizeof(result.info.sessionID.ab));
        memcpy(&result.info.hostAddress, s_found[i].xnaddr, sizeof(result.info.hostAddress));
        memcpy(result.info.keyExchangeKey.ab, s_found[i].xnkey, sizeof(result.info.keyExchangeKey.ab));
        result.dwOpenPublicSlots = s_found[i].open_public;
        result.dwOpenPrivateSlots = s_found[i].open_private;
        result.dwFilledPublicSlots = s_found[i].filled_public;
        result.dwFilledPrivateSlots = s_found[i].filled_private;
    }
    if (log_enabled()) {
        char text[96];
        sprintf_s(text, sizeof(text), "x360: live: session search found %u session(s)", count);
        lan_host_log(text);
    }
    finish(job.call, ERROR_SUCCESS);
}

// A state change the server is told about when this console hosts (start, end).
DWORD set_state(HANDLE handle, XSESSION_STATE state, PXOVERLAPPED overlapped)
{
    const bool start = state == XSESSION_STATE_INGAME;
    bool notify = false;
    unsigned char kid[8];
    lock();
    s_session *session = session_of(handle);
    if (session != 0) {
        session->state = state;
        if ((session->flags & XSESSION_CREATE_HOST) != 0) {
            notify = true;
            memcpy(kid, session->info.sessionID.ab, 8);
        }
    }
    unlock();
    if (notify) {
        s_notify_job job;
        memset(&job, 0, sizeof(job));
        job.call = make_call(start ? "XSessionStart" : "XSessionEnd", overlapped, ERROR_SUCCESS);
        job.kind = start ? _notify_start : _notify_end;
        memcpy(job.kid, kid, 8);
        return post(notify_job, job, false);
    }
    return complete(overlapped, session != 0 ? ERROR_SUCCESS : ERROR_INVALID_HANDLE);
}

} // namespace

// ---- the game's calls ---------------------------------------------------------------------------------------

extern "C" DWORD WINAPI x360_XSessionCreate(DWORD flags, DWORD user_index, DWORD max_public, DWORD max_private,
    ULONGLONG *nonce, PXSESSION_INFO info, PXOVERLAPPED overlapped, HANDLE *handle_out)
{
    if (!port_live_signed_in())
        return XSessionCreate(flags, user_index, max_public, max_private, nonce, info, overlapped, handle_out);
    if (handle_out == 0 || nonce == 0 || info == 0)
        return ERROR_INVALID_PARAMETER;

    lock();
    s_session *session = 0;
    for (DWORD i = 0; i < k_session_capacity && session == 0; i++)
        if (g_sessions[i].handle == 0)
            session = &g_sessions[i];
    if (session == 0) {
        unlock();
        return complete(overlapped, ERROR_NOT_ENOUGH_MEMORY);
    }
    memset(session, 0, sizeof(*session));
    session->handle = CreateEventA(0, TRUE, FALSE, 0);
    session->flags = flags;
    session->user_index = user_index;
    session->max_public = max_public;
    session->max_private = max_private;
    session->state = XSESSION_STATE_LOBBY;
    if (flags & XSESSION_CREATE_HOST) {
        // a new session hosted here: an online peer id, its key and nonce, this console as its host
        XNetCreateKey(&session->info.sessionID, &session->info.keyExchangeKey);
        session->info.sessionID.ab[0] = (BYTE)((session->info.sessionID.ab[0] & ~XNET_XNKID_MASK) | XNET_XNKID_ONLINE_PEER);
        XNetGetTitleXnAddr(&session->info.hostAddress);
        XNetRandom((BYTE *)&session->nonce, sizeof(session->nonce));
        *nonce = session->nonce;
        *info = session->info;
    } else {
        // a session another machine hosts: described by the caller (from a search or an invite)
        session->info = *info;
        session->nonce = *nonce;
    }
    const XSESSION_INFO described = session->info;
    *handle_out = session->handle;
    const int registered = XNetRegisterKey(&described.sessionID, &described.keyExchangeKey);
    if (registered != 0 && registered != PORT_LAN_WSAEALREADY) {
        const HANDLE made = session->handle;
        session->handle = 0;
        unlock();
        CloseHandle(made);
        *handle_out = 0;
        return complete(overlapped, ERROR_NOT_ENOUGH_MEMORY);
    }
    unlock();
    port_invite_presence_session((unsigned int)*handle_out, (const unsigned char *)&described, flags,
        (flags & XSESSION_CREATE_HOST) != 0);
    log_kid((flags & XSESSION_CREATE_HOST) ? "XSessionCreate host" : "XSessionCreate join", described.sessionID.ab, flags);

    if (flags & XSESSION_CREATE_HOST) {
        s_create_job job;
        memset(&job, 0, sizeof(job));
        job.call = make_call("XSessionCreate", overlapped, ERROR_SUCCESS);
        memcpy(job.kid, described.sessionID.ab, 8);
        job.flags = flags;
        job.user_index = user_index;
        job.max_public = max_public;
        job.max_private = max_private;
        job.host = described.hostAddress;
        job.key = described.keyExchangeKey;
        return post(create_job, job, false);
    }
    return complete(overlapped, ERROR_SUCCESS);
}

extern "C" DWORD WINAPI x360_XSessionDelete(HANDLE handle, PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionDelete(handle, overlapped);
    bool notify = false;
    unsigned char kid[8];
    lock();
    s_session *session = session_of(handle);
    if (session != 0) {
        const XNKID deleted = session->info.sessionID;
        if (session->flags & XSESSION_CREATE_HOST) {
            notify = true;
            memcpy(kid, deleted.ab, 8);
        }
        session->state = XSESSION_STATE_DELETED;
        session->handle = 0;   // the caller closes the handle
        if (!kid_in_use(deleted, session))
            XNetUnregisterKey(&deleted);
    }
    unlock();
    port_invite_presence_session_deleted((unsigned int)handle);
    if (notify) {
        s_notify_job job;
        memset(&job, 0, sizeof(job));
        job.call = make_call("XSessionDelete", overlapped, ERROR_SUCCESS);
        job.kind = _notify_delete;
        memcpy(job.kid, kid, 8);
        return post(notify_job, job, false);
    }
    return complete(overlapped, ERROR_SUCCESS);
}

extern "C" DWORD WINAPI x360_XSessionStart(HANDLE handle, DWORD flags, PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionStart(handle, flags, overlapped);
    return set_state(handle, XSESSION_STATE_INGAME, overlapped);
}

extern "C" DWORD WINAPI x360_XSessionEnd(HANDLE handle, PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionEnd(handle, overlapped);
    return set_state(handle, XSESSION_STATE_LOBBY, overlapped);
}

extern "C" DWORD WINAPI x360_XSessionModify(HANDLE handle, DWORD flags, DWORD max_public, DWORD max_private,
    PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionModify(handle, flags, max_public, max_private, overlapped);
    bool notify = false;
    unsigned char kid[8];
    DWORD final_flags = 0;
    XSESSION_INFO described;
    memset(&described, 0, sizeof(described));
    lock();
    s_session *session = session_of(handle);
    if (session != 0) {
        // only the modifiers (invites, join via presence, join in progress) may change
        session->flags = (session->flags & ~XSESSION_CREATE_MODIFIERS_MASK) | (flags & XSESSION_CREATE_MODIFIERS_MASK);
        session->max_public = max_public;
        session->max_private = max_private;
        described = session->info;
        final_flags = session->flags;
        if (session->flags & XSESSION_CREATE_HOST) {
            notify = true;
            memcpy(kid, session->info.sessionID.ab, 8);
        }
    }
    unlock();
    if (session == 0)
        return complete(overlapped, ERROR_INVALID_HANDLE);
    port_invite_presence_session((unsigned int)handle, (const unsigned char *)&described, final_flags,
        (final_flags & XSESSION_CREATE_HOST) != 0);
    if (notify) {
        s_notify_job job;
        memset(&job, 0, sizeof(job));
        job.call = make_call("XSessionModify", overlapped, ERROR_SUCCESS);
        job.kind = _notify_modify;
        memcpy(job.kid, kid, 8);
        job.flags = final_flags;
        job.max_public = max_public;
        job.max_private = max_private;
        return post(notify_job, job, false);
    }
    return complete(overlapped, ERROR_SUCCESS);
}

extern "C" DWORD WINAPI x360_XSessionJoinRemote(HANDLE handle, DWORD count, const XUID *xuids, const BOOL *private_slots,
    PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionJoinRemote(handle, count, xuids, private_slots, overlapped);
    s_members_job job;
    memset(&job, 0, sizeof(job));
    job.join = true;
    lock();
    s_session *session = session_of(handle);
    DWORD result = session != 0 ? ERROR_SUCCESS : ERROR_INVALID_HANDLE;
    const DWORD before = session ? session->member_count : 0;
    for (DWORD i = 0; session != 0 && xuids != 0 && i < count && result == ERROR_SUCCESS; i++) {
        bool in_private = private_slots != 0 && private_slots[i];
        bool already = false;
        for (DWORD m = 0; m < session->member_count && !already; m++)
            already = session->members[m].xuidOnline == xuids[i];
        if (!already) {
            if (in_private && members_in(session, true) >= session->max_private)
                in_private = false;
            if (session->member_count == k_member_capacity ||
                members_in(session, in_private) >= (in_private ? session->max_private : session->max_public)) {
                session->member_count = before;
                result = XONLINE_E_SESSION_FULL;
                break;
            }
            XSESSION_MEMBER &member = session->members[session->member_count++];
            memset(&member, 0, sizeof(member));
            member.xuidOnline = xuids[i];
            member.dwUserIndex = XUSER_INDEX_NONE;
            member.dwFlags = in_private ? XSESSION_MEMBER_FLAGS_PRIVATE_SLOT : 0;
        }
        if (job.count < k_member_capacity) {
            job.xuids[job.count] = xuids[i];
            job.private_slots[job.count] = in_private ? 1 : 0;
            job.count++;
        }
    }
    const bool notify = session != 0 && result == ERROR_SUCCESS && job.count > 0;
    if (notify)
        memcpy(job.kid, session->info.sessionID.ab, 8);
    unlock();
    if (notify) {
        job.call = make_call("XSessionJoinRemote", overlapped, result);
        return post(members_job, job, false);
    }
    return complete(overlapped, result);
}

extern "C" DWORD WINAPI x360_XSessionLeaveRemote(HANDLE handle, DWORD count, const XUID *xuids, PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionLeaveRemote(handle, count, xuids, overlapped);
    s_members_job job;
    memset(&job, 0, sizeof(job));
    job.join = false;
    lock();
    s_session *session = session_of(handle);
    for (DWORD i = 0; session != 0 && xuids != 0 && i < count; i++) {
        if (job.count < k_member_capacity)
            job.xuids[job.count++] = xuids[i];
        for (DWORD m = 0; m < session->member_count; m++) {
            if (session->members[m].xuidOnline == xuids[i]) {
                session->members[m] = session->members[--session->member_count];
                break;
            }
        }
    }
    const bool notify = session != 0 && job.count > 0;
    if (notify)
        memcpy(job.kid, session->info.sessionID.ab, 8);
    unlock();
    if (notify) {
        job.call = make_call("XSessionLeaveRemote", overlapped, ERROR_SUCCESS);
        return post(members_job, job, false);
    }
    return complete(overlapped, session != 0 ? ERROR_SUCCESS : ERROR_INVALID_HANDLE);
}

extern "C" DWORD WINAPI x360_XSessionMigrateHost(HANDLE handle, DWORD user_index, PXSESSION_INFO info,
    PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionMigrateHost(handle, user_index, info, overlapped);
    const bool becoming_host = user_index != XUSER_INDEX_NONE;
    if (info == 0 || (becoming_host && user_index >= XUSER_MAX_COUNT))
        return complete(overlapped, ERROR_INVALID_PARAMETER);
    lock();
    s_session *session = session_of(handle);
    if (session == 0) {
        unlock();
        return complete(overlapped, ERROR_INVALID_PARAMETER);
    }
    XSESSION_INFO described = becoming_host ? session->info : *info;
    if (becoming_host) {
        XNetRandom(described.keyExchangeKey.ab, sizeof(described.keyExchangeKey.ab));
        XNetGetTitleXnAddr(&described.hostAddress);
    }
    const XNKID old_kid = session->info.sessionID;
    const XNKEY previous_key = session->info.keyExchangeKey;
    const bool demoting = !becoming_host && (session->flags & XSESSION_CREATE_HOST) != 0;
    if (port_lan_migrate_key(old_kid.ab, described.sessionID.ab, described.keyExchangeKey.ab,
            kid_in_use(old_kid, session) ? 1 : 0) != 0) {
        unlock();
        return complete(overlapped, ERROR_NOT_ENOUGH_MEMORY);
    }
    session->info = described;
    if (becoming_host) {
        session->flags |= XSESSION_CREATE_HOST;
        session->user_index = user_index;
        *info = described;
    } else {
        session->flags &= ~XSESSION_CREATE_HOST;
    }
    const DWORD flags = session->flags;
    unlock();
    port_invite_presence_session((unsigned int)handle, (const unsigned char *)&described, flags, becoming_host);
    log_kid(becoming_host ? "XSessionMigrateHost: hosting" : "XSessionMigrateHost: new host", described.sessionID.ab, flags);
    if (demoting) {
        s_notify_job job;
        memset(&job, 0, sizeof(job));
        job.call = make_call("XSessionMigrateHost", overlapped, ERROR_SUCCESS);
        job.kind = _notify_demote;
        memcpy(job.kid, old_kid.ab, 8);
        return post(notify_job, job, false);
    }
    if (becoming_host) {
        s_migrate_job job;
        memset(&job, 0, sizeof(job));
        job.call = make_call("XSessionMigrateHost", overlapped, ERROR_SUCCESS);
        memcpy(job.kid, described.sessionID.ab, 8);
        job.user_index = user_index;
        job.host = described.hostAddress;
        job.key = described.keyExchangeKey;
        job.previous_key = previous_key;
        return post(migrate_job, job, false);
    }
    return complete(overlapped, ERROR_SUCCESS);
}

extern "C" DWORD WINAPI x360_XSessionGetDetails(HANDLE handle, DWORD *size, XSESSION_LOCAL_DETAILS *details,
    PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionGetDetails(handle, size, details, overlapped);
    if (size == 0)
        return complete(overlapped, ERROR_INVALID_PARAMETER);
    lock();
    s_session *session = session_of(handle);
    if (session == 0) {
        unlock();
        return complete(overlapped, ERROR_INVALID_HANDLE);
    }
    const DWORD needed = sizeof(XSESSION_LOCAL_DETAILS) + session->member_count * sizeof(XSESSION_MEMBER);
    if (details == 0 || *size < needed) {
        *size = needed;
        unlock();
        return complete(overlapped, ERROR_INSUFFICIENT_BUFFER);
    }
    memset(details, 0, sizeof(*details));
    details->dwUserIndexHost = (session->flags & XSESSION_CREATE_HOST) ? session->user_index : XUSER_INDEX_NONE;
    details->dwFlags = session->flags;
    details->dwMaxPublicSlots = session->max_public;
    details->dwMaxPrivateSlots = session->max_private;
    const DWORD used_public = members_in(session, false), used_private = members_in(session, true);
    details->dwAvailablePublicSlots = session->max_public > used_public ? session->max_public - used_public : 0;
    details->dwAvailablePrivateSlots = session->max_private > used_private ? session->max_private - used_private : 0;
    details->dwActualMemberCount = session->member_count;
    details->dwReturnedMemberCount = session->member_count;
    details->eState = session->state;
    details->qwNonce = session->nonce;
    details->sessionInfo = session->info;
    details->pSessionMembers = (XSESSION_MEMBER *)(details + 1);
    memcpy(details->pSessionMembers, session->members, session->member_count * sizeof(XSESSION_MEMBER));
    unlock();
    return complete(overlapped, ERROR_SUCCESS);
}

extern "C" DWORD WINAPI x360_XSessionArbitrationRegister(HANDLE handle, DWORD flags, ULONGLONG nonce, DWORD *size,
    PXSESSION_REGISTRATION_RESULTS results, PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionArbitrationRegister(handle, flags, nonce, size, results, overlapped);
    if (size == 0)
        return complete(overlapped, ERROR_INVALID_PARAMETER);
    s_arbitration_job job;
    memset(&job, 0, sizeof(job));
    lock();
    s_session *session = session_of(handle);
    if (session != 0)
        memcpy(job.kid, session->info.sessionID.ab, 8);
    unlock();
    if (session == 0)
        return complete(overlapped, ERROR_INVALID_HANDLE);
    job.call = make_call("XSessionArbitrationRegister", overlapped, ERROR_SUCCESS);
    job.nonce = nonce;
    job.results = results_of(results, size, overlapped);
    return post(arbitration_job, job, true);
}

extern "C" DWORD WINAPI x360_XSessionWriteStats(HANDLE handle, XUID xuid, DWORD view_count,
    const XSESSION_VIEW_PROPERTIES *views, PXOVERLAPPED overlapped)
{
    if (!ours(handle))
        return XSessionWriteStats(handle, xuid, view_count, views, overlapped);
    s_write_stats_job job;
    memset(&job, 0, sizeof(job));
    lock();
    s_session *session = session_of(handle);
    if (session != 0)
        memcpy(job.kid, session->info.sessionID.ab, 8);
    unlock();
    if (session == 0)
        return complete(overlapped, ERROR_INVALID_HANDLE);
    job.xuid = xuid;
    unsigned int total = 0;
    for (DWORD v = 0; views != 0 && v < view_count && job.view_count < k_stats_view_capacity; v++) {
        job.view_ids[job.view_count] = views[v].dwViewId;
        unsigned int properties = 0;
        for (DWORD p = 0; views[v].pProperties != 0 && p < views[v].dwNumProperties && total < k_stats_property_capacity; p++)
            if (to_live_property(views[v].pProperties[p], job.properties[total])) {
                total++;
                properties++;
            }
        job.property_counts[job.view_count++] = properties;
    }
    job.call = make_call("XSessionWriteStats", overlapped, ERROR_SUCCESS);
    return post(write_stats_job, job, false);
}

extern "C" DWORD WINAPI x360_XSessionSearchByID(XNKID session_id, DWORD user_index, DWORD *size,
    PXSESSION_SEARCHRESULT_HEADER results, PXOVERLAPPED overlapped)
{
    if (!port_live_signed_in())
        return XSessionSearchByID(session_id, user_index, size, results, overlapped);
    if (size == 0)
        return complete(overlapped, ERROR_INVALID_PARAMETER);
    s_search_job job;
    memset(&job, 0, sizeof(job));
    job.call = make_call("XSessionSearchByID", overlapped, ERROR_SUCCESS);
    job.by_id = true;
    memcpy(job.kid, session_id.ab, 8);
    job.results = results_of(results, size, overlapped);
    return post(search_job, job, true);
}

extern "C" DWORD WINAPI x360_XSessionSearchEx(DWORD procedure, DWORD user_index, DWORD wanted, DWORD users,
    WORD property_count, WORD context_count, PXUSER_PROPERTY properties, PXUSER_CONTEXT contexts, DWORD *size,
    PXSESSION_SEARCHRESULT_HEADER results, PXOVERLAPPED overlapped)
{
    if (!port_live_signed_in())
        return XSessionSearchEx(procedure, user_index, wanted, users, property_count, context_count, properties,
            contexts, size, results, overlapped);
    if (size == 0)
        return complete(overlapped, ERROR_INVALID_PARAMETER);
    s_search_job job;
    memset(&job, 0, sizeof(job));
    for (WORD i = 0; properties != 0 && i < property_count && job.property_count < k_search_term_capacity; i++)
        if (to_live_property(properties[i], job.properties[job.property_count]))
            job.property_count++;
    for (WORD i = 0; contexts != 0 && i < context_count && job.context_count < k_search_term_capacity; i++) {
        job.contexts[job.context_count].id = contexts[i].dwContextId;
        job.contexts[job.context_count].value = contexts[i].dwValue;
        job.context_count++;
    }
    job.call = make_call("XSessionSearchEx", overlapped, ERROR_SUCCESS);
    job.procedure = procedure;
    job.wanted = wanted == 0 || wanted > k_search_capacity ? k_search_capacity : wanted;
    job.users = users == 0 ? 1u : users;
    job.results = results_of(results, size, overlapped);
    return post(search_job, job, true);
}
