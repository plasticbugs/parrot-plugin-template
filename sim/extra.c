// extra.c -- SDK calls that test/host/host.c doesn't answer (its examples
// don't make them) but real plugins do: the NES plugin's heap and
// watchdog, the frame kernel's way back to the menu after a fault, the
// chip's registers that emulator plugins read, and the free RAM past
// .bss. Candidates to move into host.c.
#include "sim.h"

#include <stdbool.h>
#include <stdint.h>

#include "cvdiag.h"
#include "cvframes.h"
#include "cvheap.h"
#include "cvxip.h"
#include "hardware/structs/sio.h"
#include "hardware/watchdog.h"

// the RAM a plugin takes from the linker's __bss_end__ to the launch block
// (sim/CMakeLists.txt makes the plugin's __bss_end__ this): as much as the
// heap below has. A plugin's own end for it is its --define, since the
// launch block's address isn't one on this computer:
//   --define 'GB_FREE_END=(__bss_end__ + SIM_FREE_RAM)'
#if defined(_MSC_VER) && !defined(__clang__)
__declspec(align(16)) uint8_t sim_free_ram[SIM_FREE_RAM];
#else
_Alignas(16) uint8_t sim_free_ram[SIM_FREE_RAM];
#endif

watchdog_hw_t sim_watchdog_hw;
sio_hw_t sim_sio_hw;

// the desktop's malloc has room; this is about what the cart's heap has
// once a plugin of a few hundred K is loaded (the cart says nothing like it:
// docs/simulator.md, "What the simulator can't show you")
uint32_t cvheap_free(void) { return SIM_FREE_RAM; }
uint32_t cvheap_largest(void) { return SIM_FREE_RAM; }
uint32_t cvheap_reserve(void) { return SIM_FREE_RAM; }

void watchdog_enable(uint32_t delay_ms, bool pause_on_debug) {
    (void)delay_ms;
    (void)pause_on_debug;
    sim_watchdog_hw.ctrl |= WATCHDOG_CTRL_ENABLE_BITS;
}
void watchdog_update(void) {}
bool watchdog_caused_reboot(void) { return false; }

void cvd_stack(void *base, uint32_t bytes) { (void)base; (void)bytes; }
uint32_t cvd_stack_used(void) { return 0; }

bool cvxip_fast(void) { return true; }

void cvf_menu_now(void) {
    model_end();
    for (;;) {}
}
