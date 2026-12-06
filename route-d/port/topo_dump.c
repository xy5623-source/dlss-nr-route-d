#include <stdio.h>
#include "nr_topology.h"

static void dump(const char *name, const int depths[5], int g) {
    nr_topology t;
    if (nr_topology_init(&t, depths, g)) { printf("%s failed\n", name); return; }
    printf("%s %d\n", name, t.count);
    for (int i = 0; i < t.count; i++) {
        const nr_block_spec *b = &t.blocks[i];
        printf("%d,%s,%d,%d,%d,%d\n", b->index, nr_family_name(b->family),
               b->channels, b->heads, b->hidden, b->phase);
    }
}

int main(void) {
    const int ht[5] = { 4, 4, 6, 8, 8 };
    const int small[5] = { 2, 2, 2, 2, 2 };
    dump("ht", ht, 8);
    dump("small", small, 8);
    return 0;
}
