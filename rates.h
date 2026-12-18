#ifndef RATES_H
#define RATES_H
#include <stdint.h>
#include <stdio.h>

struct rate { double down, up; };
struct rate sample(FILE *file, double now);
void format_rate(char out[24], double bytes);
#endif
