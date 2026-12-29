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

   // Without seconds there is only one line, for cancelling.
   void Draw(){
      TSize size = device->SizeInPixels();
      TInt line = font->HeightInPixels();
      TInt top = size.iHeight;
      size.iHeight = seconds ? line*7/2 : line*2;
      window.SetExtent(TPoint(0, top-size.iHeight), size);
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
      if(seconds){
         TBuf<128> text;
         text.Copy(TPtrC((const TUint16*)wait_window_text(false)).Left(100));
         text.AppendFormat(_L("  %d"), seconds);
         gc->DrawText(text, TPoint(line/2, base));
         base += line+line/2;
      }
      TPtrC cancel((const TUint16*)wait_window_text(true));
      gc->DrawText(cancel, TPoint(size.iWidth-line/2-font->TextWidthInPixels(cancel), base));
      gc->DiscardFont();
      gc->Deactivate();
      window.EndRedraw();
      ws.Flush();
   }
public:
   bool cancelled;

   C_window(): device(NULL), gc(NULL), font(NULL), status(KErrNone), seconds(-1), cancelled(false){}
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
      TInt height = font->HeightInPixels()*2;
      window.SetExtent(TPoint(0, screen.iHeight-height), TSize(screen.iWidth, height));
      group.SetOrdinalPosition(0);
      window.Activate();
      ws.EventReady(&status);
      return true;
   }

   void Poll(){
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
   }

   void Show(int s){
      if(seconds!=s){
         seconds = s;
         Draw();
      }
   }
   int Seconds() const{ return seconds; }
};

C_window *window;
bool took_focus;
bool failed;   //do not try to open it again during the same work
int depth;

}

void XplWaitBegin(){ ++depth; }

static int Wait(int waited, bool progress){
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
   if(!window->cancelled){
      window->Poll();
      if(progress)
         window->Show(0);
      else if(waited/1000>window->Seconds())
         window->Show(waited/1000);
   }
   return window->cancelled;
}

int XplWait(int waited){ return Wait(waited, false); }
int XplWaitProgress(int waited){ return Wait(waited, true); }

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
