// cvnet.c -- see cvnet.h. The cart's side of Parrot Wi-Fi's protocol
// (PROTOCOL.md in the parrot-wifi repository): frames over the adapter's
// serial port (cvnet_pvt.h), one request at a time, a fetch's body to the
// plugin or into a file on the card, with its SHA-256; from protocol 2,
// setup from a phone, BOOTSEL, FujiNet's network device (FUJI, FUJI RESET
// and its events) and TNFS, and from Parrot Wi-Fi 0.2.2 TNFS folders, the
// Wi-Fi details and power save, as HELLO's features say.
//
// Portable C: the cart builds it with the port in cvusb_net.c and the
// RP2350's SHA-256 block (CVNET_HW_SHA, pico_sha256); the kit's models
// build it with their own port and the software SHA-256 below.
#include "cvnet.h"

#include <string.h>

#include "pico/time.h"

#include "cvnet_pvt.h"

#if CVNET_HW_SHA
#include "pico/sha256.h"
#endif

#define SOF         0xA5
#define PAYLOAD_MAX 1024
#define WINDOW      4096u               // body bytes the adapter may send before an ACK
#define ACK_AT      1024u               // ACK once this much has been dealt with
#define URL_MAX     1000
#define NETS_MAX    24
#define DATA_BUDGET 4096u               // body bytes dealt with in one cvnet_poll()

enum { T_HELLO = 1, T_STATUS, T_SCAN, T_JOIN, T_FORGET, T_GET, T_ACK, T_CANCEL };
enum { R_HELLO = 0x81, R_STATUS, R_SCAN, R_JOIN, R_FORGET, R_HEAD, R_DATA, R_END, R_EVENT = 0xC2, R_ERROR = 0xFF };
// protocol 2 (PROTOCOL.md "Protocol 2", "Setup", "BOOTSEL", "Wi-Fi details", "FujiNet", "TNFS folders")
enum { T_SETUP = 0x09, T_SETUP_STOP = 0x0A, T_BOOTSEL = 0x0B, T_WIFI_INFO = 0x0C, T_POWER_SAVE = 0x0D,
       T_FUJI = 0x10, T_FUJI_RESET, T_TNFS_GET, T_TNFS_STAT, T_TNFS_OPENDIR, T_TNFS_READDIR, T_TNFS_CLOSEDIR };
enum { R_SETUP = 0x89, R_SETUP_STOP = 0x8A, R_BOOTSEL = 0x8B, R_WIFI_INFO = 0x8C, R_POWER_SAVE = 0x8D,
       R_FUJI = 0x90, R_FUJI_RESET, R_TNFS_STAT = 0x93, R_TNFS_OPENDIR, R_TNFS_READDIR,
       R_SETUP_EVENT = 0xC3, R_FUJI_EVENT = 0xC8 };
#if CVNET_SEND
// Transmit Files' page (PROTOCOL.md "Send", Parrot Wi-Fi 0.3.0; FILE, DATA and TOOK 0.4.0)
enum { T_SEND_START = 0x20, T_SEND_STOP, T_SEND_INFO, T_SEND_ANSWER, T_SEND_ACK, T_SEND_FILE, T_SEND_DATA };
enum { R_SEND_START = 0xA0, R_SEND_STOP, R_SEND_INFO,
       R_SEND_EVENT = 0xD0, R_ASK, R_PART, R_PART_DATA, R_PART_END, R_SEND_TOOK };
#define INFO_PIECE  1000u               // cvnet_send_info()'s text, this much in a frame
#endif
#if CVNET_PRINT
// AirPrint printers (PROTOCOL.md "Print", Parrot Wi-Fi 0.5.0)
enum { T_PRINT_FIND = 0x28, T_PRINT_OPEN, T_PRINT_JOB, T_PRINT_DATA, T_PRINT_END, T_PRINT_STATUS, T_PRINT_STOP };
enum { R_PRINT_FIND = 0xA8, R_PRINT_OPEN, R_PRINT_JOB, R_PRINT_STATUS = 0xAD, R_PRINT_STOP, R_PRINTER = 0xD8, R_PRINT_TOOK };
#define PRINT_MAX   150000000u          // (the adapter's own limits are shorter)
#endif
#define PROTOCOL    2                   // the newest cvnet.c speaks
#define E_PAYLOAD   2                   // ERROR's bad payload

// the times, in microseconds
#define HELLO_EVERY   500000u           // HELLO again, until it answers
#define HELLO_TRIES   20                // then it isn't an adapter (until it's plugged in again)
#define STATUS_EVERY  3000000u          // STATUS when nothing else is going on
#define SILENT_MAX    10000000u         // asked and nothing back: the adapter is gone (asked again)
#define SCAN_MAX      15000000u
#define JOIN_MAX      45000000u
#define FORGET_MAX    5000000u
#define SETUP_MAX     10000000u
#define GET_IDLE_MAX  45000000u         // a fetch with nothing coming (the adapter's own limit is 30 s)
#define STAT_MAX      30000000u         // a TNFS STAT (the adapter's: 6 tries, up to 3 s apart)
#define FUJI_MAX      30000000u         // a FujiNet transaction (the adapter's longest wait is 10 s)
#define DIR_MAX       60000000u         // a TNFS folder's OPENDIR or READDIR (the adapter's: 6 tries, up to 3 s apart, a step)

// ---- SHA-256 ------------------------------------------------------------------------------
#if CVNET_HW_SHA
static pico_sha256_state_t sha_hw;
static bool sha_on;

static bool sha_start(void) {
    if (sha_on) pico_sha256_finish(&sha_hw, NULL);
    sha_on = false;
    for (int k = 0; k < 100; k++) {             // (the block is shared: wait a moment for it)
        if (pico_sha256_try_start(&sha_hw, SHA256_BIG_ENDIAN, false) == PICO_OK) return sha_on = true;
        busy_wait_us_32(100);
    }
    return false;
}
static void sha_add(const uint8_t *d, uint32_t n) { if (sha_on) pico_sha256_update(&sha_hw, d, n); }
static void sha_end(uint8_t out[32]) {
    if (!sha_on) return;
    sha_on = false;
    if (!out) {
        pico_sha256_finish(&sha_hw, NULL);
        return;
    }
    sha256_result_t r;
    pico_sha256_finish(&sha_hw, &r);
    memcpy(out, r.bytes, 32);
}
#else
static struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t buf[64];
    uint32_t fill;
} sha_sw;

static const uint32_t sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(const uint8_t *p) {
    uint32_t w[64], a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = sha_sw.h[0], b = sha_sw.h[1], c = sha_sw.h[2], d = sha_sw.h[3];
    e = sha_sw.h[4], f = sha_sw.h[5], g = sha_sw.h[6], h = sha_sw.h[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = h + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + sha_k[i] + w[i];
        const uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g, g = f, f = e, e = d + t1, d = c, c = b, b = a, a = t1 + t2;
    }
    sha_sw.h[0] += a, sha_sw.h[1] += b, sha_sw.h[2] += c, sha_sw.h[3] += d;
    sha_sw.h[4] += e, sha_sw.h[5] += f, sha_sw.h[6] += g, sha_sw.h[7] += h;
}

static bool sha_on;

static bool sha_start(void) {
    static const uint32_t h0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(sha_sw.h, h0, sizeof h0);
    sha_sw.len = 0;
    sha_sw.fill = 0;
    return sha_on = true;
}

static void sha_feed(const uint8_t *d, uint32_t n) {
    sha_sw.len += n;
    while (n) {
        uint32_t m = 64 - sha_sw.fill;
        if (m > n) m = n;
        memcpy(sha_sw.buf + sha_sw.fill, d, m);
        sha_sw.fill += m, d += m, n -= m;
        if (sha_sw.fill == 64) {
            sha_block(sha_sw.buf);
            sha_sw.fill = 0;
        }
    }
}

static void sha_add(const uint8_t *d, uint32_t n) { if (sha_on) sha_feed(d, n); }

static void sha_end(uint8_t out[32]) {
    if (!sha_on) return;
    sha_on = false;
    if (!out) return;
    const uint64_t bits = sha_sw.len * 8;
    uint8_t pad = 0x80;
    sha_feed(&pad, 1);
    pad = 0;
    while (sha_sw.fill != 56) sha_feed(&pad, 1);
    uint8_t len[8];
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_feed(len, 8);
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 4; k++) out[4 * i + k] = (uint8_t)(sha_sw.h[i] >> (24 - 8 * k));
}
#endif

// ---- the state ----------------------------------------------------------------------------
typedef struct {
    uint32_t port;                      // cvnet_port_id() as last seen
    uint8_t adapter;                    // A_*
    uint8_t hello_tries, hello_tag, status_tag, next_tag;
    uint32_t hello_at, status_at, heard_at, asked_at;   // asked_at: 0 when nothing is owed
    char version[17];
    uint8_t protocol;                   // the adapter's: 1 or 2
    bool hello_v1;                      // it said bad payload to HELLO [2]: an empty HELLO now
    uint16_t features;                  // CVNET_FEAT_*, protocol 2's
    cvnet_setup_t setup;
    cvnet_wifi_t wifi;
    // FujiNet: the transaction out (its own tag, beside the request's)
    uint8_t fuji_tag;                   // 0: none out
    int fuji_result;                    // CVNET_BUSY while out
    uint32_t fuji_since;
    cvnet_fuji_answer_t fuji_ans;
    uint8_t *fuji_data;
    uint16_t fuji_max;
    uint8_t fuji_events;
    cvnet_stat_t stat;
    // TNFS folders: the last OPENDIR, and the entries of the last READDIR in the plugin's buffer
    cvnet_dir_t listing;
    uint8_t *dir_buf;
    uint16_t dir_size, dir_at;
    uint8_t dir_left;
    bool dir_end, dir_open;
    cvnet_wifi_info_t *info;            // cvnet_wifi_info()'s, until its reply
    // the frame coming in: in_have bytes of it, from its SOF
    uint16_t in_have;
    uint8_t in[5 + PAYLOAD_MAX + 2];
    // the request
    int result;
    cvnet_job_t job;
    uint8_t tag;                        // the request's, 0 when none runs
    uint32_t deadline_us, since;        // its limit: since when, how long
    uint8_t out[5 + PAYLOAD_MAX + 2];   // its frame, while the port has no room for it
    uint16_t out_len;
    uint32_t unacked;                   // body bytes dealt with and not yet acknowledged
    uint32_t budget;
    cvnet_net_t nets[NETS_MAX];
    uint8_t nnets;
    cvnet_sink_t fn;
    void *ctx;
    uint32_t max;
#if CVNET_SEND
    cvnet_send_t page;                  // Transmit Files' page, as the adapter last told
    const cvnet_send_handlers_t *on;
    void *on_ctx;
    uint8_t part;                       // the part coming in: its id, 0 with none
    uint32_t part_unacked;
    uint8_t give;                       // the part going out: its request's id, 0 with none
    uint32_t give_left, give_unacked;
    const char *text;                   // cvnet_send_info()'s, still being sent
    uint16_t text_len, text_at;
#endif
#if CVNET_PRINT
    cvnet_printer_t printer;
    void (*found)(void *ctx, const char *name);
    void *found_ctx;
    uint8_t print;                      // the page going out: 0 none, 1 asked, 2 it's wanted, 3 its end has gone
    uint32_t print_unacked;
#endif
#if CVNET_CARD
    fs_t *fs;
    char dir[128];
    uint16_t name[64];
    int nname;
    uint32_t size;
    bool check_sha;
    uint8_t want[32];
    uint32_t fill, sec, nsec;           // the sector being filled; next to write; sectors read back
    uint8_t buf[512];
#endif
} cvnet_state_t;

#if CVNET_EXT_MEM
_Static_assert(((sizeof(cvnet_state_t) + 7u) & ~7u) + CVNET_PORT_MEM <= CVNET_MEM_SIZE, "cvnet_memory(): CVNET_MEM_SIZE");
static cvnet_state_t *cvnet_m;          // (cvnet_memory(); nothing runs before it)
#define n (*cvnet_m)

void cvnet_memory(void *mem) {
    memset(mem, 0, CVNET_MEM_SIZE);
    cvnet_m = (cvnet_state_t *)mem;
    cvnet_port_memory((uint8_t *)mem + ((sizeof(cvnet_state_t) + 7u) & ~7u));
}
#else
static cvnet_state_t n;
#endif

enum { A_NONE, A_HELLO, A_READY, A_NOT_ONE };

// ---- frames -------------------------------------------------------------------------------
static uint16_t crc16(const uint8_t *p, uint32_t len) {
    uint16_t c = 0xFFFF;
    while (len--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int k = 0; k < 8; k++) c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x1021 : c << 1);
    }
    return c;
}

static uint32_t now(void) { return time_us_32(); }

static uint8_t new_tag(void) {
    if (++n.next_tag == 0) n.next_tag = 1;
    return n.next_tag;
}

// a frame into buf (room for 5 + len + 2): its length
static uint16_t frame(uint8_t *buf, uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    buf[0] = SOF;
    buf[1] = type;
    buf[2] = tag;
    buf[3] = (uint8_t)len;
    buf[4] = (uint8_t)(len >> 8);
    if (len) memcpy(buf + 5, p, len);
    const uint16_t c = crc16(buf + 1, 4u + len);
    buf[5 + len] = (uint8_t)c;
    buf[6 + len] = (uint8_t)(c >> 8);
    return (uint16_t)(7 + len);
}

// a short frame now, if the port has room
static bool send_now(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    uint8_t b[32];
    if (len > sizeof b - 7) return false;
    const uint16_t k = frame(b, type, tag, p, len);
    return cvnet_port_write(b, k);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24);
}
static uint32_t get32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

// a string of the payload (length byte first) into s (room for max+1), '?' outside ASCII: bytes used, 0 if short
static int get_str(const uint8_t *p, int left, char *s, int max) {
    if (left < 1 || p[0] + 1 > left) return 0;
    int k = p[0] < max ? p[0] : max;
    for (int i = 0; i < k; i++) s[i] = p[1 + i] >= 32 && p[1 + i] < 127 ? (char)p[1 + i] : '?';
    s[k] = 0;
    return 1 + p[0];
}

// ---- the request's end --------------------------------------------------------------------
#if CVNET_CARD
static void file_drop(void) {
    if (n.fs && n.nname) fs_delete(n.fs, n.dir, n.name, n.nname);
    n.nname = 0;
}
#endif

static void finish(int result) {
    if (!n.tag && n.result != CVNET_BUSY) return;
    const bool fetch = n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE;
    if (fetch) sha_end(result == CVNET_OK ? n.job.sha256 : NULL);
#if CVNET_CARD
    if (n.job.kind == CVNET_JOB_FILE && result != CVNET_OK) file_drop();
    n.nname = 0;
#endif
    n.result = result;
    n.tag = 0;
    n.out_len = 0;
    n.deadline_us = 0;
    n.fn = NULL;
#if CVNET_PRINT
    n.print = 0;
#endif
}

// a fetch the cart stops: CANCEL, and it ends now (the adapter's END for it is then ignored)
static void stop_fetch(int result) {
    send_now(T_CANCEL, new_tag(), NULL, 0);
    finish(result);
}

// ---- the replies --------------------------------------------------------------------------
static void status_block(const uint8_t *p, int left) {
    if (left < 9) return;
    cvnet_wifi_t w;
    memset(&w, 0, sizeof w);
    w.state = p[0];
    w.why = p[1];
    w.rssi = (int8_t)p[2];
    w.saved = p[3] != 0;
    memcpy(w.ip, p + 4, 4);
    get_str(p + 8, left - 8, w.ssid, 32);
    n.wifi = w;
}

#if CVNET_CARD
// the body into the file: a sector at a time
static bool file_data(const uint8_t *d, uint32_t len) {
    while (len) {
        uint32_t m = 512 - n.fill;
        if (m > len) m = len;
        memcpy(n.buf + n.fill, d, m);
        n.fill += m, d += m, len -= m;
        if (n.fill == 512) {
            if (fs_write_sec(n.fs, n.sec, n.buf) != FS_OK) return false;
            n.sec++;
            n.fill = 0;
        }
    }
    return true;
}
#endif

static void got_data(const uint8_t *d, uint16_t len) {
    if (n.job.kind != CVNET_JOB_GET && n.job.kind != CVNET_JOB_FILE) return;
    n.job.phase = CVNET_PHASE_RECEIVING;
    if (n.job.kind == CVNET_JOB_GET) {
        if (n.job.got + len > n.max) { stop_fetch(CVNET_E_TOO_BIG); return; }
        sha_add(d, len);
        n.job.got += len;
        if (n.fn && !n.fn(n.ctx, d, len)) { stop_fetch(CVNET_E_STOPPED); return; }
    }
#if CVNET_CARD
    else {
        if (n.job.got + len > n.size) { stop_fetch(CVNET_E_SIZE); return; }
        sha_add(d, len);
        n.job.got += len;
        if (!file_data(d, len)) { stop_fetch(CVNET_E_CARD); return; }
    }
#endif
    n.unacked += len;
    n.since = now();
}

static void got_end(const uint8_t *p, uint16_t len) {
    if (len < 11) { finish(CVNET_E_ADAPTER); return; }
    n.job.why = p[0];
    n.job.http = get16(p + 1);
    n.job.detail = (int32_t)get32(p + 7);
    if (p[0] != CVNET_GET_OK) { finish(CVNET_E_ADAPTER); return; }
    if (get32(p + 3) != n.job.got) { finish(CVNET_E_SIZE); return; }    // (sent, not all here: can't be)
#if CVNET_CARD
    if (n.job.kind == CVNET_JOB_FILE) {
        if (n.job.got != n.size) { finish(CVNET_E_SIZE); return; }
        if (n.fill) {                                               // the last sector, the rest zeros
            memset(n.buf + n.fill, 0, 512 - n.fill);
            if (fs_write_sec(n.fs, n.sec, n.buf) != FS_OK) { finish(CVNET_E_CARD); return; }
        }
        sha_end(n.job.sha256);
        if (n.check_sha && memcmp(n.job.sha256, n.want, 32)) { finish(CVNET_E_SHA); return; }
        if (!sha_start()) { finish(CVNET_E_CARD); return; }
        n.job.phase = CVNET_PHASE_CHECKING;                         // and read it back (check_file)
        n.job.got = 0;
        n.nsec = 0;
        n.since = now();
        n.deadline_us = 0;
        return;
    }
#endif
    finish(CVNET_OK);
}

#if CVNET_CARD
// a few sectors of the file read back each pass, hashed; at the end, the body's hash again?
static void check_file(void) {
    for (int k = 0; k < 8 && n.job.got < n.size; k++) {
        const uint32_t lba = fs_lba(n.fs, n.nsec);
        if (!lba || !n.fs->read(lba, n.buf)) { finish(CVNET_E_CARD); return; }
        uint32_t m = n.size - n.job.got;
        if (m > 512) m = 512;
        sha_add(n.buf, m);
        n.job.got += m;
        n.nsec++;
    }
    if (n.job.got < n.size) return;
    uint8_t back[32];
    sha_end(back);
    if (memcmp(back, n.job.sha256, 32)) { finish(CVNET_E_CARD); return; }
    finish(CVNET_OK);
}
#endif

// FujiNet: the transaction's end
static void fuji_end(int result) {
    n.fuji_tag = 0;
    n.fuji_result = result;
    n.fuji_data = NULL;
}

static void got_fuji(const uint8_t *p, uint16_t len) {
    if (len < 2) { fuji_end(CVNET_E_ADAPTER); return; }
    uint16_t k = (uint16_t)(len - 2);
    if (k > n.fuji_max) k = n.fuji_max;
    if (k) memcpy(n.fuji_data, p + 2, k);
    n.fuji_ans.answer = p[0];
    n.fuji_ans.status = p[1];
    n.fuji_ans.len = k;
    fuji_end(CVNET_OK);
}

// SETUP's reply and the SETUP event
static void setup_reply(const uint8_t *p, int left) {
    if (left < 4) return;
    int at = 1, used;
    if (!(used = get_str(p + at, left - at, n.setup.network, 32))) return;
    at += used;
    if (!(used = get_str(p + at, left - at, n.setup.password, 12))) return;
    at += used;
    get_str(p + at, left - at, n.setup.page, 23);
}

static void setup_event(const uint8_t *p, int left) {
    if (left < 4) return;
    n.setup.phase = p[0];
    n.setup.why = p[1];
    n.setup.phones = p[2];
    if (p[3]) get_str(p + 3, left - 3, n.setup.ssid, 32);
    if (p[0] == CVNET_SETUP_OFF) {
        n.setup.network[0] = 0;
        n.setup.password[0] = 0;
    }
}

// READDIR's entries (flags, size, modified, name as a string) into the
// plugin's buffer, each name moved back a byte with a 0 after it (the same
// length: the length byte goes)
static bool dir_take(const uint8_t *p, uint16_t len, uint8_t count) {
    if (!n.dir_buf || len > n.dir_size) return false;
    uint16_t at = 0;
    for (int i = 0; i < count; i++) {
        if (at + 10u > len || at + 10u + p[at + 9] > len) return false;
        at = (uint16_t)(at + 10u + p[at + 9]);
    }
    if (at != len) return false;
    uint8_t *b = n.dir_buf;
    at = 0;
    for (int i = 0; i < count; i++) {
        const uint8_t nl = p[at + 9];
        memcpy(b + at, p + at, 9);
        for (int k = 0; k < nl; k++) b[at + 9 + k] = p[at + 10 + k] ? p[at + 10 + k] : '?';
        b[at + 9 + nl] = 0;
        at = (uint16_t)(at + 10u + nl);
    }
    n.dir_at = 0;
    n.dir_left = count;
    return true;
}

#if CVNET_SEND
static int start(uint8_t kind, uint8_t type, const uint8_t *p, uint16_t len, uint32_t limit);

// START's reply (after its result) and the SEND event: phase, browsers in,
// wrong codes left, then the code, the address and the name
static void send_block(const uint8_t *p, int left) {
    if (left < 6) return;
    cvnet_send_t s;
    memset(&s, 0, sizeof s);
    s.phase = p[0];
    s.browsers = p[1];
    s.tries = p[2];
    int at = 3, used;
    if (!(used = get_str(p + at, left - at, s.code, 4))) return;
    at += used;
    if (!(used = get_str(p + at, left - at, s.address, 31))) return;
    at += used;
    if (!get_str(p + at, left - at, s.name, 23)) return;
    n.page = s;
}

// the page's requests: text for the plugin to answer, a part's start, bytes and end
static void send_frame(uint8_t type, uint8_t id, const uint8_t *p, uint16_t len) {
    if (type == R_SEND_EVENT) { send_block(p, len); return; }
    if (n.page.phase == CVNET_SEND_OFF || !n.on || !id) return;
    if (type == R_ASK) {
        n.part = n.give = 0;                    // (an old part whose end was lost)
        if (len >= 2 && n.on->ask) n.on->ask(n.on_ctx, id, p[0], (const char *)p + 1, (uint16_t)(len - 1));
    } else if (type == R_PART && len >= 13) {
        n.part = id;
        n.give = 0;
        n.part_unacked = 0;
        if (n.on->part) n.on->part(n.on_ctx, id, p[0], get32(p + 1), get32(p + 5), get32(p + 9));
    } else if (type == R_PART_DATA && id == n.part && len) {
        n.part_unacked += len;
        if (n.on->data) n.on->data(n.on_ctx, id, p, len);
    } else if (type == R_PART_END && id == n.part && len >= 1) {
        n.part = 0;
        if (n.on->end) n.on->end(n.on_ctx, id, p[0] == 1);
    } else if (type == R_SEND_TOOK && id == n.give && len >= 4) {
        const uint32_t k = get32(p);
        if (k == 0xFFFFFFFFu) n.give = 0;       // nobody wants the rest
        else n.give_unacked -= k > n.give_unacked ? n.give_unacked : k;
    }
}

static int info_next(void) {
    static uint8_t p[4 + INFO_PIECE];           // (off the stack, which is 2 KB)
    uint16_t m = (uint16_t)(n.text_len - n.text_at);
    if (m > INFO_PIECE) m = INFO_PIECE;
    p[0] = (uint8_t)n.text_len, p[1] = (uint8_t)(n.text_len >> 8);
    p[2] = (uint8_t)n.text_at, p[3] = (uint8_t)(n.text_at >> 8);
    memcpy(p + 4, n.text + n.text_at, m);
    n.text_at = (uint16_t)(n.text_at + m);
    return start(CVNET_JOB_SEND_INFO, T_SEND_INFO, p, (uint16_t)(4 + m), FORGET_MAX);
}
#endif

#if CVNET_PRINT
// OPEN's, JOB's and STATUS's reply: result, detail, TLS, state, takes jobs, needs, then its own
static void print_reply(uint8_t type, const uint8_t *p, uint16_t len) {
    const uint8_t kind = type == R_PRINT_OPEN ? CVNET_JOB_PRINT_OPEN : type == R_PRINT_JOB ? CVNET_JOB_PRINT : CVNET_JOB_PRINT_STATUS;
    if (n.job.kind != kind || len < (type == R_PRINT_OPEN ? 17 : 15)) { finish(CVNET_E_ADAPTER); return; }
    n.job.why = p[0];
    n.job.detail = (int32_t)get32(p + 1);
    n.printer.tls = p[5] != 0;
    n.printer.state = p[6];
    n.printer.takes_jobs = p[7] != 0;
    n.printer.needs = p[8];
    if (type == R_PRINT_OPEN) {
        n.printer.grey = p[10] != 0;
        n.printer.sheet = p[11];
        n.printer.sheets = p[12];
        for (int i = 0; i < 4; i++) n.printer.dpi[i] = (uint16_t)(p[13 + i] * 10);
    } else {
        n.printer.job_state = p[10];
        n.printer.job = (int32_t)get32(p + 11);
    }
    finish(p[0] == CVNET_PRINT_OK ? CVNET_OK : p[0] == CVNET_PRINT_NO_RADIO ? CVNET_E_NO_RADIO : CVNET_E_ADAPTER);
}
#endif

static void got_frame(uint8_t type, uint8_t tag, const uint8_t *p, uint16_t len) {
    n.heard_at = now();
    n.asked_at = 0;
#if CVNET_SEND
    if (type >= R_SEND_EVENT && type <= R_SEND_TOOK) { send_frame(type, tag, p, len); return; }
#endif
#if CVNET_PRINT
    if (type == R_PRINTER) {                    // ways, its name
        char name[CVNET_PRINTER_NAME];
        if (len < 3 || p[1] > 63 || !p[1] || 2 + p[1] > len || !n.found) return;
        memcpy(name, p + 2, p[1]);              // (as it is: it's asked for by these bytes)
        name[p[1]] = 0;
        n.found(n.found_ctx, name);
        return;
    }
#endif
    if (type == R_EVENT) { status_block(p, len); return; }
    if (type == R_SETUP_EVENT) { setup_event(p, len); return; }
    if (type == R_FUJI_EVENT) {                 // unit, bytes waiting, connected (tag 0)
        if (len >= 1 && p[0] >= 0x71 && p[0] <= 0x78) n.fuji_events |= (uint8_t)(1u << (p[0] - 0x71));
        return;
    }
    if (type == R_HELLO && tag == n.hello_tag && n.adapter == A_HELLO) {
        if (len < 6 || p[0] != 'P' || p[1] != 'W' || p[2] < 1 || p[2] > PROTOCOL) return;
        const int used = get_str(p + 5, len - 5, n.version, 16);
        n.protocol = p[2];
        n.features = 0;
        if (used && 5 + used < len) {                   // the board, then (protocol 2) the features
            const int board = 1 + p[5 + used];
            if (p[2] >= 2 && 5 + used + board + 2 <= len) n.features = get16(p + 5 + used + board);
        }
        n.adapter = A_READY;
        n.status_at = now() - STATUS_EVERY;     // its status, next
        return;
    }
    if (type == R_ERROR && tag == n.hello_tag && n.adapter == A_HELLO) {
        // HELLO [2] to a protocol 1 adapter: ask as protocol 1 does, at once
        if (len >= 2 && p[0] == E_PAYLOAD && p[1] == T_HELLO && !n.hello_v1) {
            n.hello_v1 = true;
            n.hello_at = now() - HELLO_EVERY;
        }
        return;
    }
    if (n.fuji_tag && tag == n.fuji_tag) {
        if (type == R_FUJI) got_fuji(p, len);
        else if (type == R_ERROR) fuji_end(len >= 1 && p[0] == 3 ? CVNET_E_BUSY : CVNET_E_ADAPTER);
        return;
    }
    if (type == R_STATUS && tag == n.status_tag) {
        n.status_tag = 0;
        { status_block(p, len); return; }
    }
    if (!n.tag || tag != n.tag) return;            // not the request's (a late one)
    n.since = now();
    switch (type) {
    case R_SCAN: {
        if (n.job.kind != CVNET_JOB_SCAN || len < 1) { finish(CVNET_E_ADAPTER); return; }
        int at = 1;
        n.nnets = 0;
        for (int i = 0; i < p[0] && n.nnets < NETS_MAX && at + 4 <= len; i++) {
            cvnet_net_t *e = &n.nets[n.nnets];
            e->rssi = (int8_t)p[at];
            e->secure = p[at + 1] != 0;
            e->channel = p[at + 2];
            const int used = get_str(p + at + 3, len - at - 3, e->ssid, 32);
            if (!used) break;
            at += 3 + used;
            n.nnets++;
        }
        { finish(CVNET_OK); return; }
    }
    case R_JOIN:
        if (len >= 1) status_block(p + 1, len - 1);
        n.job.why = len >= 1 ? p[0] : CVNET_WHY_CHIP;
        { finish(n.job.why == CVNET_WHY_OK ? CVNET_OK : CVNET_E_ADAPTER); return; }
    case R_FORGET:
        n.wifi.state = CVNET_WIFI_NONE;                 // (and its status, next, for the rest)
        n.wifi.saved = false;
        n.status_at = now() - STATUS_EVERY;
        { finish(CVNET_OK); return; }
    case R_HEAD:
        if (len < 7) { finish(CVNET_E_ADAPTER); return; }
        n.job.http = get16(p);
        n.job.length = get32(p + 2);
        n.job.phase = CVNET_PHASE_RECEIVING;
        if (n.job.length != CVNET_NO_LENGTH && n.job.http == 200) {
#if CVNET_CARD
            if (n.job.kind == CVNET_JOB_FILE && n.job.length != n.size) { stop_fetch(CVNET_E_SIZE); return; }
#endif
            if (n.job.kind == CVNET_JOB_GET && n.job.length > n.max) { stop_fetch(CVNET_E_TOO_BIG); return; }
        }
        return;
    case R_DATA:
        { got_data(p, len); return; }
    case R_END:
        { got_end(p, len); return; }
    case R_TNFS_STAT:                           // result, TNFS error, mode, size, modified, created
        if (n.job.kind != CVNET_JOB_STAT || len < 16) { finish(CVNET_E_ADAPTER); return; }
        n.stat.result = p[0];
        n.stat.tnfs_error = p[1];
        n.stat.mode = get16(p + 2);
        n.stat.size = get32(p + 4);
        n.stat.modified = get32(p + 8);
        n.stat.created = get32(p + 12);
        n.job.why = p[0];
        n.job.http = p[1];
        { finish(p[0] == CVNET_GET_OK ? CVNET_OK : CVNET_E_ADAPTER); return; }
    case R_TNFS_OPENDIR:                        // result, TNFS error, flags, count
        if (n.job.kind != CVNET_JOB_DIR_OPEN || len < 5) { finish(CVNET_E_ADAPTER); return; }
        n.listing.result = p[0];
        n.listing.tnfs_error = p[1];
        n.listing.extended = (p[2] & 1) != 0;
        n.listing.count = get16(p + 3);
        n.job.why = p[0];
        n.job.http = p[1];
        n.dir_open = p[0] == CVNET_GET_OK;
        { finish(p[0] == CVNET_GET_OK ? CVNET_OK : CVNET_E_ADAPTER); return; }
    case R_TNFS_READDIR:                        // result, TNFS error, count, end, the entries
        if (n.job.kind != CVNET_JOB_DIR_READ || len < 4) { finish(CVNET_E_ADAPTER); return; }
        n.job.why = p[0];
        n.job.http = p[1];
        n.dir_end = true;
        if (p[0] != CVNET_GET_OK) { finish(CVNET_E_ADAPTER); return; }
        if (!dir_take(p + 4, (uint16_t)(len - 4), p[2])) { finish(CVNET_E_ADAPTER); return; }
        n.dir_end = p[3] != 0;
        { finish(CVNET_OK); return; }
    case R_WIFI_INFO:                           // state, known, MAC, IP, netmask, gateway, DNS, DNS 2, BSSID, power save
        if (n.job.kind != CVNET_JOB_WIFI_INFO || len < 35 || !n.info) { finish(CVNET_E_ADAPTER); return; }
        n.info->state = p[0];
        n.info->known = p[1] != 0;
        memcpy(n.info->mac, p + 2, 6);
        memcpy(n.info->ip, p + 8, 4);
        memcpy(n.info->netmask, p + 12, 4);
        memcpy(n.info->gateway, p + 16, 4);
        memcpy(n.info->dns, p + 20, 4);
        memcpy(n.info->dns2, p + 24, 4);
        memcpy(n.info->bssid, p + 28, 6);
        n.info->power_save = p[34] != 0;
        n.info = NULL;
        { finish(CVNET_OK); return; }
    case R_POWER_SAVE:                          // result, power save now
        if (n.job.kind != CVNET_JOB_POWER || len < 2) { finish(CVNET_E_ADAPTER); return; }
        n.job.why = p[0];
        { finish(p[0] == 0 ? CVNET_OK : p[0] == 1 ? CVNET_E_NO_RADIO : CVNET_E_ADAPTER); return; }
    case R_SETUP:
        if (n.job.kind != CVNET_JOB_SETUP || len < 1) { finish(CVNET_E_ADAPTER); return; }
        if (p[0] == 0) {
            setup_reply(p, len);
            if (n.setup.phase == CVNET_SETUP_OFF) n.setup.phase = CVNET_SETUP_WAITING;
        }
        { finish(p[0] == 0 ? CVNET_OK : p[0] == 1 ? CVNET_E_NO_RADIO : CVNET_E_ADAPTER); return; }
    case R_SETUP_STOP:
        n.setup.phase = CVNET_SETUP_OFF;
        n.setup.network[0] = 0;
        n.setup.password[0] = 0;
        { finish(CVNET_OK); return; }
#if CVNET_SEND
    case R_SEND_START:                          // result, then the page's state
        if (n.job.kind != CVNET_JOB_SEND || len < 1) { finish(CVNET_E_ADAPTER); return; }
        n.job.why = p[0];
        if (p[0] == CVNET_SEND_OK) send_block(p + 1, len - 1);
        { finish(p[0] == CVNET_SEND_OK ? CVNET_OK : p[0] == CVNET_SEND_NO_RADIO ? CVNET_E_NO_RADIO : CVNET_E_ADAPTER); return; }
    case R_SEND_STOP:
        { finish(CVNET_OK); return; }
    case R_SEND_INFO:
        if (n.job.kind != CVNET_JOB_SEND_INFO) { finish(CVNET_E_ADAPTER); return; }
        if (n.text_at < n.text_len) {
            n.tag = 0;
            info_next();
            return;
        }
        { finish(CVNET_OK); return; }
#endif
#if CVNET_PRINT
    case R_PRINT_FIND:
        if (n.job.kind != CVNET_JOB_PRINT_FIND || len < 1) { finish(CVNET_E_ADAPTER); return; }
        n.job.why = p[0];
        { finish(p[0] == CVNET_PRINT_OK ? CVNET_OK : p[0] == CVNET_PRINT_NO_RADIO ? CVNET_E_NO_RADIO : CVNET_E_ADAPTER); return; }
    case R_PRINT_OPEN:
    case R_PRINT_JOB:
    case R_PRINT_STATUS:
        { print_reply(type, p, len); return; }
    case R_PRINT_TOOK:
        if (n.job.kind != CVNET_JOB_PRINT || len < 4) return;
        if (n.print == 1) n.print = 2;
        n.print_unacked -= get32(p) > n.print_unacked ? n.print_unacked : get32(p);
        return;
#endif
    case R_BOOTSEL:
        { finish(CVNET_OK); return; }          // (and it goes away)
    case R_ERROR:
        { finish(len >= 1 && p[0] == 3 ? CVNET_E_BUSY : CVNET_E_ADAPTER); return; }
    default:
        return;
    }
}

// the bytes in n.in: frames out of them. A start that isn't a frame (a
// length over 1024, a bad CRC) loses only its SOF: the search goes on from
// the byte after it, so a real frame among the garbage is still found.
static void in_scan(void) {
    for (;;) {
        uint16_t k = 0;
        while (k < n.in_have && n.in[k] != SOF) k++;
        if (k) {
            memmove(n.in, n.in + k, n.in_have - k);
            n.in_have = (uint16_t)(n.in_have - k);
        }
        if (n.in_have < 5) return;
        const uint16_t len = get16(n.in + 3);
        uint16_t skip = 1;
        if (len <= PAYLOAD_MAX) {
            if (n.in_have < 7 + len) return;
            if (get16(n.in + 5 + len) == crc16(n.in + 1, 4u + len)) {
                if (n.in[1] == R_DATA) n.budget += len;
#if CVNET_SEND
                if (n.in[1] == R_PART_DATA) n.budget += len;
#endif
                got_frame(n.in[1], n.in[2], n.in + 5, len);
                skip = (uint16_t)(7 + len);
            }
        }
        memmove(n.in, n.in + skip, n.in_have - skip);
        n.in_have = (uint16_t)(n.in_have - skip);
    }
}

// bytes from the port into frames (n.in never fills: in_scan leaves less than a frame)
static void read_port(bool waiting) {
    uint8_t chunk[256];
    for (int turns = 0; turns < 16; turns++) {
        if (n.tag && (n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE) && n.budget >= DATA_BUDGET) return;
#if CVNET_SEND
        if (n.part && n.budget >= DATA_BUDGET) return;
#endif
        const int got = cvnet_port_read(chunk, sizeof chunk, waiting && turns == 0);
        if (got <= 0) return;
        for (int i = 0; i < got; i++) {
            n.in[n.in_have++] = chunk[i];
            if (n.in_have >= 5) in_scan();
            else if (n.in[0] != SOF) n.in_have = 0;
        }
    }
}

// ---- the adapter --------------------------------------------------------------------------
static void lost(void) {
    if (n.tag || n.result == CVNET_BUSY) finish(CVNET_E_LOST);
    if (n.fuji_tag) fuji_end(CVNET_E_LOST);
    n.adapter = A_NONE;
    n.in_have = 0;
    n.version[0] = 0;
    n.protocol = 0;
    n.features = 0;
    n.fuji_events = 0;
    n.dir_left = 0;
    n.dir_end = n.dir_open = false;
    n.info = NULL;
    n.hello_v1 = false;
    memset(&n.setup, 0, sizeof n.setup);
#if CVNET_SEND
    memset(&n.page, 0, sizeof n.page);
    n.part = 0;
#endif
#if CVNET_PRINT
    memset(&n.printer, 0, sizeof n.printer);
#endif
    memset(&n.wifi, 0, sizeof n.wifi);
    n.status_tag = 0;
    n.asked_at = 0;
}

static uint16_t link_mounts, link_umounts;          // (cvnet_link)

void cvnet_poll(void) {
    const uint32_t port = cvnet_port_id();
    if (port != n.port) {                               // plugged in, out, or another one
        if (n.port) link_umounts++;
        if (port) link_mounts++;
        lost();
        n.port = port;
        if (port) {
            n.adapter = A_HELLO;
            n.hello_tries = 0;
            n.hello_at = now() - HELLO_EVERY;
        }
    }
    if (!port) return;
    const uint32_t t = now();
    // ask who it is
    if (n.adapter == A_HELLO && t - n.hello_at >= HELLO_EVERY) {
        if (n.hello_tries++ >= HELLO_TRIES) {
            n.adapter = A_NOT_ONE;
            return;
        }
        n.hello_tag = new_tag();
        static const uint8_t newest = PROTOCOL;
        if (send_now(T_HELLO, n.hello_tag, &newest, n.hello_v1 ? 0 : 1)) n.hello_at = t;
    }
    n.budget = 0;
    const bool fetching = n.tag && (n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE);
#if CVNET_PRINT
    // (a page going out: it's the plugin that is busy, unless the window is full)
    const bool paging = n.print == 2 && n.print_unacked + PAYLOAD_MAX <= WINDOW;
    read_port((n.tag != 0 && !paging) || n.adapter == A_HELLO || n.status_tag != 0);
#elif CVNET_SEND
    read_port(n.tag != 0 || n.adapter == A_HELLO || n.status_tag != 0 || n.part != 0);
#else
    read_port(n.tag != 0 || n.adapter == A_HELLO || n.status_tag != 0);
#endif
    if (n.adapter != A_READY) return;
    // the request's frame, once there's room for it
    if (n.tag && n.out_len && cvnet_port_write(n.out, n.out_len)) {
        n.out_len = 0;
        n.asked_at = now();
        n.since = now();
    }
    // the body dealt with: acknowledged
    if (fetching && n.tag && n.unacked >= ACK_AT) {
        uint8_t p[4];
        put32(p, n.unacked);
        if (send_now(T_ACK, n.tag, p, 4)) n.unacked = 0;
    }
#if CVNET_SEND
    if (n.part && n.part_unacked >= ACK_AT) {
        uint8_t p[4];
        put32(p, n.part_unacked);
        if (send_now(T_SEND_ACK, n.part, p, 4)) n.part_unacked = 0;
    }
#endif
#if CVNET_CARD
    if (n.tag && n.job.kind == CVNET_JOB_FILE && n.job.phase == CVNET_PHASE_CHECKING) check_file();
#endif
    const uint32_t t2 = now();
    if (n.tag && n.deadline_us && t2 - n.since > n.deadline_us) {
        if (fetching) stop_fetch(CVNET_E_TIMEOUT);
        else finish(CVNET_E_TIMEOUT);
    }
    if (n.fuji_tag && t2 - n.fuji_since > FUJI_MAX) fuji_end(CVNET_E_TIMEOUT);
    // its status, now and then
    if (!n.tag && !n.status_tag && t2 - n.status_at >= STATUS_EVERY) {
        n.status_tag = new_tag();
        if (send_now(T_STATUS, n.status_tag, NULL, 0)) {
            n.status_at = t2;
            if (!n.asked_at) n.asked_at = t2;
        } else
            n.status_tag = 0;
    }
    if (n.status_tag && t2 - n.status_at > SILENT_MAX) n.status_tag = 0;
    // asked, and nothing at all for long: it is gone (or hung): ask who it is again
    if (n.asked_at && !n.tag && !n.fuji_tag && t2 - n.asked_at > SILENT_MAX && t2 - n.heard_at > SILENT_MAX) {
        lost();
        n.adapter = A_HELLO;
        n.hello_tries = 0;
        n.hello_at = t2 - HELLO_EVERY;
    }
}

bool cvnet_adapter(void) { return n.port && n.adapter == A_READY; }

void cvnet_link(cvnet_link_t *l) {
    l->port = cvnet_port_id();
    l->state = n.port ? (uint8_t)n.adapter : 0;
    l->hello_tries = n.hello_tries;
    l->hello_v1 = n.hello_v1;
    l->mounts = link_mounts;
    l->umounts = link_umounts;
}

const char *cvnet_adapter_version(void) { return cvnet_adapter() ? n.version : ""; }

bool cvnet_wifi(cvnet_wifi_t *w) {
    if (!cvnet_adapter()) {
        memset(w, 0, sizeof *w);
        return false;
    }
    *w = n.wifi;
    return true;
}

// ---- starting a request -------------------------------------------------------------------
static int start(uint8_t kind, uint8_t type, const uint8_t *p, uint16_t len, uint32_t limit) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.tag) return CVNET_E_BUSY;
    memset(&n.job, 0, sizeof n.job);
    n.job.kind = kind;
    n.job.length = CVNET_NO_LENGTH;
    n.tag = new_tag();
    n.out_len = frame(n.out, type, n.tag, p, len);
    n.result = CVNET_BUSY;
    n.since = now();
    n.deadline_us = limit;
    n.unacked = 0;
    if (cvnet_port_write(n.out, n.out_len)) {
        n.out_len = 0;
        n.asked_at = now();
    }
    return CVNET_BUSY;
}

int cvnet_scan(void) { return start(CVNET_JOB_SCAN, T_SCAN, NULL, 0, SCAN_MAX); }

int cvnet_scan_list(cvnet_net_t *nets, int max) {
    int k = n.nnets < max ? n.nnets : max;
    if (k > 0) memcpy(nets, n.nets, sizeof nets[0] * (size_t)k);
    return k > 0 ? k : 0;
}

int cvnet_join(const char *ssid, const char *password, bool save) {
    const size_t ls = ssid ? strlen(ssid) : 0, lp = password ? strlen(password) : 0;
    if (!ls || ls > 32 || lp > 63) return CVNET_E_ARG;
    uint8_t p[3 + 32 + 63];
    p[0] = save ? 1 : 0;
    p[1] = (uint8_t)ls;
    memcpy(p + 2, ssid, ls);
    p[2 + ls] = (uint8_t)lp;
    if (lp) memcpy(p + 3 + ls, password, lp);
    return start(CVNET_JOB_JOIN, T_JOIN, p, (uint16_t)(3 + ls + lp), JOIN_MAX);
}

int cvnet_forget(void) { return start(CVNET_JOB_FORGET, T_FORGET, NULL, 0, FORGET_MAX); }

// a tnfs:// URL (the scheme in any case)?
static bool is_tnfs(const char *url) {
    for (int i = 0; i < 4; i++)
        if ((url[i] | 0x20) != "tnfs"[i]) return false;
    return !strncmp(url + 4, "://", 3);
}

static int start_get(uint8_t kind, const char *url) {
    const size_t lu = url ? strlen(url) : 0;
    if (!lu || lu > URL_MAX) return CVNET_E_ARG;
    const bool tnfs = is_tnfs(url);
    if (tnfs && !(n.features & CVNET_FEAT_TNFS)) return CVNET_E_OLD;
    uint8_t p[6 + URL_MAX];
    put32(p, WINDOW);
    p[4] = (uint8_t)lu;
    p[5] = (uint8_t)(lu >> 8);
    memcpy(p + 6, url, lu);
    if (!sha_start()) return CVNET_E_CARD;
    const int r = start(kind, tnfs ? T_TNFS_GET : T_GET, p, (uint16_t)(6 + lu), GET_IDLE_MAX);
    if (r != CVNET_BUSY) sha_end(NULL);
    return r;
}

int cvnet_get(const char *url, cvnet_sink_t fn, void *ctx, uint32_t max) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.tag) return CVNET_E_BUSY;
    const int r = start_get(CVNET_JOB_GET, url);
    if (r == CVNET_BUSY) {
        n.fn = fn;
        n.ctx = ctx;
        n.max = max;
    }
    return r;
}

#if CVNET_CARD
int cvnet_get_file(const char *url, fs_t *fs, const char *dir, const char *name, uint32_t size,
                   const uint8_t sha256[32]) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.tag) return CVNET_E_BUSY;
    const size_t ln = name ? strlen(name) : 0;
    if (!fs || !dir || strlen(dir) >= sizeof n.dir || !ln || ln > 64 || !size || !url || !*url || strlen(url) > URL_MAX)
        return CVNET_E_ARG;
    uint16_t nm[64];
    for (size_t i = 0; i < ln; i++) nm[i] = (uint8_t)name[i];
    fs_file_t f;
    bool made = false;
    int r = fs_create(fs, dir, nm, (int)ln, size, &f, &made);
    if (r == FS_OK && !made) return CVNET_E_EXISTS;
    if (r == FS_EFULL) return CVNET_E_FULL;
    if (r != FS_OK) return CVNET_E_CARD;
    n.fs = fs;
    strcpy(n.dir, dir);
    memcpy(n.name, nm, sizeof nm[0] * ln);
    n.nname = (int)ln;
    if (fs_open(fs, &f) != FS_OK) {
        file_drop();
        return CVNET_E_CARD;
    }
    n.size = size;
    n.check_sha = sha256 != NULL;
    if (sha256) memcpy(n.want, sha256, 32);
    n.fill = n.sec = n.nsec = 0;
    r = start_get(CVNET_JOB_FILE, url);
    if (r != CVNET_BUSY) file_drop();
    return r;
}
#endif

int cvnet_stat(const char *url) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.tag) return CVNET_E_BUSY;
    const size_t lu = url ? strlen(url) : 0;
    if (!lu || lu > URL_MAX || !is_tnfs(url)) return CVNET_E_ARG;
    if (!(n.features & CVNET_FEAT_TNFS)) return CVNET_E_OLD;
    uint8_t p[2 + URL_MAX];
    p[0] = (uint8_t)lu;
    p[1] = (uint8_t)(lu >> 8);
    memcpy(p + 2, url, lu);
    memset(&n.stat, 0, sizeof n.stat);
    return start(CVNET_JOB_STAT, T_TNFS_STAT, p, (uint16_t)(2 + lu), STAT_MAX);
}

bool cvnet_stat_result(cvnet_stat_t *s) {
    if (n.tag || n.job.kind != CVNET_JOB_STAT || n.result != CVNET_OK) return false;
    *s = n.stat;
    return true;
}

// ---- TNFS folders ---------------------------------------------------------------------------
static int dir_can(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (!(n.features & CVNET_FEAT_TNFS_DIR)) return CVNET_E_OLD;
    return CVNET_OK;
}

int cvnet_dir_open(const char *url) {
    const int c = dir_can();
    if (c != CVNET_OK) return c;
    if (n.tag) return CVNET_E_BUSY;
    const size_t lu = url ? strlen(url) : 0;
    if (!lu || lu > URL_MAX || !is_tnfs(url)) return CVNET_E_ARG;
    uint8_t p[2 + URL_MAX];
    p[0] = (uint8_t)lu;
    p[1] = (uint8_t)(lu >> 8);
    memcpy(p + 2, url, lu);
    memset(&n.listing, 0, sizeof n.listing);
    n.listing.count = CVNET_DIR_COUNT_UNKNOWN;
    n.dir_left = 0;
    n.dir_end = n.dir_open = false;
    return start(CVNET_JOB_DIR_OPEN, T_TNFS_OPENDIR, p, (uint16_t)(2 + lu), DIR_MAX);
}

bool cvnet_dir_opened(cvnet_dir_t *d) {
    *d = n.listing;
    return n.dir_open;
}

int cvnet_dir_read(uint8_t *buf, uint16_t size, uint8_t want) {
    const int c = dir_can();
    if (c != CVNET_OK) return c;
    if (n.tag) return CVNET_E_BUSY;
    if (!buf || size < CVNET_DIR_BUF_MIN || size > CVNET_DIR_BUF_MAX) return CVNET_E_ARG;
    const uint16_t room = (uint16_t)(size + 4);
    const uint8_t p[3] = {want, (uint8_t)room, (uint8_t)(room >> 8)};
    n.dir_buf = buf;
    n.dir_size = size;
    n.dir_left = 0;
    return start(CVNET_JOB_DIR_READ, T_TNFS_READDIR, p, 3, DIR_MAX);
}

bool cvnet_dir_next(cvnet_dirent_t *e) {
    if (!n.dir_left || !n.dir_buf) return false;
    const uint8_t *b = n.dir_buf + n.dir_at;
    e->flags = b[0];
    e->size = get32(b + 1);
    e->modified = get32(b + 5);
    e->name = (const char *)b + 9;
    n.dir_at = (uint16_t)(n.dir_at + 10u + strlen(e->name));
    n.dir_left--;
    return true;
}

bool cvnet_dir_end(void) { return n.dir_end; }

int cvnet_dir_close(void) {
    const int c = dir_can();
    if (c != CVNET_OK) return c;
    if (!send_now(T_TNFS_CLOSEDIR, new_tag(), NULL, 0)) return CVNET_E_BUSY;
    if (n.tag && (n.job.kind == CVNET_JOB_DIR_OPEN || n.job.kind == CVNET_JOB_DIR_READ)) finish(CVNET_E_CANCELLED);
    n.dir_left = 0;
    n.dir_end = n.dir_open = false;
    return CVNET_OK;
}

// ---- the Wi-Fi details and power save ---------------------------------------------------------
int cvnet_wifi_info(cvnet_wifi_info_t *i) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (!(n.features & CVNET_FEAT_WIFI_INFO)) return CVNET_E_OLD;
    if (!i) return CVNET_E_ARG;
    if (n.tag) return CVNET_E_BUSY;
    const int r = start(CVNET_JOB_WIFI_INFO, T_WIFI_INFO, NULL, 0, FORGET_MAX);
    if (r == CVNET_BUSY) n.info = i;
    return r;
}

int cvnet_power_save(bool on) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.features & CVNET_FEAT_NO_RADIO) return CVNET_E_NO_RADIO;
    if (!(n.features & CVNET_FEAT_POWER)) return CVNET_E_OLD;
    const uint8_t v = on ? 1 : 0;
    return start(CVNET_JOB_POWER, T_POWER_SAVE, &v, 1, FORGET_MAX);
}

// ---- protocol 2 -------------------------------------------------------------------------
int cvnet_adapter_protocol(void) { return cvnet_adapter() ? n.protocol : 0; }

uint16_t cvnet_adapter_features(void) { return cvnet_adapter() ? n.features : 0; }

int cvnet_setup_start(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.features & CVNET_FEAT_NO_RADIO) return CVNET_E_NO_RADIO;
    if (!(n.features & CVNET_FEAT_SETUP)) return CVNET_E_OLD;
    return start(CVNET_JOB_SETUP, T_SETUP, NULL, 0, SETUP_MAX);
}

int cvnet_setup_stop(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (!(n.features & CVNET_FEAT_SETUP)) return CVNET_E_OLD;
    return start(CVNET_JOB_SETUP_STOP, T_SETUP_STOP, NULL, 0, FORGET_MAX);
}

bool cvnet_setup(cvnet_setup_t *s) {
    *s = n.setup;
    return cvnet_adapter() && n.setup.phase != CVNET_SETUP_OFF;
}

#if CVNET_SEND
// ---- Transmit Files' page -------------------------------------------------------------------
static int send_can(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.features & CVNET_FEAT_NO_RADIO) return CVNET_E_NO_RADIO;
    if (!(n.features & CVNET_FEAT_SEND)) return CVNET_E_OLD;
    return CVNET_OK;
}

int cvnet_send_start(const cvnet_send_handlers_t *h, void *ctx) {
    const int c = send_can();
    if (c != CVNET_OK) return c;
    if (n.tag) return CVNET_E_BUSY;
    n.on = h;
    n.on_ctx = ctx;
    n.part = n.give = 0;
    return start(CVNET_JOB_SEND, T_SEND_START, NULL, 0, SETUP_MAX);
}

int cvnet_send_info(const char *text, uint16_t len) {
    const int c = send_can();
    if (c != CVNET_OK) return c;
    if (n.tag) return CVNET_E_BUSY;
    if (!text || !len || len > CVNET_SEND_INFO_MAX) return CVNET_E_ARG;
    n.text = text;
    n.text_len = len;
    n.text_at = 0;
    return info_next();
}

bool cvnet_send_state(cvnet_send_t *s) {
    *s = n.page;
    return cvnet_adapter() && n.page.phase != CVNET_SEND_OFF;
}

static uint8_t send_f[7 + PAYLOAD_MAX];         // a long frame, on its way to the port
bool cvnet_send_answer(uint8_t id, const char *text, uint16_t len) {
    if (len > CVNET_SEND_TEXT_MAX) return false;
    if (!cvnet_port_write(send_f, frame(send_f, T_SEND_ANSWER, id, (const uint8_t *)text, len))) return false;
    if (id == n.part) n.part = 0;               // (answered early: the rest of it is for nobody)
    if (id == n.give) n.give = 0;
    return true;
}

bool cvnet_send_file(uint8_t id, uint32_t length) {
    uint8_t p[4];
    if (send_can() != CVNET_OK || !(n.features & CVNET_FEAT_SEND_GET) || !id || !length || length > CVNET_SEND_FILE_MAX) return false;
    put32(p, length);
    if (!send_now(T_SEND_FILE, id, p, 4)) return false;
    n.give = id;
    n.give_left = length;
    n.give_unacked = 0;
    return true;
}

int cvnet_send_data(uint8_t id, const uint8_t *data, uint16_t len) {
    if (!cvnet_adapter() || n.page.phase == CVNET_SEND_OFF || !id || id != n.give || !len || len > n.give_left || len > PAYLOAD_MAX) return -1;
    if (n.give_unacked + len > WINDOW) return 0;
    if (!cvnet_port_write(send_f, frame(send_f, T_SEND_DATA, id, data, len))) return 0;
    n.give_unacked += len;
    n.give_left -= len;
    if (!n.give_left) n.give = 0;
    return 1;
}

void cvnet_send_stop(void) {
    if (send_can() != CVNET_OK) return;
    if (n.tag && (n.job.kind == CVNET_JOB_SEND || n.job.kind == CVNET_JOB_SEND_INFO)) finish(CVNET_E_CANCELLED);
    send_now(T_SEND_STOP, new_tag(), NULL, 0);  // (its reply is for nobody; without a frame the adapter stops by itself)
    n.part = n.give = 0;
    memset(&n.page, 0, sizeof n.page);
}
#endif

#if CVNET_PRINT
// ---- AirPrint printers ----------------------------------------------------------------------
static int print_can(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (n.features & CVNET_FEAT_NO_RADIO) return CVNET_E_NO_RADIO;
    if (!(n.features & CVNET_FEAT_PRINT)) return CVNET_E_OLD;
    return n.tag ? CVNET_E_BUSY : CVNET_OK;
}

int cvnet_print_find(bool on, void (*fn)(void *ctx, const char *name), void *ctx) {
    const int c = print_can();
    if (c != CVNET_OK) return c;
    const uint8_t v = on ? 1 : 0;
    n.found = on ? fn : NULL;
    n.found_ctx = ctx;
    return start(CVNET_JOB_PRINT_FIND, T_PRINT_FIND, &v, 1, FORGET_MAX);
}

int cvnet_print_open(const char *name) {
    const int c = print_can();
    if (c != CVNET_OK) return c;
    const size_t k = name ? strlen(name) : 0;
    if (!k || k >= CVNET_PRINTER_NAME) return CVNET_E_ARG;
    uint8_t p[CVNET_PRINTER_NAME];
    p[0] = (uint8_t)k;
    memcpy(p + 1, name, k);
    memset(&n.printer, 0, sizeof n.printer);
    return start(CVNET_JOB_PRINT_OPEN, T_PRINT_OPEN, p, (uint16_t)(1 + k), PRINT_MAX);
}

void cvnet_print_info(cvnet_printer_t *p) { *p = n.printer; }

int cvnet_print_job(uint8_t sheet) {
    const int c = print_can();
    if (c != CVNET_OK) return c;
    if (sheet < CVNET_SHEET_LETTER || sheet > CVNET_SHEET_LEGAL) return CVNET_E_ARG;
    const int r = start(CVNET_JOB_PRINT, T_PRINT_JOB, &sheet, 1, PRINT_MAX);
    n.print = r == CVNET_BUSY ? 1 : 0;
    n.print_unacked = 0;
    n.printer.job = 0;
    n.printer.job_state = 0;
    return r;
}

int cvnet_print_data(const uint8_t *data, uint16_t len) {
    if (!n.tag || !n.print || n.print > 2 || !len || len > PAYLOAD_MAX) return -1;
    if (n.print == 1 || n.out_len || n.print_unacked + len > WINDOW) return 0;
    if (!cvnet_port_write(n.out, frame(n.out, T_PRINT_DATA, n.tag, data, len))) return 0;  // (n.out: the request's own frame has gone)
    n.print_unacked += len;
    n.since = now();
    return 1;
}

int cvnet_print_end(void) {
    if (!n.tag || !n.print || n.print > 2) return -1;
    if (n.print == 1 || !send_now(T_PRINT_END, n.tag, NULL, 0)) return 0;
    n.print = 3;
    n.since = now();
    return 1;
}

int cvnet_print_status(int32_t job) {
    const int c = print_can();
    if (c != CVNET_OK) return c;
    uint8_t p[4];
    put32(p, (uint32_t)job);
    return start(CVNET_JOB_PRINT_STATUS, T_PRINT_STATUS, p, 4, PRINT_MAX);
}

static const char *print_words(const cvnet_job_t *j) {
    switch (j->why) {
    case CVNET_PRINT_NOT_ONLINE: return "The adapter isn't online.";
    case CVNET_PRINT_NOT_FOUND: return "Couldn't find the printer. Is it on?";
    case CVNET_PRINT_CONNECT: return "Couldn't reach the printer.";
    case CVNET_PRINT_TLS: return "No secure connection to the printer.";
    case CVNET_PRINT_REFUSED: return "The printer refused the page.";
    case CVNET_PRINT_TIMEOUT: return "The printer stopped answering.";
    case CVNET_PRINT_CUT: return "The printer hung up.";
    case CVNET_PRINT_NOT_AIRPRINT: return "That printer has no AirPrint.";
    case CVNET_PRINT_PASSWORD: return "The printer wants a password.";
    case CVNET_PRINT_BUSY: return "The printer is busy.";
    case CVNET_PRINT_STOPPED: return "Stopped.";
    case CVNET_PRINT_MEMORY: return "The adapter ran out of memory.";
    default: return "It didn't print.";
    }
}
#endif

int cvnet_bootsel(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (!(n.features & CVNET_FEAT_BOOTSEL)) return CVNET_E_OLD;
    static const uint8_t magic[8] = {'B', 'O', 'O', 'T', 'S', 'E', 'L', '!'};
    return start(CVNET_JOB_BOOTSEL, T_BOOTSEL, magic, 8, FORGET_MAX);
}

void cvnet_cancel(void) {
    if (!n.tag) return;
    if (n.job.kind == CVNET_JOB_GET || n.job.kind == CVNET_JOB_FILE) stop_fetch(CVNET_E_CANCELLED);
    else {
#if CVNET_PRINT
        if (n.job.kind == CVNET_JOB_PRINT_OPEN || n.job.kind == CVNET_JOB_PRINT || n.job.kind == CVNET_JOB_PRINT_STATUS)
            send_now(T_PRINT_STOP, new_tag(), NULL, 0);     // (its reply is for nobody)
#endif
        finish(CVNET_E_CANCELLED);
    }
}

int cvnet_job(cvnet_job_t *j) {
    if (j) *j = n.job;
    return n.tag ? CVNET_BUSY : n.result;
}

// ---- words ---------------------------------------------------------------------------------
static const char *why_words(uint8_t why) {
    switch (why) {
    case CVNET_WHY_NOT_FOUND: return "That network isn't in range.";
    case CVNET_WHY_PASSWORD: return "The password is wrong.";
    case CVNET_WHY_NO_ADDRESS: return "The network gave no address.";
    case CVNET_WHY_TIMEOUT: return "Joining took too long.";
    case CVNET_WHY_LOST: return "The connection dropped.";
    case CVNET_WHY_CHIP: return "The adapter's Wi-Fi failed. Unplug it and plug it in again.";
    case CVNET_WHY_BAD_REQUEST: return "That name or password is too long.";
    default: return "It didn't work.";
    }
}

static const char *get_words(uint8_t why) {
    switch (why) {
    case CVNET_GET_NO_WIFI: return "The adapter isn't online.";
    case CVNET_GET_BAD_URL: return "The address is wrong.";
    case CVNET_GET_DNS: return "Couldn't find the server. Check the network.";
    case CVNET_GET_CONNECT: return "Couldn't reach the server.";
    case CVNET_GET_TLS: return "The secure connection failed.";
    case CVNET_GET_CERT: return "The server's certificate isn't right.";
    case CVNET_GET_HTTP: return "The server said no.";
    case CVNET_GET_REDIRECT: return "The server sent it somewhere else too many times.";
    case CVNET_GET_TIMEOUT: return "The server stopped answering.";
    case CVNET_GET_CUT: return "The download was cut off.";
    case CVNET_GET_HOST: return "The download stalled.";
    case CVNET_GET_CANCELLED: return "Stopped.";
    case CVNET_GET_MEMORY: return "The adapter ran out of memory.";
    case CVNET_GET_TNFS: return "The file server said no.";
    default: return "The download failed.";
    }
}

const char *cvnet_words(int result, const cvnet_job_t *j) {
    switch (result) {
    case CVNET_OK: return "Done.";
    case CVNET_BUSY: return "Working...";
    case CVNET_E_NO_ADAPTER: return "No Wi-Fi adapter. Plug it into the USB hub.";
    case CVNET_E_LOST: return "The Wi-Fi adapter was unplugged.";
    case CVNET_E_TIMEOUT: return "The Wi-Fi adapter didn't answer.";
    case CVNET_E_BUSY: return "The Wi-Fi adapter is busy. Try again.";
    case CVNET_E_ARG: return "That's too long.";
    case CVNET_E_SIZE: return "The download was the wrong size.";
    case CVNET_E_SHA: return "The download didn't match. Nothing was changed.";
    case CVNET_E_CARD: return "Couldn't write to the card.";
    case CVNET_E_EXISTS: return "A file with that name is already there.";
    case CVNET_E_FULL: return "The card is full.";
    case CVNET_E_STOPPED: return "Stopped.";
    case CVNET_E_CANCELLED: return "Stopped.";
    case CVNET_E_TOO_BIG: return "The download was too big.";
    case CVNET_E_NO_RADIO: return "This Pico has no Wi-Fi. You need a Pico 2 W.";
    case CVNET_E_OLD: return "The Wi-Fi adapter needs an update for that.";
    case CVNET_E_ADAPTER:
        if (j && (j->kind == CVNET_JOB_GET || j->kind == CVNET_JOB_FILE || j->kind == CVNET_JOB_STAT ||
                  j->kind == CVNET_JOB_DIR_OPEN || j->kind == CVNET_JOB_DIR_READ)) {
            if (j->why == CVNET_GET_TNFS && j->http == 2) return "That isn't on the file server.";
            if (j->why == CVNET_GET_TNFS && j->http == 12) return "That isn't a folder.";
            return get_words(j->why);
        }
        if (j && j->kind == CVNET_JOB_POWER) return "The adapter's Wi-Fi chip said no.";
        if (j && j->kind == CVNET_JOB_JOIN) return why_words(j->why);
#if CVNET_SEND
        if (j && j->kind == CVNET_JOB_SEND)
            return j->why == CVNET_SEND_NOT_ONLINE ? "The adapter isn't online." : "The adapter's page didn't start.";
#endif
#if CVNET_PRINT
        if (j && j->kind >= CVNET_JOB_PRINT_FIND && j->kind <= CVNET_JOB_PRINT_STATUS) return print_words(j);
#endif
        if (j && j->kind == CVNET_JOB_SETUP) return "The adapter's setup network didn't start.";
        return "The Wi-Fi adapter said no.";
    default: return "It didn't work.";
    }
}

// ---- FujiNet -------------------------------------------------------------------------------
static int fuji_can(void) {
    if (!cvnet_adapter()) return CVNET_E_NO_ADAPTER;
    if (!(n.features & CVNET_FEAT_FUJI)) return CVNET_E_OLD;
    return CVNET_OK;
}

int cvnet_fuji(const cvnet_fuji_t *t, uint8_t *data, uint16_t max) {
    const int c = fuji_can();
    if (c != CVNET_OK) return c;
    if (n.fuji_tag) return CVNET_E_BUSY;
    if (t->unit < 0x71 || t->unit > 0x78 || t->nparam > CVNET_FUJI_PARAMS || t->plen > CVNET_FUJI_PAYLOAD ||
        (t->plen && !t->payload) || (max && !data))
        return CVNET_E_ARG;
    // unit, command, parameter count, each parameter's size and value, the payload
    uint8_t p[3 + CVNET_FUJI_PARAMS * 5 + CVNET_FUJI_PAYLOAD], f[7 + sizeof p];
    uint16_t at = 0;
    p[at++] = t->unit;
    p[at++] = t->cmd;
    p[at++] = t->nparam;
    for (int i = 0; i < t->nparam; i++) {
        const uint8_t sz = t->psize[i];
        if (sz != 1 && sz != 2 && sz != 4) return CVNET_E_ARG;
        p[at++] = sz;
        for (int k = 0; k < sz; k++) p[at++] = (uint8_t)(t->pval[i] >> (8 * k));
    }
    if (t->plen) memcpy(p + at, t->payload, t->plen);
    at = (uint16_t)(at + t->plen);
    const uint8_t tag = new_tag();
    if (!cvnet_port_write(f, frame(f, T_FUJI, tag, p, at))) return CVNET_E_BUSY;
    n.fuji_tag = tag;
    n.fuji_result = CVNET_BUSY;
    n.fuji_since = now();
    n.fuji_data = data;
    n.fuji_max = data ? max : 0;
    memset(&n.fuji_ans, 0, sizeof n.fuji_ans);
    if (!n.asked_at) n.asked_at = n.fuji_since;
    return CVNET_BUSY;
}

int cvnet_fuji_answer(cvnet_fuji_answer_t *a) {
    if (n.fuji_tag) return CVNET_BUSY;
    if (a) *a = n.fuji_ans;
    return n.fuji_result;
}

void cvnet_fuji_cancel(void) {
    if (n.fuji_tag) fuji_end(CVNET_E_CANCELLED);
}

int cvnet_fuji_reset(bool events) {
    const int c = fuji_can();
    if (c != CVNET_OK) return c;
    const uint8_t flags = events ? 1 : 0;
    if (!send_now(T_FUJI_RESET, new_tag(), &flags, 1)) return CVNET_E_BUSY;
    cvnet_fuji_cancel();
    n.fuji_events = 0;
    return CVNET_OK;
}

uint8_t cvnet_fuji_events(void) {
    const uint8_t e = n.fuji_events;
    n.fuji_events = 0;
    return e;
}
