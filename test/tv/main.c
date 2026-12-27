// test/tv: which TV the console drives (cvf_tv_t()) and an emulator's frames
// for each of its frames (cvpace.h), on the models, for test/run.sh's pal
// test. A frame plugin whose "emulator" only counts its frames. The note
// says the TV, the lists and the frames run in 4 seconds, and the most in
// one list. After every 50th list it is busy for 45 ms, so the console
// starts frames it doesn't see.
#include <stdio.h>

#include "pico/stdlib.h"

#include "cvframes.h"
#include "cvpace.h"
#include "gbkernel.h"
#include "handoff.h"

int main(void) {
    static const cvf_config_t cfg = {gbkernel_bin, GBKERNEL_BIN_LEN, handoff_bin, HANDOFF_BIN_LEN};
    static uint8_t list[] = {3, 0x04, 0x87, 0, 0};      // the backdrop's colour
    cvf_start(&cfg);
    cvpace_t pace;
    cvpace_start(&pace, cvf_tv_t());
    uint32_t seen = cvf_frames(), lists = 0, ran = 0, most = 0;
    const uint32_t t0 = time_us_32();
    bool said = false;
    for (;;) {
        const uint32_t t = time_us_32();
        cvf_task(t);
        if (!said && t - t0 >= 4000000) {
            char note[64];
            said = true;
            snprintf(note, sizeof note, "%s: %u lists %u frames, %u", cvf_tv_pal() ? "PAL" : "NTSC", (unsigned)(lists % 1000u),
                     (unsigned)(ran % 1000u), (unsigned)(most % 10u));
            cvf_note(note);
        }
        const uint32_t n = cvf_frames() - seen;
        if (!n) continue;
        seen += n;
        const uint32_t run = (uint32_t)cvpace_frames(&pace, n);
        if (run > most) most = run;
        ran += run;
        lists++;
        list[1] = cvf_tv_pal() ? 4 : 6;                 // blue on PAL, red on NTSC
        while (!cvf_publish(list, sizeof list)) cvf_task(time_us_32());
        if (lists % 50 == 0) sleep_ms(45);              // a busy one: the console waits a frame or two
    }
}
