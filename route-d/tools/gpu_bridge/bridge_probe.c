/* bridge_probe -- what each compute backend says it can do.
 *
 *   bridge_probe            both backends
 *   bridge_probe vulkan     one of them
 *   bridge_probe d3d12
 *
 * The point is the row that differs: a caller that wants one code path on Intel, AMD and
 * NVIDIA has to read these knobs, because they are where the backends stop agreeing.
 */
#include <stdio.h>
#include <string.h>
#include "gpu_bridge.h"

static int show(const char *which)
{
	int rc = gb_open(which);
	if (rc) { printf("%-7s FAIL(%d)  %s\n", which, rc, gb_error()); return rc; }
	const gb_caps *c = gb_caps_get();
	printf("%-7s device=\"%s\"\n", c->runtime, c->device);
	printf("        coopmat=%d portable=%d coopvec=%d discrete=%d\n",
	       c->coopmat, c->portable, c->coopvec, c->discrete);
	printf("        preserve16=%d half_by_cast=%d half_bits=%d staged_packed=%d\n",
	       c->preserve16, c->half_by_cast, c->half_bits, c->staged_packed);
	printf("        dll=%s\n", gb_path());
	if (c->missing) printf("        missing(%d): %s\n", c->missing, c->missing_names);
	gb_close();
	return 0;
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 1) return show(argv[1]) ? 1 : 0;
	int a = show("vulkan");
	int b = show("d3d12");
	return (a && b) ? 1 : 0;
}
