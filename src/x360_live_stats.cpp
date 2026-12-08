// SlopBox Live stats for Halo 3's leaderboard reads (docs/ONLINE.md): the matchmaking lobby reads each player's skill
// and experience views (c_statistics_query_overlapped_task, online_statistics_xenon.cpp) before it lets matchmaking
// start. The console's own XUserReadStats asks Microsoft's Live, which has no service behind it here; for a player
// signed in to SlopBox Live the game calls x360_user_read_stats instead (unit-edits.json), which reads them from the
// SlopBox Live server the way the PC port does (port/sdk/online/xlive_offline.cpp, XUserReadStats and
// read_stats_job): the same result layout, filled on live.c's worker, the overlapped call completed from there.
#include <xtl.h>
#include <string.h>
#include <stdio.h>

extern "C" {
#include "online/live.h"
void lan_host_log(const char *text);
}

namespace {

const DWORD k_title_id = 0x4D5307E6u;

struct s_read_stats_job {
    PXOVERLAPPED overlapped;
    DWORD xuid_count;
    XUID *xuids;   // base of the owned allocation, followed by rows, columns and views
    port_live_stats_view *views;
    PXUSER_STATS_READ_RESULTS results;
};

void complete(PXOVERLAPPED overlapped, DWORD result, DWORD count)
{
    overlapped->InternalHigh = count;
    overlapped->dwExtendedError = result == ERROR_SUCCESS ? S_OK : HRESULT_FROM_WIN32(result);
    MemoryBarrier();
    overlapped->InternalLow = result == ERROR_SUCCESS ? ERROR_SUCCESS : ERROR_FUNCTION_FAILED;
    if (overlapped->hEvent)
        SetEvent(overlapped->hEvent);
}

DWORD complete_now(PXOVERLAPPED overlapped, DWORD result)
{
    if (overlapped == 0)
        return result;
    complete(overlapped, result, 0);
    return ERROR_IO_PENDING;
}

void read_stats_job(const void *data)
{
    const s_read_stats_job &job = *(const s_read_stats_job *)data;
    const DWORD count = job.results->dwNumViews;
    XUSER_STATS_VIEW *views = job.results->pViews;
    BYTE *cursor = (BYTE *)(views + count);
    port_live_read_stats(job.xuids, job.xuid_count, job.views, count);
    DWORD rows_found = 0;
    for (DWORD v = 0; v < count; v++) {
        const port_live_stats_view &src = job.views[v];
        XUSER_STATS_VIEW &view = views[v];
        view.dwTotalViewRows = view.dwNumRows = src.row_count;
        view.pRows = src.row_count ? (XUSER_STATS_ROW *)cursor : 0;
        cursor += sizeof(XUSER_STATS_ROW) * src.row_count;
        rows_found += src.row_count;
        for (DWORD r = 0; r < src.row_count; r++) {
            const port_live_stats_row &player = src.rows[r];
            XUSER_STATS_ROW &row = view.pRows[r];
            row.xuid = player.xuid;
            row.dwRank = player.rank;
            row.i64Rating = player.rating;
            memcpy(row.szGamertag, player.gamertag, sizeof(row.szGamertag));
            row.dwNumColumns = player.column_count;
            row.pColumns = player.column_count ? (XUSER_STATS_COLUMN *)cursor : 0;
            cursor += sizeof(XUSER_STATS_COLUMN) * player.column_count;
            for (DWORD c = 0; c < player.column_count; c++) {
                const port_live_property &stat = job.views[v].columns[(SIZE_T)r * src.column_count + c];
                XUSER_STATS_COLUMN &column = row.pColumns[c];
                column.wColumnId = (WORD)stat.id;
                column.Value.type = (BYTE)stat.type;
                switch (stat.type) {
                case XUSER_DATA_TYPE_INT32:  column.Value.nData = (LONG)stat.int_val; break;
                case XUSER_DATA_TYPE_INT64:  column.Value.i64Data = stat.int_val; break;
                case XUSER_DATA_TYPE_DOUBLE: column.Value.dblData = stat.double_val; break;
                case XUSER_DATA_TYPE_FLOAT:  column.Value.fData = (FLOAT)stat.double_val; break;
                }
            }
        }
    }
    HeapFree(GetProcessHeap(), 0, job.xuids);
    char text[112];
    sprintf_s(text, sizeof(text), "x360: live: stats read for %u player(s), %u view(s): %u row(s) from SlopBox Live",
        (unsigned)job.xuid_count, (unsigned)count, (unsigned)rows_found);
    lan_host_log(text);
    if (job.overlapped)
        complete(job.overlapped, ERROR_SUCCESS, 0);
}

} // namespace

extern "C" DWORD x360_user_read_stats(DWORD title_id, DWORD xuid_count, const XUID *xuids, DWORD spec_count,
    const XUSER_STATS_SPEC *specs, PDWORD results_size, PXUSER_STATS_READ_RESULTS results, PXOVERLAPPED overlapped)
{
    if (!port_live_signed_in())
        return XUserReadStats(title_id, xuid_count, xuids, spec_count, specs, results_size, results, overlapped);
    if (!results_size || (xuid_count && !xuids) || (spec_count && !specs))
        return ERROR_INVALID_PARAMETER;

    // The layout xlive_offline.cpp gives: the header, the views, every view's rows, then every row's columns.
    DWORD header = sizeof(XUSER_STATS_READ_RESULTS);
    if (spec_count)
        header += results ? (DWORD)(-(ULONG_PTR)((BYTE *)results + header) & 7) : 7;
    const ULONGLONG rows = (ULONGLONG)spec_count * xuid_count;
    if (rows > 0xffffffffu / sizeof(XUSER_STATS_ROW))
        return ERROR_INVALID_PARAMETER;
    ULONGLONG needed = header + (ULONGLONG)spec_count * sizeof(XUSER_STATS_VIEW) + rows * sizeof(XUSER_STATS_ROW);
    ULONGLONG columns = 0;
    for (DWORD v = 0; v < spec_count; v++) {
        if (needed > 0xffffffffu || specs[v].dwNumColumnIds > XUSER_STATS_ATTRS_IN_SPEC)
            return ERROR_INVALID_PARAMETER;
        const ULONGLONG n = (ULONGLONG)specs[v].dwNumColumnIds * xuid_count;
        columns += n;
        needed += n * sizeof(XUSER_STATS_COLUMN);
    }
    if (needed > 0xffffffffu)
        return ERROR_INVALID_PARAMETER;
    if (!results || *results_size < needed) {
        *results_size = (DWORD)needed;
        return ERROR_INSUFFICIENT_BUFFER;
    }

    *results_size = (DWORD)needed;
    memset(results, 0, (SIZE_T)needed);
    results->dwNumViews = spec_count;
    results->pViews = spec_count ? (XUSER_STATS_VIEW *)((BYTE *)results + header) : 0;
    for (DWORD v = 0; v < spec_count; v++)
        results->pViews[v].dwViewId = specs[v].dwViewId;
    if (!xuid_count || !spec_count || (title_id && title_id != k_title_id))
        return complete_now(overlapped, ERROR_SUCCESS);

    // The query's inputs are copied before the call returns; only the result buffer and the overlapped stay the
    // caller's.
    const ULONGLONG bytes = (ULONGLONG)xuid_count * sizeof(XUID) + rows * sizeof(port_live_stats_row) +
        columns * sizeof(port_live_property) + (ULONGLONG)spec_count * sizeof(port_live_stats_view);
    if (bytes > 0x7fffffffu)
        return ERROR_OUTOFMEMORY;
    s_read_stats_job job;
    job.xuids = (XUID *)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)bytes);
    if (!job.xuids)
        return ERROR_OUTOFMEMORY;
    memcpy(job.xuids, xuids, xuid_count * sizeof(XUID));
    port_live_stats_row *row = (port_live_stats_row *)(job.xuids + xuid_count);
    port_live_property *column = (port_live_property *)(row + (SIZE_T)rows);
    job.views = (port_live_stats_view *)(column + (SIZE_T)columns);
    for (DWORD v = 0; v < spec_count; v++) {
        port_live_stats_view &view = job.views[v];
        view.view_id = specs[v].dwViewId;
        view.column_count = specs[v].dwNumColumnIds;
        view.row_count = 0;
        memcpy(view.column_ids, specs[v].rgwColumnIds, view.column_count * sizeof(WORD));
        view.rows = row;
        view.columns = column;
        row += xuid_count;
        column += (SIZE_T)xuid_count * view.column_count;
    }
    job.overlapped = overlapped;
    job.xuid_count = xuid_count;
    job.results = results;

    if (overlapped == 0) {   // a synchronous read: done here
        read_stats_job(&job);
        return ERROR_SUCCESS;
    }
    overlapped->InternalLow = ERROR_IO_PENDING;
    port_live_post(read_stats_job, &job, sizeof(job));   // always runs it: on the worker, or here if it cannot queue
    return ERROR_IO_PENDING;
}
