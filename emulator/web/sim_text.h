/* Force-included into every firmware file of the simulator (see Makefile), so
 * a translated "Min %s    Max %s" is found before the numbers go in. */
#ifndef SIM_TEXT_H
#define SIM_TEXT_H
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
int sim_snprintf(char *buf, size_t size, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#undef snprintf
#define snprintf sim_snprintf
#endif
