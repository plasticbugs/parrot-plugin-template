// test/fujinet: FujiNet through the Parrot Wi-Fi adapter (cvnet.h's FUJI and
// TNFS), the app keys (cvappkey.h) and a game for the menu to start
// (cvk_menu_start), on the models' adapter (test/wifi) and a card image,
// with fsro.c's writer's scratch in memory of its own (FSRO_WSCRATCH).
// Not an example to copy: a plugin for test/run.sh, which serves a TNFS
// server and an HTTP server on this computer and writes their addresses to
// /FujiNet/test-servers.txt on the card ("tnfs://127.0.0.1:P/" and
// "http://127.0.0.1:Q/", a line each).
//
// In turn: the adapter's features (FUJI, TNFS, TNFS folders, the Wi-Fi
// details, power save), TNFS STAT of a game and of a file that isn't
// there, the game fetched from TNFS into /FujiNet/ColecoVision on the card
// at the size STAT gave, the server's folder listed two entries a read
// (the folder "more" first, then b.rom and the game, ".hidden" left out),
// the Wi-Fi details (the model's pretend ones), power save off and on
// again, unit N1 ($71) reading 3000 bytes over HTTP (OPEN, STATUS, READ in
// pieces, CLOSE), the player's name written as the lobby's app key and
// read back, and then cvk_menu_start() with the game. Its note (the menu's
// bottom line if the start can't happen) says what the steps got: the
// game's size, TNFS's error for the missing file, N1's bytes and their
// sum, the name, the entries listed and the folders among them:
//
//   20000 2 3000 375876 PARROT 3 1
//
// or "fn: STEP: what went wrong".
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"

#include "cvappkey.h"
#include "cvkernel.h"
#include "cvnet.h"
#include "cvscreen.h"
#include "cvsd.h"
#include "cvusb.h"
#include "handoff.h"
#include "mailbox.h"             // REPORT_KIND_*
#include "rom_image.h"

#define GAME_DIR  "/FujiNet/ColecoVision"
#define GAME_NAME "game.col"
#define GAME_PATH GAME_DIR "/" GAME_NAME
#define NAME      "PARROT"      // a lobby's name: 2 to 8 characters, A-Z and 0-9

static cvs_t screen;
static uint8_t list[CVS_LIST_MAX];
static char line[64];
static fs_t fs;
static uint8_t sec[512];
static char tnfs[64], http[64], url[160];
static uint8_t data[CVNET_FUJI_DATA];
static uint32_t size, got, sum;
static int missing_err, entries, folders;
static uint8_t dirbuf[CVNET_DIR_BUF_MIN];
static cvnet_wifi_info_t wi;

// each entry the folder listing gives, against what test/run.sh put there
static const char *dir_entry(const cvnet_dirent_t *e) {
    static const char *const want[3] = {"more", "b.rom", GAME_NAME};
    if (entries >= 3 || strcmp(e->name, want[entries])) return "dir: order";
    if ((entries == 0) != ((e->flags & CVNET_DIR_FOLDER) != 0) || (e->flags & CVNET_DIR_UNKNOWN)) return "dir: flags";
    if (entries == 1 && e->size != 10) return "dir: size";
    if (entries == 2 && (e->size != size || e->modified < 1700000000u)) return "dir: game";
    folders += (e->flags & CVNET_DIR_FOLDER) != 0;
    entries++;
    return NULL;
}

// the model's pretend Wi-Fi details (test/wifi/model/host/model.c)
static const char *info_check(bool power_save) {
    static const uint8_t mac[6] = {0x02, 0x50, 0x57, 0x00, 0x00, 0x01}, gw[4] = {192, 168, 4, 1};
    if (!wi.known || wi.state != CVNET_WIFI_ONLINE) return "info: not known";
    if (memcmp(wi.mac, mac, 6) || memcmp(wi.gateway, gw, 4) || memcmp(wi.dns, gw, 4) || wi.netmask[2] != 255)
        return "info: details";
    if (wi.power_save != power_save) return "info: power save";
    return NULL;
}

static void draw(canvas_t *c, bool all, void *ctx) {
    (void)all;
    (void)ctx;
    cvs_line(c, 16, 16, 224, "FUJINET TEST", C_LYELLOW, C_BLACK, 1);
    cvs_line(c, 16, 40, 224, line, C_WHITE, C_BLACK, 1);
}

// the card, and the servers' addresses test/run.sh left on it
static const char *card(void) {
    if (!cvsd_card_in() || !cvsd_init()) return "no card";
    if (fs_mount(&fs, cvsd_read) != FS_OK) return "card won't mount";
    fs_set_writer(&fs, cvsd_write);
    // (CMakeLists.txt, FSRO_WSCRATCH: the writer's scratch is ours, given
    // before the first write. fs_set_scratch() is only in an fsro.c built
    // with it, so a build here without it doesn't link)
    static uint32_t wscratch[FS_WSCRATCH / 4];
    fs_set_scratch(wscratch);
    fs_file_t e;
    if (fs_find(&fs, "/FujiNet/test-servers.txt", &e) != FS_OK || fs_open(&fs, &e) != FS_OK ||
        !cvsd_read(fs_lba(&fs, 0), sec))
        return "no test-servers.txt";
    sec[e.size < sizeof sec ? e.size : sizeof sec - 1] = 0;
    // two lines (no sscanf: newlib's brings malloc, and the heap has no room)
    const char *p = (const char *)sec;
    for (int k = 0; k < 2; k++) {
        char *to = k ? http : tnfs;
        size_t n = 0;
        while (*p && *p != '\n' && n < sizeof tnfs - 1) to[n++] = *p++;
        to[n] = 0;
        if (*p == '\n') p++;
        if (!n) return "test-servers.txt";
    }
    // cvnet_get_file() doesn't make folders: /FujiNet/ColecoVision first
    // (left as it is if it's there)
    uint16_t u[16];
    bool made;
    if (fs_mkdir(&fs, "/", u, cvak_u16(u, "FujiNet"), &e, &made) != FS_OK ||
        fs_mkdir(&fs, "/FujiNet", u, cvak_u16(u, "ColecoVision"), &e, &made) != FS_OK)
        return "no " GAME_DIR;
    return NULL;
}

// one FUJI transaction to its end: 0 and *a, or a CVNET_E_ code
static int fuji(cvnet_fuji_t *t, cvnet_fuji_answer_t *a) {
    int r = cvnet_fuji(t, data, sizeof data);
    if (r != CVNET_BUSY) return r;
    while ((r = cvnet_fuji_answer(a)) == CVNET_BUSY) {
        const uint32_t now = time_us_32();
        cvk_task(now);
        cvusb_task();
        cvnet_poll();
    }
    return r;
}

// N1 reads the HTTP server's 3000 bytes, as a FujiNet client does
static const char *unit_n1(void) {
    cvnet_fuji_answer_t a;
    static char spec[96];
    snprintf(spec, sizeof spec, "N:%snet/test.bin", http);
    cvnet_fuji_t open = {.unit = 0x71, .cmd = 0x4F, .nparam = 2, .psize = {1, 1}, .pval = {4, 0},
                         .payload = (const uint8_t *)spec, .plen = (uint16_t)strlen(spec)};
    if (fuji(&open, &a) != CVNET_OK || a.answer != 0x06) return "N1 OPEN";
    for (int tries = 0; tries < 50; tries++) {
        cvnet_fuji_t status = {.unit = 0x71, .cmd = 0x53, .nparam = 2, .psize = {1, 1}};
        if (fuji(&status, &a) != CVNET_OK || a.answer != 0x06 || a.len < 4) return "N1 STATUS";
        const uint16_t waiting = (uint16_t)(data[0] | data[1] << 8);
        if (!waiting) {
            if (data[3] == 136) break;          // all read
            continue;
        }
        cvnet_fuji_t read = {.unit = 0x71, .cmd = 0x52, .nparam = 1, .psize = {2},
                             .pval = {waiting < CVNET_FUJI_DATA ? waiting : CVNET_FUJI_DATA}};
        if (fuji(&read, &a) != CVNET_OK || a.answer != 0x06) return "N1 READ";
        for (int i = 0; i < a.len; i++) sum += data[i];
        got += a.len;
    }
    cvnet_fuji_t close = {.unit = 0x71, .cmd = 0x43};
    if (fuji(&close, &a) != CVNET_OK || a.answer != 0x06) return "N1 CLOSE";
    return NULL;
}

int main(void) {
    static const cvk_config_t cfg = {rom_image, addr_line, data_bit, handoff_bin, HANDOFF_BIN_LEN};
    cvk_start(&cfg);
    cvs_init(&screen);
    cvusb_start();
    enum { WAIT, JOIN, JOINING, STAT, STATTING, MISSING, FETCH, FETCHING, DIR, DIROPEN, DIRREAD, INFO, POWER_OFF,
           INFO2, POWER_ON, FUJI, KEYS, START, DONE } step = WAIT;
    const char *bad = card();
    if (bad) step = DONE;
    uint32_t t_step = 0;
    snprintf(line, sizeof line, bad ? "fn: %s" : "fn: no adapter", bad);
    for (;;) {
        const uint32_t t = time_us_32();
        cvk_task(t);
        cvusb_task();
        cvnet_poll();
        int kind;
        uint8_t bits;
        while (cvk_report(t, &kind, &bits))
            if (kind == REPORT_KIND_HELLO || kind == REPORT_KIND_ACK) cvs_report(&screen, kind == REPORT_KIND_HELLO, bits & 31, t);
        cvnet_wifi_t w;
        cvnet_job_t j;
        cvnet_stat_t st;
        int r;
        switch (step) {
        case WAIT:
            if (!cvnet_adapter() || !cvnet_wifi(&w)) break;
            const uint16_t all = CVNET_FEAT_FUJI | CVNET_FEAT_TNFS | CVNET_FEAT_TNFS_DIR | CVNET_FEAT_WIFI_INFO | CVNET_FEAT_POWER;
            if ((cvnet_adapter_features() & all) != all) {
                snprintf(line, sizeof line, "fn: features %04x", cvnet_adapter_features());
                step = DONE;
            } else step = w.state == CVNET_WIFI_ONLINE ? STAT : JOIN;
            break;
        case JOIN:
            if (cvnet_join("ParrotNet", "parrot123", false) == CVNET_BUSY) step = JOINING;
            break;
        case JOINING:
            if ((r = cvnet_job(&j)) == CVNET_BUSY) break;
            if (r) { snprintf(line, sizeof line, "fn: join: %d", r); step = DONE; }
            else step = STAT;
            break;
        case STAT:
            snprintf(url, sizeof url, "%sfujinet/%s", tnfs, GAME_NAME);
            if (cvnet_stat(url) == CVNET_BUSY) step = STATTING;
            break;
        case STATTING:
            if ((r = cvnet_job(&j)) == CVNET_BUSY) break;
            if (r || !cvnet_stat_result(&st)) { snprintf(line, sizeof line, "fn: stat: %d %d", r, j.http); step = DONE; break; }
            size = st.size;
            snprintf(url, sizeof url, "%sfujinet/none.col", tnfs);
            if (cvnet_stat(url) == CVNET_BUSY) step = MISSING;
            break;
        case MISSING:
            if ((r = cvnet_job(&j)) == CVNET_BUSY) break;
            if (r != CVNET_E_ADAPTER || j.why != CVNET_GET_TNFS) { snprintf(line, sizeof line, "fn: missing: %d %d", r, j.why); step = DONE; break; }
            missing_err = j.http;                       // TNFS's error: 2, no such file
            step = FETCH;
            break;
        case FETCH:
            snprintf(url, sizeof url, "%sfujinet/%s", tnfs, GAME_NAME);
            r = cvnet_get_file(url, &fs, GAME_DIR, GAME_NAME, size, NULL);
            if (r == CVNET_BUSY) step = FETCHING;
            else { snprintf(line, sizeof line, "fn: get_file: %d", r); step = DONE; }
            break;
        case FETCHING:
            if ((r = cvnet_job(&j)) == CVNET_BUSY) break;
            if (r) { snprintf(line, sizeof line, "fn: fetched: %d %d", r, j.why); step = DONE; }
            else step = DIR;
            break;
        case DIR:
            snprintf(url, sizeof url, "%sfujinet", tnfs);
            if (cvnet_dir_open(url) == CVNET_BUSY) step = DIROPEN;
            break;
        case DIROPEN: {
            if ((r = cvnet_job(&j)) == CVNET_BUSY) break;
            cvnet_dir_t d = {0};
            if (r || !cvnet_dir_opened(&d) || !d.extended || d.count != 3) {
                snprintf(line, sizeof line, "fn: dir open: %d %d %d", r, j.http, d.count);
                step = DONE;
            } else if (cvnet_dir_read(dirbuf, sizeof dirbuf, 2) == CVNET_BUSY) step = DIRREAD;
            break;
        }
        case DIRREAD: {
            if ((r = cvnet_job(&j)) == CVNET_BUSY) break;
            if (r) { snprintf(line, sizeof line, "fn: dir read: %d %d", r, j.http); step = DONE; break; }
            cvnet_dirent_t e;
            while (!bad && cvnet_dir_next(&e)) bad = dir_entry(&e);
            if (bad) { snprintf(line, sizeof line, "fn: %s", bad); step = DONE; }
            else if (!cvnet_dir_end()) {
                if (cvnet_dir_read(dirbuf, sizeof dirbuf, 2) != CVNET_BUSY) { snprintf(line, sizeof line, "fn: dir again"); step = DONE; }
            }
            else if (cvnet_dir_close() == CVNET_OK) step = INFO;
            else { snprintf(line, sizeof line, "fn: dir close"); step = DONE; }
            break;
        }
        case INFO:
        case INFO2:
            if (cvnet_wifi_info(&wi) != CVNET_BUSY) break;
            while ((r = cvnet_job(&j)) == CVNET_BUSY) {
                const uint32_t now = time_us_32();
                cvk_task(now);
                cvusb_task();
                cvnet_poll();
            }
            bad = r ? "info" : info_check(step == INFO);
            if (bad) { snprintf(line, sizeof line, "fn: %s", bad); step = DONE; }
            else step = step == INFO ? POWER_OFF : POWER_ON;
            break;
        case POWER_OFF:
        case POWER_ON:
            if (cvnet_power_save(step == POWER_ON) != CVNET_BUSY) break;
            while ((r = cvnet_job(&j)) == CVNET_BUSY) {
                const uint32_t now = time_us_32();
                cvk_task(now);
                cvusb_task();
                cvnet_poll();
            }
            if (r) { snprintf(line, sizeof line, "fn: power: %d", r); step = DONE; }
            else step = step == POWER_OFF ? INFO2 : FUJI;
            break;
        case FUJI:
            if (cvnet_fuji_reset(false) != CVNET_OK) break;     // (no room this moment: again)
            bad = unit_n1();
            if (bad) { snprintf(line, sizeof line, "fn: %s", bad); step = DONE; }
            else step = KEYS;
            break;
        case KEYS: {
            uint8_t k[CVAK_MAX];
            r = cvak_write(&fs, sec, CVAK_LOBBY_CREATOR, CVAK_LOBBY_APP, CVAK_KEY_NAME, (const uint8_t *)NAME, (int)strlen(NAME));
            const int n = r == FS_OK ? cvak_read(&fs, sec, CVAK_LOBBY_CREATOR, CVAK_LOBBY_APP, CVAK_KEY_NAME, k, sizeof k) : r;
            if (n != (int)strlen(NAME) || memcmp(k, NAME, (size_t)n)) { snprintf(line, sizeof line, "fn: key: %d %d", r, n); step = DONE; }
            else {
                snprintf(line, sizeof line, "%lu %d %lu %lu %.*s %d %d", (unsigned long)size, missing_err, (unsigned long)got,
                         (unsigned long)sum, n, (const char *)k, entries, folders);
                step = START;
            }
            break;
        }
        case START:
            if (!cvk_menu_start(GAME_PATH, line)) snprintf(line, sizeof line, "fn: no menu start");
            step = DONE;
            break;
        case DONE:
            break;
        }
        if (t - t_step < 20000) continue;
        t_step = t;
        if (step != START) cvk_note(line);
        const size_t n = cvs_update(&screen, draw, NULL, list, sizeof list, t);
        if (n) cvk_list(list, n, screen.out_full, screen.seq);
    }
}
