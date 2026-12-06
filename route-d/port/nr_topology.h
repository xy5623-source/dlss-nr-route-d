/* nr_topology -- the block table of the recovered network, ported from
 * MLX-DLSS python/mlxdlss/topology.py. One table per depth vector; HT is
 * (4,4,6,8,8) with 71 blocks, SMALL is (2,2,2,2,2) with 31.
 *
 * This is step 0 of porting the SMALL graph into libnr_frame: the C graph
 * hard-codes 71 and the HT stage boundaries, so it needs this table first.
 *
 * Source: MLX-DLSS, https://github.com/iamwavecut/MLX-DLSS (Apache License 2.0,
 * Copyright 2026 MLX-DLSS contributors), python/mlxdlss/topology.py at
 * 7870371e8bf6c03967213f1a5d40db6c5a3bee38. Changed: translated to a C enum and
 * static table, reduced to the families and ranges this port needs; the Python
 * class hierarchy, geometry helpers and validation are not carried over. See
 * NOTICE for the full statement.
 */
#ifndef NR_TOPOLOGY_H
#define NR_TOPOLOGY_H

enum {
    NR_FAM_PRE = 0, NR_FAM_WINDOW, NR_FAM_DOWNSAMPLE, NR_FAM_SPLIT,
    NR_FAM_SPLIT_TRANSITION, NR_FAM_GLOBAL, NR_FAM_BRIDGE, NR_FAM_UPSAMPLE,
    NR_FAM_POST, NR_FAM_COUNT
};

typedef struct {
    int index;
    int family;      /* NR_FAM_* */
    int channels;    /* 32/64/128/256/512/1024 */
    int heads;       /* 1/2/4/8/16/32 */
    int hidden;      /* FFN width */
    int phase;       /* window origin phase mod 4, -1 when no window attention */
} nr_block_spec;

#define NR_MAX_BLOCKS 128

typedef struct {
    int depths[5];
    int global_blocks;
    int count;
    nr_block_spec blocks[NR_MAX_BLOCKS];
} nr_topology;

/* Returns 0 on success, -1 on an invalid depth vector. */
int nr_topology_init(nr_topology *t, const int depths[5], int global_blocks);
const char *nr_family_name(int family);

#endif
