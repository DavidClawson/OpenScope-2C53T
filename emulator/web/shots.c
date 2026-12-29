/* PC build of the simulator: press keys, write what is on the screen.
 *   shots out.ppm [signal=N] [key ...]
 *   shots texts [signal=N] [key ...]     the texts seen after the last key, as JSON lines
 * A key is a button name, or a number of milliseconds to let pass. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ui.h"

void sim_boot(void); void sim_step(int); int sim_key(int); void sim_signal(int);
void sim_text_dump(FILE *f);
void sim_power_held(int); int sim_is_off(void); const unsigned char *sim_frame(void);

int main(int argc, char **argv)
{
    static const char *const names[] = { "", "ch1", "ch2", "move", "select", "trigger", "prm",
        "auto", "save", "menu", "up", "down", "left", "right", "ok", "power", "menu-hold" };
    if (argc < 2) { fprintf(stderr, "usage: shots out.ppm [signal=N] [key|ms ...]\n"); return 2; }
    sim_boot();
    for (int a = 2; a < argc; a++)
        if (!strncmp(argv[a], "signal=", 7)) sim_signal(atoi(argv[a] + 7));
    sim_step(2500);
    for (int a = 2; a < argc; a++) {
        if (!strncmp(argv[a], "signal=", 7)) continue;
        if (argv[a][0] >= '0' && argv[a][0] <= '9') { sim_step(atoi(argv[a])); continue; }
        int id = 0;
        for (int i = 1; i <= BTN_MENU_HOLD; i++) if (!strcmp(argv[a], names[i])) id = i;
        if (!id) { fprintf(stderr, "unknown key '%s'\n", argv[a]); return 2; }
        if (id == BTN_POWER) sim_power_held(1);
        if (!sim_key(id)) { fprintf(stderr, "key '%s' was not taken\n", argv[a]); return 1; }
        const int wait = id == BTN_POWER ? 5000 : 150;
        if (!strcmp(argv[1], "texts") && a == argc - 1) { sim_step(50); break; }   /* POWER stays held */
        sim_step(wait);
        sim_power_held(0);
    }
    if (!strcmp(argv[1], "texts")) {        /* popups come and go: look often */
        for (int i = 0; i < 20; i++) {
            sim_text_dump(stdout);
            printf("\n");
            sim_step(100);
        }
        return 0;
    }
    sim_step(2000);
    FILE *f = fopen(argv[1], "wb");
    if (!f) { perror(argv[1]); return 1; }
    const unsigned char *p = sim_frame();
    fprintf(f, "P6\n320 240\n255\n");
    for (int i = 0; i < 320 * 240; i++) fwrite(p + i * 4, 1, 3, f);
    fclose(f);
    printf("off=%d\n", sim_is_off());
    return 0;
}
