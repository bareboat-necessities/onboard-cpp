/* End-to-end test helper: a focused X11 window at 0,0 (400x100) that prints
 * typed text and mouse button events. */
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    Display* d = XOpenDisplay(NULL);
    if (!d) return 1;
    Window w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 400, 100, 0, 0, 0xffffff);
    XSelectInput(d, w, KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask | ExposureMask |
                         StructureNotifyMask);
    XStoreName(d, w, "xtarget");
    XMapWindow(d, w);
    XIM im = XOpenIM(d, NULL, NULL, NULL);
    XIC ic = im ? XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, w, NULL) : NULL;
    for (;;) {
        XEvent ev;
        XNextEvent(d, &ev);
        if (ev.type == MapNotify) {
            XSetInputFocus(d, w, RevertToParent, CurrentTime);
            printf("READY\n");
            fflush(stdout);
        }
        else if (ev.type == KeyPress) {
            char buf[64] = {0};
            KeySym ks = 0;
            int n = ic ? Xutf8LookupString(ic, &ev.xkey, buf, sizeof(buf) - 1, &ks, NULL)
                       : XLookupString(&ev.xkey, buf, sizeof(buf) - 1, &ks, NULL);
            buf[n > 0 ? n : 0] = 0;
            printf("KEY keycode=%u state=0x%x keysym=0x%lx text=[%s]\n", ev.xkey.keycode, ev.xkey.state, ks, buf);
            fflush(stdout);
        }
        else if (ev.type == ButtonPress || ev.type == ButtonRelease) {
            printf("BUTTON %s button=%u at %d,%d state=0x%x\n", ev.type == ButtonPress ? "press" : "release",
                   ev.xbutton.button, ev.xbutton.x, ev.xbutton.y, ev.xbutton.state);
            fflush(stdout);
        }
    }
}
