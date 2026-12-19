/* The real LCD driver (drivers/lcd.c), writing to a modelled ST7789 instead
 * of the bus: the same hook and model tests/test_lcd_shadow.c uses. */
#include <stdint.h>
#include "sim.h"
#define LCD_HOST_BUS 1
#include "../../firmware/src/drivers/lcd.c"

uint16_t sim_panel[LCD_HEIGHT][LCD_WIDTH];
static uint16_t xs, xe = LCD_WIDTH - 1, ys, ye = LCD_HEIGHT - 1, cx, cy, param[4];
static uint8_t  cmd, nparam;

void lcd_host_bus_cmd(uint16_t v)
{
    cmd = (uint8_t)v;
    nparam = 0;
    if (cmd == ST7789_RAMWR) { cx = xs; cy = ys; }
}

void lcd_host_bus_dat(uint16_t v)
{
    if (cmd == ST7789_CASET || cmd == ST7789_RASET) {
        if (nparam < 4) param[nparam++] = v & 0xFFu;
        if (nparam == 4) {
            uint16_t a = (uint16_t)(param[0] << 8 | param[1]), b = (uint16_t)(param[2] << 8 | param[3]);
            if (cmd == ST7789_CASET) { xs = a; xe = b; } else { ys = a; ye = b; }
        }
        return;
    }
    if (cmd != ST7789_RAMWR) return;
    if (cx < LCD_WIDTH && cy < LCD_HEIGHT) sim_panel[cy][cx] = v;
    if (++cx > xe) { cx = xs; if (++cy > ye) cy = ys; }
}
