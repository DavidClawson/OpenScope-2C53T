/* The few MCU names the UI sources touch, backed by plain memory. Nothing
 * here models hardware: a write is remembered and has no effect. */
#ifndef SIM_AT32_H
#define SIM_AT32_H
#include <stdint.h>

typedef struct { uint32_t cfglr, cfghr, idt, odt, scr, clr; } sim_gpio_t;
typedef struct { uint32_t CTRL, CYCCNT; } sim_dwt_t;
typedef struct { uint32_t DEMCR; } sim_coredebug_t;
extern sim_gpio_t      sim_gpio[5];
extern sim_dwt_t       sim_dwt;
extern sim_coredebug_t sim_coredebug;
extern uint32_t        system_core_clock;

#define GPIOA     (&sim_gpio[0])
#define GPIOB     (&sim_gpio[1])
#define GPIOC     (&sim_gpio[2])
#define GPIOD     (&sim_gpio[3])
#define GPIOE     (&sim_gpio[4])
#define DWT       (&sim_dwt)
#define CoreDebug (&sim_coredebug)
#define DWT_CTRL_CYCCNTENA_Msk      1u
#define CoreDebug_DEMCR_TRCENA_Msk  1u
#define __DSB()           ((void)0)
#define __ISB()           ((void)0)
#define __disable_irq()   ((void)0)
#define __enable_irq()    ((void)0)

void NVIC_SystemReset(void);            /* sim_main.c: the page restarts */

/* Startup on Boot is stored in MCU flash; here the writes go nowhere. */
#define FLASH_OPERATE_DONE 0
static inline void flash_unlock(void) {}
static inline void flash_lock(void) {}
static inline int  flash_sector_erase(uint32_t a) { (void)a; return 1; }
static inline int  flash_word_program(uint32_t a, uint32_t d) { (void)a; (void)d; return 1; }
#endif
