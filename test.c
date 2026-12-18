#define _GNU_SOURCE
#include "rates.h"
#include <assert.h>
#include <string.h>

#define DEV(name, rx, tx) name ": " #rx " 0 0 0 0 0 0 0 " #tx " 0 0 0 0 0 0 0\n"

static void check(char *rows, double now, double down, double up)
{
    FILE *input = fmemopen(rows, strlen(rows), "r");
    assert(input);
    struct rate r = sample(input, now);
    fclose(input);
    assert(r.down == down && r.up == up);
}

static void unit(double n, const char *expected)
{
    char out[24];
    format_rate(out, n);
    assert(!strcmp(out, expected));
}

int main(void)
{
    check(DEV("lo", 1, 1) DEV("test0", 4000000000, 10), 1, 0, 0);
    check(DEV("lo", 200, 30) DEV("test0", 6000000000, 210)
          DEV("test1", 9000, 20), 3, 1000000000, 100);
    check(DEV("test1", 9400, 120) DEV("test0", 3, 410), 3.5, 800, 600);
    check(DEV("test1", 9500, 1), 4.5, 100, 0);
    check(DEV("test0", 9000, 9000), 5.5, 0, 0);
    assert(sample(NULL, 6).down < 0);
    check(DEV("test0", 18000, 18000), 7, 0, 0);
    unit(-1, "-- KB/s");
    unit(0, "0.00 KB/s");
    unit(1520, "1.52 KB/s");
    unit(36300, "36.3 KB/s");
    unit(999000, "999 KB/s");
    unit(999999, "1.00 MB/s");
    unit(1000000, "1.00 MB/s");
    unit(12600000, "12.6 MB/s");
    unit(1250000000, "1250 MB/s");
    puts("Rate tests passed.");
}
