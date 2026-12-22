// Minimal private EWMH fixture. It manages only its isolated Xvfb display.
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <cstdio>
#include <map>
#include <array>
int main() {
  auto *d=XOpenDisplay(nullptr);if(!d)return 1;
  const auto root=DefaultRootWindow(d);
  const auto atom=[&](const char*s){return XInternAtom(d,s,False);};
  const auto check=atom("_NET_SUPPORTING_WM_CHECK"),supported=atom("_NET_SUPPORTED");
  const auto state=atom("_NET_WM_STATE"),full=atom("_NET_WM_STATE_FULLSCREEN"),wmstate=atom("WM_STATE");
  Window self=XCreateSimpleWindow(d,root,0,0,1,1,0,0,0);
  XChangeProperty(d,root,check,XA_WINDOW,32,PropModeReplace,reinterpret_cast<unsigned char*>(&self),1);
  XChangeProperty(d,self,check,XA_WINDOW,32,PropModeReplace,reinterpret_cast<unsigned char*>(&self),1);
  Atom caps[]={state,full,atom("_NET_ACTIVE_WINDOW")};
  XChangeProperty(d,root,supported,XA_ATOM,32,PropModeReplace,reinterpret_cast<unsigned char*>(caps),3);
  const char name[]="FreeJ isolated test WM";
  XChangeProperty(d,self,atom("_NET_WM_NAME"),atom("UTF8_STRING"),8,PropModeReplace,reinterpret_cast<const unsigned char*>(name),sizeof(name)-1);
  XSelectInput(d,root,SubstructureRedirectMask|SubstructureNotifyMask);
  XSync(d,False);puts("ready");fflush(stdout);
  std::map<Window,std::array<int,4>> geometry;
  for(;;) {
    XEvent e;XNextEvent(d,&e);
    if(e.type==MapRequest) {
      long normal[]={NormalState,None};
      XChangeProperty(d,e.xmaprequest.window,wmstate,wmstate,32,PropModeReplace,reinterpret_cast<unsigned char*>(normal),2);
      XMapWindow(d,e.xmaprequest.window);
    } else if(e.type==ConfigureRequest) {
      auto &r=e.xconfigurerequest;XWindowChanges c{r.x,r.y,r.width,r.height,r.border_width,r.above,r.detail};
      XConfigureWindow(d,r.window,r.value_mask,&c);
    } else if(e.type==ClientMessage && e.xclient.message_type==atom("WM_CHANGE_STATE") && e.xclient.data.l[0]==IconicState) {
      long iconic[]={IconicState,None};
      XChangeProperty(d,e.xclient.window,wmstate,wmstate,32,PropModeReplace,reinterpret_cast<unsigned char*>(iconic),2);
      XUnmapWindow(d,e.xclient.window);
    } else if(e.type==ClientMessage && e.xclient.message_type==state &&
              (Atom(e.xclient.data.l[1])==full || Atom(e.xclient.data.l[2])==full)) {
      auto w=e.xclient.window;
      bool enabled=e.xclient.data.l[0]==1 || (e.xclient.data.l[0]==2 && !geometry.contains(w));
      if(enabled) {
        XWindowAttributes a;XGetWindowAttributes(d,w,&a);geometry[w]={a.x,a.y,a.width,a.height};
        XChangeProperty(d,w,state,XA_ATOM,32,PropModeReplace,reinterpret_cast<unsigned char const*>(&full),1);
        XMoveResizeWindow(d,w,0,0,DisplayWidth(d,DefaultScreen(d)),DisplayHeight(d,DefaultScreen(d)));
      } else {
        XDeleteProperty(d,w,state);
        if(geometry.contains(w)){auto g=geometry[w];XMoveResizeWindow(d,w,g[0],g[1],g[2],g[3]);geometry.erase(w);}
      }
    }
    XFlush(d);
  }
}
