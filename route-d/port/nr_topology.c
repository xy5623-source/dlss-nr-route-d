#include "nr_topology.h"
#include <string.h>

static const char *const FAMILY_NAMES[NR_FAM_COUNT] = {
    "pre", "window", "downsample", "split", "split_transition",
    "global", "bridge", "upsample", "post"
};

static const int ENCODER_CHANNELS[4] = { 32, 64, 128, 256 };
#define SPLIT_CHANNELS 512
#define GLOBAL_CHANNELS 1024

static int heads_for(int channels) {
    switch (channels) {
    case 32: return 1;
    case 64: return 2;
    case 128: return 4;
    case 256: return 8;
    case SPLIT_CHANNELS: return 16;
    case GLOBAL_CHANNELS: return 32;
    default: return 0;
    }
}

static int hidden_for(int channels) {
    switch (channels) {
    case 32: return 128;
    case 64: return 224;
    case 128: return 384;
    case 256: return 704;
    case SPLIT_CHANNELS: return 512;
    case GLOBAL_CHANNELS: return 4096;
    default: return 0;
    }
}

static void add(nr_topology *t, int family, int channels, int phase) {
    nr_block_spec *b = &t->blocks[t->count];
    b->index = t->count;
    b->family = family;
    b->channels = channels;
    b->heads = heads_for(channels);
    b->hidden = hidden_for(channels);
    b->phase = phase;
    t->count++;
}

int nr_topology_init(nr_topology *t, const int depths[5], int global_blocks) {
    memset(t, 0, sizeof(*t));
    for (int i = 0; i < 5; i++) {
        if (depths[i] < 1) return -1;
        t->depths[i] = depths[i];
    }
    if (global_blocks < 1) return -1;
    t->global_blocks = global_blocks;

    add(t, NR_FAM_PRE, 32, 0);
    for (int stage = 0; stage < 4; stage++) {
        int depth = t->depths[stage];
        for (int i = 0; i < depth; i++)
            add(t, (i == depth - 1) ? NR_FAM_DOWNSAMPLE : NR_FAM_WINDOW,
                ENCODER_CHANNELS[stage], i & 3);
    }
    for (int i = 0; i < t->depths[4]; i++)
        add(t, (i == t->depths[4] - 1) ? NR_FAM_SPLIT_TRANSITION : NR_FAM_SPLIT,
            SPLIT_CHANNELS, i & 3);
    for (int i = 0; i < t->global_blocks; i++)
        add(t, NR_FAM_GLOBAL, GLOBAL_CHANNELS, -1);
    add(t, NR_FAM_BRIDGE, GLOBAL_CHANNELS, -1);
    for (int j = 0; j < t->depths[4]; j++)
        add(t, NR_FAM_SPLIT, SPLIT_CHANNELS, (t->depths[4] + j) & 3);
    for (int stage = 3; stage >= 0; stage--) {
        int depth = t->depths[stage];
        for (int j = 0; j < depth; j++)
            add(t, (j == 0) ? NR_FAM_UPSAMPLE : NR_FAM_WINDOW,
                ENCODER_CHANNELS[stage], (depth + j) & 3);
    }
    add(t, NR_FAM_POST, 32, 1);
    return 0;
}

const char *nr_family_name(int family) {
    if (family < 0 || family >= NR_FAM_COUNT) return "?";
    return FAMILY_NAMES[family];
}
