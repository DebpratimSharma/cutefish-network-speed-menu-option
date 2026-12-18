#include "rates.h"
#include <inttypes.h>
#include <net/if.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct link {
    char name[IF_NAMESIZE];
    uint64_t rx, tx;
    bool physical, seen;
};

// Pin a baseline to each interface. Ignore software devices when hardware
// is present so VPNs, bridges and containers don't count packets twice.
struct rate sample(FILE *file, double now)
{
    static struct link *links;
    static size_t count;
    static double previous;
    struct rate total[2] = {0};
    bool hardware = false;
    double elapsed = now - previous;
    char line[512];
    while (file && fgets(line, sizeof line, file)) {
        char name[IF_NAMESIZE];
        uint64_t rx, tx;
        if (sscanf(line, " %15[^:]: %"SCNu64" %*s %*s %*s %*s %*s %*s %*s %"SCNu64,
                   name, &rx, &tx) != 3 || !strcmp(name, "lo"))
            continue;
        size_t i = 0;
        while (i < count && strcmp(name, links[i].name)) ++i;
        if (i == count) {
            struct link *p = realloc(links, (count + 1) * sizeof *p);
            if (!p) continue;
            links = p;
            char path[64];
            snprintf(path, sizeof path, "/sys/class/net/%s/device", name);
            links[count++] = (struct link){.physical = access(path, F_OK) == 0};
            strcpy(links[i].name, name);
        } else if (elapsed > 0) {
            struct rate *r = &total[links[i].physical];
            if (rx >= links[i].rx) r->down += (rx - links[i].rx) / elapsed;
            if (tx >= links[i].tx) r->up += (tx - links[i].tx) / elapsed;
        }
        hardware |= links[i].physical;
        links[i].rx = rx;
        links[i].tx = tx;
        links[i].seen = true;
    }
    for (size_t i = count; i-- > 0;) {
        if (!links[i].seen) links[i] = links[--count];
        else links[i].seen = false;
    }
    previous = now;
    if (!file || ferror(file)) {
        count = 0;
        return (struct rate){-1, -1};
    }
    return total[hardware];
}

void format_rate(char out[24], double bytes)
{
    if (bytes < 0) {
        strcpy(out, "-- KB/s");
        return;
    }
    // Promote a value that would round to 1000 KB/s.
    bool mb = bytes >= 999500;
    double value = bytes / (mb ? 1000000 : 1000);
    int decimals = value < 9.995 ? 2 : value < 99.95 ? 1 : 0;
    snprintf(out, 24, "%.*f %s", decimals, value, mb ? "MB/s" : "KB/s");
}
