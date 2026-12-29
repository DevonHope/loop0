/* The model of the GreenPAK, chip_gpak.c. It needs nothing else of the band */
#ifndef GPAK_H
#define GPAK_H
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
struct gpak { double hz, end[3]; int q[3], prev[3], fresh; bool dead, light, reset, tripped; };
void gpak_power(double hz, bool dead);
const struct gpak *gpak_pins(bool kick, bool no_charger, bool allowed);
double gpak_next(void);
bool gpak_pass(double s);
void gpak_keep(struct gpak *k, bool back);
uint8_t gpak_byte(uint8_t at);
#endif
