#include <stdio.h>
extern int xmx_open(void);
extern const char *xmx_path(void);
extern int xmx_coopvec(void);
extern int xmx_portable(void);
extern const char *xmx_device(void);
int main(void) {
    int rc = xmx_open();
    printf("xmx_open=%d\n", rc);
    if (rc == 0) {
        printf("device=%s\n", xmx_device());
        printf("portable=%d coopvec=%d\n", xmx_portable(), xmx_coopvec());
        printf("path=%s\n", xmx_path());
    }
    return 0;
}
