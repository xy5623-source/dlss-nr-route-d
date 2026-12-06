/* geometry probe: what the library actually pads the network to. */
#include <stdio.h>
#include "nr_frame.h"
int main(void) {
    struct { int h, w, minimum; } cases[] = {
        { 288, 512, 320 },  /* 1280x720 scale 0.4, the default floor */
        { 288, 512, 256 },  /* the same frame, a lower floor */
        { 288, 512, 192 },  /* ... down to the graph's own floor */
        { 288, 512, 128 },
        { 252, 448, 320 },  /* scale 0.35 */
        { 252, 448, 256 },
        { 252, 448, 128 },
        { 256, 456, 256 },  /* scale 0.3556 */
        { 216, 384, 320 },  /* scale 0.3 */
        { 216, 384, 256 },
        { 320, 576, 320 },  /* scale 0.4444 */
        { 360, 640, 320 },  /* scale 0.5 */
        { 360, 640, 256 },
    };
    printf("%-8s %-10s %-12s %-12s %s\n", "render", "min", "network", "MPix", "waste");
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int nh = 0, nw = 0;
        nr_frame_geometry_min(cases[i].h, cases[i].w, cases[i].minimum, &nh, &nw);
        double render = (double)cases[i].h * cases[i].w, net = (double)nh * nw;
        printf("%4dx%-3d  %-10d %4dx%-7d %-12.3f %+.1f%%\n", cases[i].w, cases[i].h, cases[i].minimum,
               nw, nh, net / 1e6, (net / render - 1.0) * 100.0);
    }
    return 0;
}
