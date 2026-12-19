/* Web simulator: the pieces the sim_*.c files share. */
#ifndef SIM_H
#define SIM_H
#include <stdbool.h>
#include <stdint.h>

/* sim_rtos.c: coroutines, a millisecond clock, queues, timers. */
void sim_rtos_tick(void);               /* one millisecond, then run what is due */

/* sim_lcd.c: the modelled ST7789 panel. */
extern uint16_t sim_panel[240][320];    /* RGB565 */

/* sim_hw.c: the FPGA, meter chip and battery stand-ins. */
void sim_hw_init(void);
void sim_hw_tick(void);                 /* once a millisecond */
void sim_hw_set_signal(int preset);     /* what is on the scope inputs */
#endif
