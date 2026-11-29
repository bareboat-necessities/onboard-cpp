/* End-to-end test helper: click (or press/drag/release) at root coordinates via XTest.
 * usage: xclick x y [hold_ms]        click
 *        xclick drag x1 y1 x2 y2     press at 1, long press, move to 2, release
 *        xclick swipe x1 y1 x2 y2    press at 1, move to 2 right away, release
 *        xclick move x y             just move the pointer there
 *        xclick key keycode          press and release a key */
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char** argv)
{
    Display* d = XOpenDisplay(NULL);
    if (!d || argc < 3) return 1;
    if (strcmp(argv[1], "key") == 0) {
        XTestFakeKeyEvent(d, (unsigned)atoi(argv[2]), True, 0);
        XSync(d, False); usleep(30 * 1000);
        XTestFakeKeyEvent(d, (unsigned)atoi(argv[2]), False, 0);
    } else if (strcmp(argv[1], "move") == 0) {
        if (argc < 4) return 1;  /* not a click at (0, y) */
        XTestFakeMotionEvent(d, -1, atoi(argv[2]), atoi(argv[3]), 0);
    } else if (strcmp(argv[1], "drag") == 0 || strcmp(argv[1], "swipe") == 0) {
        if (argc < 6) return 1;
        XTestFakeMotionEvent(d, -1, atoi(argv[2]), atoi(argv[3]), 0);
        XTestFakeButtonEvent(d, 1, True, 0);
        XSync(d, False);
        usleep(strcmp(argv[1], "drag") == 0 ? 800 * 1000 : 20 * 1000);  /* long press or not */
        for (int i = 1; i <= 10; ++i) {
            int x = atoi(argv[2]) + (atoi(argv[4]) - atoi(argv[2])) * i / 10;
            int y = atoi(argv[3]) + (atoi(argv[5]) - atoi(argv[3])) * i / 10;
            XTestFakeMotionEvent(d, -1, x, y, 0);
            XSync(d, False); usleep(30 * 1000);
        }
        XTestFakeButtonEvent(d, 1, False, 0);
    } else {
        int hold = argc > 3 ? atoi(argv[3]) : 30;
        XTestFakeMotionEvent(d, -1, atoi(argv[1]), atoi(argv[2]), 0);
        XTestFakeButtonEvent(d, 1, True, 0);
        XSync(d, False); usleep(hold * 1000);
        XTestFakeButtonEvent(d, 1, False, 0);
    }
    XSync(d, False);
    XCloseDisplay(d);
    return 0;
}
