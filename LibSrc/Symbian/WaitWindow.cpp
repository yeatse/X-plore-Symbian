#include <e32std.h>
#include <w32std.h>
#include <coemain.h>
#include <Rules.h>
#include <Util.h>
#include "WaitWindow.h"

const wchar_t *(*wait_window_text)(bool cancel);

namespace {

const int DELAY = 1000;

class C_window{
   RWsSession ws;
   RWindowGroup group;
   RWindow window;
   CWsScreenDevice *device;
   CWindowGc *gc;
   const CFont *font;
   TRequestStatus status;
   int seconds;

   void Draw(){
      TSize size = window.Size();
      TInt line = font->HeightInPixels();
      TInt base = line/2+font->AscentInPixels();
      window.Invalidate();
      window.BeginRedraw();
      gc->Activate(window);
      gc->SetPenColor(KRgbWhite);
      gc->SetBrushColor(TRgb(0x404040));
      gc->SetBrushStyle(CGraphicsContext::ESolidBrush);
      gc->DrawRect(TRect(size));
      gc->SetBrushStyle(CGraphicsContext::ENullBrush);
      gc->UseFont(font);
      TBuf<128> text;
      text.Copy(TPtrC((const TUint16*)wait_window_text(false)).Left(100));
      text.AppendFormat(_L("  %d"), seconds);
      gc->DrawText(text, TPoint(line/2, base));
      TPtrC cancel((const TUint16*)wait_window_text(true));
      gc->DrawText(cancel, TPoint(size.iWidth-line/2-font->TextWidthInPixels(cancel), base+line+line/2));
      gc->DiscardFont();
      gc->Deactivate();
      window.EndRedraw();
      ws.Flush();
   }
public:
   bool cancelled;

   C_window(): device(NULL), gc(NULL), font(NULL), status(KErrNone), seconds(0), cancelled(false){}
   ~C_window(){
      if(status==KRequestPending){
         ws.EventReadyCancel();
         User::WaitForRequest(status);
      }
      delete gc;
      window.Close();
      group.Close();
      delete device;
      ws.Close();
   }

   bool Open(){
      font = CCoeEnv::Static() ? CCoeEnv::Static()->NormalFont() : NULL;
      if(!font || !wait_window_text || ws.Connect())
         return false;
      device = new CWsScreenDevice(ws);
      group = RWindowGroup(ws);
      window = RWindow(ws);
      if(!device || device->Construct() || device->CreateContext(gc) || group.Construct((TUint32)this, ETrue) ||
         window.Construct(group, (TUint32)this+1))
         return false;
      TSize screen = device->SizeInPixels();
      TInt height = font->HeightInPixels()*7/2;
      window.SetExtent(TPoint(0, screen.iHeight-height), TSize(screen.iWidth, height));
      group.SetOrdinalPosition(0);
      window.Activate();
      ws.EventReady(&status);
      return true;
   }

   void Poll(int waited){
      while(status!=KRequestPending){
         User::WaitForRequest(status);
         TWsEvent e;
         ws.GetEvent(e);
         if(e.Type()==EEventKey){
            TUint code = e.Key()->iCode;
            if(code==EKeyDevice1 || code==EKeyEscape || code==EKeyBackspace || code==EKeyNo)
               cancelled = true;
         }else if(e.Type()==EEventPointer && e.Pointer()->iType==TPointerEvent::EButton1Up)
            cancelled = true;
         ws.EventReady(&status);
      }
      if(waited/1000>seconds){
         seconds = waited/1000;
         Draw();
      }
   }
};

C_window *window;
bool took_focus;
bool failed;   //do not try to open it again during the same work
int depth;

}

void XplWaitBegin(){ ++depth; }

int XplWait(int waited){
   if(!window && waited>=DELAY && !failed){
      window = new C_window;
      if(!window || !window->Open()){
         delete window;
         window = NULL;
         failed = true;
      }else
         took_focus = true;
   }
   if(!window)
      return 0;
   if(!window->cancelled)
      window->Poll(waited);
   return window->cancelled;
}

int XplWaitTookFocus(){
   bool ret = took_focus;
   took_focus = false;
   return ret;
}

int XplWaitEnd(){
   bool cancelled = window && window->cancelled;
   if(!--depth){
      delete window;
      window = NULL;
      failed = false;
   }
   return cancelled;
}
