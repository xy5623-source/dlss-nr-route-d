// nrprepare: exercise the upstream prepare path from the CLI (stage-1 drift probe).
// usage: nrprepare <weights.safetensors> <out.safetensors>
#include <stdio.h>
#include "nr_frame.h"

int main(int argc, char **argv) {
    if (argc < 3) {
        printf("usage: nrprepare <in.safetensors> <out.safetensors>\n");
        return 2;
    }
    int rc = nr_frame_prepare(argv[1], argv[2]);
    printf("nr_frame_prepare(\"%s\") -> %d\n", argv[1], rc);
    if (rc) printf("error: %s\n", nr_frame_error());
    return rc ? 1 : 0;
}
