// TLS for the Live client on the console (live_host.h's live_host_tls_*), with BearSSL (third_party/bearssl, built by
// tools/build_bearssl.sh). The console has no TLS a title can use, and the SlopBox Live service takes its account
// calls over https only, so HALO3_LIVE_SERVER is https://slopboxlive.com here as on the PC.
//
// The server is verified as the PC verifies it: its chain has to reach one of the roots in x360_tls_roots.h and its
// certificate has to name the host, on the console's own date (the system clock). The random seed comes from the
// system's generator (XeCryptRandom). One connection's state is about 40 KB, allocated while it is open.
#include <xtl.h>
#include <string.h>
#include <stdio.h>

#include "../third_party/bearssl/inc/bearssl.h"
#include "x360_tls_roots.h"

extern "C" {
#include "online/live_host.h"
int port_host_random(void *buffer, unsigned long size);
void lan_host_log(const char *text);
}

// ---- the roots, decoded once into BearSSL's trust anchors ---------------------------------------------------------

namespace {

const unsigned k_roots = sizeof(k_tls_roots) / sizeof(k_tls_roots[0]);
br_x509_trust_anchor g_anchors[k_roots];
unsigned g_anchor_count;
LONG g_anchors_state;   // 0: not decoded, 1: being decoded, 2: ready

struct s_dn_buffer {
    unsigned char *data;
    size_t size, capacity;
};

void dn_append(void *context, const void *data, size_t size)
{
    s_dn_buffer *dn = (s_dn_buffer *)context;
    if (dn->size + size <= dn->capacity)
        memcpy(dn->data + dn->size, data, size);
    dn->size += size;   // past the capacity: the anchor is dropped below
}

// Heap copies of what the decoder gives (its key points into the decoder's own buffers).
unsigned char *heap_copy(const unsigned char *data, size_t size)
{
    unsigned char *copy = (unsigned char *)HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
    if (copy)
        memcpy(copy, data, size);
    return copy;
}

bool decode_anchor(const unsigned char *der, unsigned size, br_x509_trust_anchor *anchor)
{
    static unsigned char dn_data[1024];
    s_dn_buffer dn = { dn_data, 0, sizeof(dn_data) };
    br_x509_decoder_context decoder;
    br_x509_decoder_init(&decoder, dn_append, &dn);
    br_x509_decoder_push(&decoder, der, size);
    const br_x509_pkey *key = br_x509_decoder_get_pkey(&decoder);
    if (!key || br_x509_decoder_last_error(&decoder) != 0 || dn.size > dn.capacity)
        return false;
    memset(anchor, 0, sizeof(*anchor));
    anchor->dn.data = heap_copy(dn.data, dn.size);
    anchor->dn.len = dn.size;
    anchor->flags = BR_X509_TA_CA;
    anchor->pkey.key_type = key->key_type;
    if (key->key_type == BR_KEYTYPE_RSA) {
        anchor->pkey.key.rsa.n = heap_copy(key->key.rsa.n, key->key.rsa.nlen);
        anchor->pkey.key.rsa.nlen = key->key.rsa.nlen;
        anchor->pkey.key.rsa.e = heap_copy(key->key.rsa.e, key->key.rsa.elen);
        anchor->pkey.key.rsa.elen = key->key.rsa.elen;
        return anchor->dn.data && anchor->pkey.key.rsa.n && anchor->pkey.key.rsa.e;
    }
    if (key->key_type == BR_KEYTYPE_EC) {
        anchor->pkey.key.ec.curve = key->key.ec.curve;
        anchor->pkey.key.ec.q = heap_copy(key->key.ec.q, key->key.ec.qlen);
        anchor->pkey.key.ec.qlen = key->key.ec.qlen;
        return anchor->dn.data && anchor->pkey.key.ec.q;
    }
    return false;
}

void anchors_ready()
{
    if (g_anchors_state == 2)
        return;
    if (InterlockedCompareExchange(&g_anchors_state, 1, 0) == 0) {
        unsigned count = 0;
        for (unsigned i = 0; i < k_roots; i++) {
            if (decode_anchor(k_tls_roots[i].der, k_tls_roots[i].size, &g_anchors[count])) {
                count++;
            } else {
                char text[160];
                sprintf_s(text, sizeof(text), "x360: tls: root %s could not be read; left out", k_tls_roots[i].name);
                lan_host_log(text);
            }
        }
        g_anchor_count = count;
        InterlockedExchange(&g_anchors_state, 2);
    } else {
        while (g_anchors_state != 2)
            Sleep(1);
    }
}

// The console's date for the certificates' validity: days since 1 January of year 0, and seconds into that day.
void current_time(uint32_t *days, uint32_t *seconds)
{
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const unsigned __int64 ticks = ((unsigned __int64)now.dwHighDateTime << 32) | now.dwLowDateTime;
    const unsigned __int64 total_seconds = ticks / 10000000u;   // since 1 January 1601
    *days = (uint32_t)(584754u + total_seconds / 86400u);       // 1601-01-01 is day 584754
    *seconds = (uint32_t)(total_seconds % 86400u);
}

} // namespace

// ---- one connection --------------------------------------------------------------------------------------------

struct live_host_tls {
    br_ssl_client_context client;
    br_x509_minimal_context x509;
    unsigned char buffer[BR_SSL_BUFSIZE_BIDI];
    live_host_socket sock;
    unsigned int timeout_ms;
};

namespace {

enum e_pump { k_pump_ready, k_pump_failed, k_pump_closed };

// Moves records between the engine and the socket until the engine can do `wanted` (BR_SSL_SENDAPP, BR_SSL_RECVAPP)
// or, for `wanted` 0, until everything it has to send is sent. Waits on the socket up to the deadline.
e_pump pump(live_host_tls *tls, unsigned wanted, DWORD deadline)
{
    br_ssl_engine_context *engine = &tls->client.eng;
    for (;;) {
        const unsigned state = br_ssl_engine_current_state(engine);
        if (state & BR_SSL_CLOSED)
            return br_ssl_engine_last_error(engine) == BR_ERR_OK ? k_pump_closed : k_pump_failed;
        if (state & BR_SSL_SENDREC) {
            size_t length;
            unsigned char *record = br_ssl_engine_sendrec_buf(engine, &length);
            const int sent = live_host_tcp_send(tls->sock, record, (int)length);
            if (sent > 0) {
                br_ssl_engine_sendrec_ack(engine, (size_t)sent);
                continue;
            }
            if (sent != LIVE_HOST_WOULD_BLOCK)
                return k_pump_failed;
            if ((LONG)(GetTickCount() - deadline) >= 0)
                return k_pump_failed;
            Sleep(2);
            continue;
        }
        if (wanted == 0 || (state & wanted))
            return k_pump_ready;
        if (state & BR_SSL_RECVREC) {
            size_t length;
            unsigned char *record = br_ssl_engine_recvrec_buf(engine, &length);
            const int received = live_host_tcp_recv(tls->sock, record, (int)length);
            if (received > 0) {
                br_ssl_engine_recvrec_ack(engine, (size_t)received);
                continue;
            }
            if (received == 0)
                return k_pump_closed;
            if (received != LIVE_HOST_WOULD_BLOCK)
                return k_pump_failed;
            const DWORD now = GetTickCount();
            if ((LONG)(now - deadline) >= 0)
                return k_pump_failed;
            if (live_host_tcp_wait_readable(tls->sock, deadline - now) < 0)
                return k_pump_failed;
            continue;
        }
        return k_pump_failed;   // the engine wants neither to send nor to receive: nothing more can happen
    }
}

DWORD deadline_after(unsigned int timeout_ms)
{
    return GetTickCount() + (timeout_ms ? timeout_ms : 15000u);
}

} // namespace

extern "C" const char *live_host_tls_connect(live_host_socket sock, const char *host, const char *, unsigned int timeout_ms,
    live_host_tls **out)
{
    *out = 0;
    anchors_ready();
    if (g_anchor_count == 0)
        return "TLS: no root certificates";
    live_host_tls *tls = (live_host_tls *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(live_host_tls));
    if (!tls)
        return "TLS: out of memory";
    tls->sock = sock;
    tls->timeout_ms = timeout_ms;
    br_ssl_client_init_full(&tls->client, &tls->x509, g_anchors, g_anchor_count);
    uint32_t days, seconds;
    current_time(&days, &seconds);
    br_x509_minimal_set_time(&tls->x509, days, seconds);
    br_ssl_engine_set_buffer(&tls->client.eng, tls->buffer, sizeof(tls->buffer), 1);
    unsigned char seed[32];
    port_host_random(seed, sizeof(seed));
    br_ssl_engine_inject_entropy(&tls->client.eng, seed, sizeof(seed));
    SecureZeroMemory(seed, sizeof(seed));
    // More on top (an emulator's system generator can repeat itself): the time base, the clock, this connection's
    // address and a count of connections. BearSSL mixes everything injected into its generator's seed.
    static LONG s_connections;
    struct {
        unsigned __int64 timebase;
        FILETIME now;
        void *where;
        LONG count;
        DWORD ticks, thread;
    } extra;
    extra.timebase = __mftb();
    GetSystemTimeAsFileTime(&extra.now);
    extra.where = tls;
    extra.count = InterlockedIncrement(&s_connections);
    extra.ticks = GetTickCount();
    extra.thread = GetCurrentThreadId();
    br_ssl_engine_inject_entropy(&tls->client.eng, &extra, sizeof(extra));
    if (!br_ssl_client_reset(&tls->client, host, 0)) {
        HeapFree(GetProcessHeap(), 0, tls);
        return "TLS: could not start";
    }
    const e_pump result = pump(tls, BR_SSL_SENDAPP | BR_SSL_RECVAPP, deadline_after(timeout_ms));
    if (result != k_pump_ready) {
        static char reason[160];
        const int error = br_ssl_engine_last_error(&tls->client.eng);
        if (error >= BR_ERR_X509_OK && error < BR_ERR_X509_OK + 64)
            sprintf_s(reason, sizeof(reason), "TLS: %s's certificate was not accepted (BearSSL X.509 error %d, console date "
                "day %u)", host, error, (unsigned)days);
        else if (error == BR_ERR_UNSUPPORTED_VERSION) {
            // Not a TLS record at all: what answered is shown, its first bytes as text where they are printable.
            const unsigned char *head = tls->client.eng.ibuf;
            char shown[6];
            for (int i = 0; i < 5; i++)
                shown[i] = head && head[i] >= 0x20 && head[i] < 0x7f ? (char)head[i] : '.';
            shown[5] = 0;
            sprintf_s(reason, sizeof(reason), "TLS: %s answered with something other than TLS: %02x %02x %02x %02x %02x "
                "\"%s\"", host, head ? head[0] : 0, head ? head[1] : 0, head ? head[2] : 0, head ? head[3] : 0,
                head ? head[4] : 0, shown);
            // The rest of what answered (a web server's status line and headers name it), printable text only.
            char rest[400];
            int got = 0;
            const DWORD until = GetTickCount() + 1500;
            while (got < (int)sizeof(rest) - 1 && (LONG)(GetTickCount() - until) < 0) {
                const int n = live_host_tcp_recv(sock, rest + got, (int)sizeof(rest) - 1 - got);
                if (n > 0)
                    got += n;
                else if (n == LIVE_HOST_WOULD_BLOCK)
                    live_host_tcp_wait_readable(sock, 200);
                else
                    break;
            }
            for (int i = 0; i < got; i++)
                if (rest[i] == '\r' || rest[i] == '\n')
                    rest[i] = '|';
                else if ((unsigned char)rest[i] < 0x20 || (unsigned char)rest[i] >= 0x7f)
                    rest[i] = '.';
            rest[got] = 0;
            char text[480];
            sprintf_s(text, sizeof(text), "x360: tls: the rest of the answer: %s%s", shown, rest);
            lan_host_log(text);
        } else if (error != BR_ERR_OK)
            sprintf_s(reason, sizeof(reason), "TLS: the handshake with %s failed (BearSSL error %d)", host, error);
        else
            sprintf_s(reason, sizeof(reason), "TLS: the connection to %s %s during the handshake", host,
                result == k_pump_closed ? "closed" : "timed out");
        lan_host_log(reason);
        HeapFree(GetProcessHeap(), 0, tls);
        return reason;
    }
    *out = tls;
    return 0;
}

extern "C" int live_host_tls_send(live_host_tls *tls, const void *data, int size)
{
    if (size <= 0)
        return 0;
    const DWORD deadline = deadline_after(tls->timeout_ms);
    br_ssl_engine_context *engine = &tls->client.eng;
    if (pump(tls, BR_SSL_SENDAPP, deadline) != k_pump_ready)
        return LIVE_HOST_FAILED;
    size_t room;
    unsigned char *out = br_ssl_engine_sendapp_buf(engine, &room);
    const size_t n = (size_t)size < room ? (size_t)size : room;
    memcpy(out, data, n);
    br_ssl_engine_sendapp_ack(engine, n);
    br_ssl_engine_flush(engine, 0);
    return pump(tls, 0, deadline) == k_pump_ready ? (int)n : LIVE_HOST_FAILED;
}

extern "C" int live_host_tls_recv(live_host_tls *tls, void *buffer, int size)
{
    if (size <= 0)
        return 0;
    br_ssl_engine_context *engine = &tls->client.eng;
    const e_pump result = pump(tls, BR_SSL_RECVAPP, deadline_after(tls->timeout_ms));
    if (result == k_pump_closed)
        return 0;
    if (result != k_pump_ready)
        return LIVE_HOST_FAILED;
    size_t available;
    unsigned char *in = br_ssl_engine_recvapp_buf(engine, &available);
    const size_t n = (size_t)size < available ? (size_t)size : available;
    memcpy(buffer, in, n);
    br_ssl_engine_recvapp_ack(engine, n);
    return (int)n;
}

extern "C" int live_host_tls_pending(live_host_tls *tls)
{
    return (br_ssl_engine_current_state(&tls->client.eng) & BR_SSL_RECVAPP) != 0;
}

extern "C" void live_host_tls_close(live_host_tls *tls)
{
    if (!tls)
        return;
    // The caller closes the socket: a close_notify is offered without waiting for it to go out.
    br_ssl_engine_close(&tls->client.eng);
    SecureZeroMemory(tls, sizeof(*tls));
    HeapFree(GetProcessHeap(), 0, tls);
}
