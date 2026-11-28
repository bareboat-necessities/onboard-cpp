/* End-to-end test helper: print _NET_WM_STRUT_PARTIAL of all top-level windows. */
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <stdio.h>
int main(void) {
    Display* d = XOpenDisplay(NULL); if (!d) return 1;
    Window root = DefaultRootWindow(d), r, p, *ch; unsigned n;
    Atom strut = XInternAtom(d, "_NET_WM_STRUT_PARTIAL", False);
    XQueryTree(d, root, &r, &p, &ch, &n);
    for (unsigned i = 0; i < n; ++i) {
        Atom t; int f; unsigned long cnt, rem; unsigned char* data = NULL;
        if (XGetWindowProperty(d, ch[i], strut, 0, 12, False, XA_CARDINAL, &t, &f, &cnt, &rem, &data) == Success && data && cnt == 12) {
            long* v = (long*)data; XWindowAttributes a; XGetWindowAttributes(d, ch[i], &a);
            printf("STRUT win=0x%lx geom=%dx%d+%d+%d strut=", ch[i], a.width, a.height, a.x, a.y);
            for (int k = 0; k < 12; ++k) printf("%ld ", v[k]); printf("\n");
        }
        if (data) XFree(data);
    }
    return 0;
}
