//----------------------------
// Multi-platform mobile library
// (c) Lonely Cat Games
//----------------------------
#include <E32Std.h>
#include <UI\SkinnedApp.h>

//----------------------------

#ifdef USE_SYSTEM_SKIN

void C_application_skinned::EnableSkins(byte en){
   use_skins = en;
   if(!use_skins)
      skin_imp = NULL;
}

#ifdef S60
#include <AknsUtils.h>
#include <AknsBasicBackgroundControlContext.h>
#include <AknsDrawUtils.h>
#include <CoeCntrl.h>

//----------------------------
// Skin element rendered in one size, for 16-bit back buffer.
class C_skin_piece: public C_unknown{
   enum{ RGB_MASK = 0x07e0f81f };   //R5B5 in low word, G6 in high word, with space for multiplication by 5 bits
public:
   TAknsItemID id;
   int sx, sy;
   dword border;
   dword last_use;
   C_buffer<dword> pixels;    //color premultiplied by alpha (RGB_MASK), bits 5-10 = weight of background (0-32)

   bool Render();
   void Draw(C_application_base &app, int x, int y) const;
};

//----------------------------

bool C_skin_piece::Render(){

   CFbsBitmap bmp;
   if(bmp.Create(TSize(sx, sy), (TDisplayMode)11))    //EColor16MU
      return false;
   CFbsBitmapDevice *dev = NULL;
   TRAPD(err, dev = CFbsBitmapDevice::NewL(&bmp));
   if(err)
      return false;
   CFbsBitGc *gc = NULL;
   bool ok = (dev->CreateContext(gc)==KErrNone);
   if(ok){
      pixels.Assign(sx*sy);
      const TRect rc(0, 0, sx, sy);
      TRect rc_in = rc;
      rc_in.Shrink(border, border);
      const int pitch = bmp.ScanLineLength(sx, (TDisplayMode)11);
                              //alpha is the difference between drawing over white and over black
      for(int pass=0; pass<2 && ok; pass++){
         bmp.LockHeap();
         MemSet(bmp.DataAddress(), !pass ? 0xff : 0, pitch*sy);
         bmp.UnlockHeap();
         ok = AknsDrawUtils::DrawFrame(AknsUtils::SkinInstance(), *gc, rc, rc_in, id, KAknsIIDDefault, KAknsDrawParamDefault);
         if(!ok)
            break;
         bmp.LockHeap();
         const byte *src = (const byte*)bmp.DataAddress();
         dword *dst = pixels.Begin();
         for(int y=0; y<sy; y++, src += pitch){
            for(int x=0; x<sx; x++, dst++){
               const dword p = ((const dword*)src)[x] & 0xffffff;
               if(!pass){
                  *dst = p;
                  continue;
               }
                              //use the smallest difference, so that blending can't overflow
               int inv = 255;
               for(int i=0; i<24; i+=8)
                  inv = Min(inv, int((*dst>>i)&0xff) - int((p>>i)&0xff));
               inv = Max(inv, 0);
                              //rounded down, so that sum with the background fits into 5 and 6 bits
               *dst = ((p>>8)&0xf800) | ((p>>3)&0x1f) | ((p&0xfc00)<<11) | (((inv + (inv>>7))>>3)<<5);
            }
         }
         bmp.UnlockHeap();
      }
   }
   delete gc;
   delete dev;
   return ok;
}

//----------------------------

void C_skin_piece::Draw(C_application_base &app, int x, int y) const{

   byte *bbuf = (byte*)app.GetBackBuffer();
   S_rect rc;
   rc.SetIntersection(app.GetClipRect(), S_rect(x, y, sx, sy));
   if(!bbuf || rc.IsEmpty())
      return;
   const dword pitch = app.GetScreenPitch();
   bbuf += rc.y*pitch;
   const dword *src = pixels.Begin() + (rc.y-y)*sx + rc.x-x;
   for(int h=rc.sy; h--; bbuf += pitch, src += sx){
      word *dst = (word*)bbuf + rc.x;
      for(int i=0; i<rc.sx; i++){
         const dword s = src[i], inv = (s>>5)&0x3f;
         dword c = s&RGB_MASK;
         if(inv){
            if(s==(32<<5))
               continue;      //transparent
            const dword d = dst[i];
            c += (((d | (d<<16)) & RGB_MASK) * inv >> 5) & RGB_MASK;
         }
         dst[i] = word(c | (c>>16));
      }
   }
}

//----------------------------

class C_skin_cache: public C_unknown{
   enum{
      MAX_PIECES = 24,
      MAX_PIECE_PIXELS = 0x8000,
      MAX_PIXELS = 0x20000,
   };
   C_vector<C_smart_ptr<C_skin_piece> > pieces;
   dword num_pixels, use_count;
public:
   CAknsBasicBackgroundControlContext *bgnd;
   C_skin_cache():
      num_pixels(0),
      use_count(0),
      bgnd(NULL)
   {}
   ~C_skin_cache(){
      delete bgnd;
   }
   const C_skin_piece *GetPiece(int sx, int sy, const TAknsItemID &id, dword border);
};

//----------------------------
// Returns NULL if the element can't be cached.
const C_skin_piece *C_skin_cache::GetPiece(int sx, int sy, const TAknsItemID &id, dword border){

   if(sx<=0 || sy<=0 || sx*sy>MAX_PIECE_PIXELS)
      return NULL;
   ++use_count;
   for(int i=pieces.size(); i--; ){
      C_skin_piece &p = *pieces[i];
      if(p.sx==sx && p.sy==sy && p.border==border && p.id==id){
         p.last_use = use_count;
         return &p;
      }
   }
   C_smart_ptr<C_skin_piece> p = new(true) C_skin_piece;
   p->Release();
   p->id = id;
   p->sx = sx;
   p->sy = sy;
   p->border = border;
   p->last_use = use_count;
   if(!p->Render())
      return NULL;
   num_pixels += sx*sy;
   while(pieces.size() && (pieces.size()>=MAX_PIECES || num_pixels>MAX_PIXELS)){
      int oldest = 0;
      for(int i=pieces.size(); --i>0; ){
         if(pieces[i]->last_use < pieces[oldest]->last_use)
            oldest = i;
      }
      num_pixels -= pieces[oldest]->sx*pieces[oldest]->sy;
      pieces.erase(pieces.begin()+oldest);
   }
   pieces.push_back(p);
   return pieces.back();
}

//----------------------------

static C_skin_cache &GetSkinCache(C_smart_ptr<C_unknown> &skin_imp){

   if(!skin_imp){
      C_skin_cache *sc = new(true) C_skin_cache;
      skin_imp = sc;
      sc->Release();
   }
   return *(C_skin_cache*)(C_unknown*)skin_imp;
}

//----------------------------

void C_application_skinned::InitAfterScreenResize(){
   skin_imp = NULL;
   super::InitAfterScreenResize();
}

//----------------------------

void C_application_skinned::ScreenReinit(bool resized){
                              //called also when the theme changes
   skin_imp = NULL;
   super::ScreenReinit(resized);
}

//----------------------------

void C_application_skinned::SetClipRect(const S_rect &rc){

   super::SetClipRect(rc);
   if(use_skins && !system_font.use){
      S_rect rc1 = rc;
      rc1.sx += rc1.x;
      rc1.sy += rc1.y;
      const TRect &rrc((TRect&)rc1);
      CFbsBitGc &gc = igraph->GetBitmapGc();
      gc.SetClippingRect(rrc);
      //gc.SetClippingRegion(RRegion(rrc));
   }
}

//----------------------------

void C_application_skinned::ClearToBackground(const S_rect &rc){

   if(use_skins){
      TRect rect(rc.x, rc.y, rc.sx, rc.sy);
      rect.iBr += rect.iTl;
      C_skin_cache &sc = GetSkinCache(skin_imp);
      if(!sc.bgnd){
         TPoint scrn_pt = igraph->GetCoeControl()->Position();
         sc.bgnd = CAknsBasicBackgroundControlContext::NewL(KAknsIIDQsnBgScreen, TRect(-scrn_pt.iX, -scrn_pt.iY, ScrnSX(), ScrnSY()), false);
      }
      AknsDrawUtils::DrawBackground(AknsUtils::SkinInstance(), sc.bgnd,
         NULL,
         igraph->GetBitmapGc(),
         rect.iTl,
         rect,
         KAknsDrawParamDefault);

      AddDirtyRect(rc);
   }else
      super::ClearToBackground(rc);
}

//----------------------------

static bool SymbianS60DrawSkin(CFbsBitGc &gc, const S_rect &rc, const TAknsItemID &id, dword border = 0, bool clear_bgnd = true){

   TRect rect(rc.x, rc.y, rc.x+rc.sx, rc.y+rc.sy),
      rc_in = rect;
   rc_in.Shrink(border, border);
   return AknsDrawUtils::DrawFrame(AknsUtils::SkinInstance(), gc, rect, rc_in, id, KAknsIIDDefault, clear_bgnd ? KAknsDrawParamRGBOnly : KAknsDrawParamDefault);
}

//----------------------------
// Draw element over current contents of back buffer, and keep it for next drawing in the same size.
static void DrawCachedSkin(C_application_base &app, C_smart_ptr<C_unknown> &skin_imp, const S_rect &rc, const TAknsItemID &id, dword border = 0){

   if(app.GetPixelFormat().bits_per_pixel==16){
      const C_skin_piece *p = GetSkinCache(skin_imp).GetPiece(rc.sx, rc.sy, id, border);
      if(p){
         p->Draw(app, rc.x, rc.y);
         return;
      }
   }
   SymbianS60DrawSkin(app.GetIGraph()->GetBitmapGc(), rc, id, border, false);
}

//----------------------------

void C_application_skinned::DrawScrollbar(const C_scrollbar &sb, dword bgnd){

   if(!sb.visible)
      return;
   if(use_skins){
      S_rect rc = sb.rc;
      rc.Expand(1);
      if(bgnd){
         switch(bgnd){
         case SCROLLBAR_DRAW_BACKGROUND:
            ClearToBackground(rc);
            break;
         default:
            FillRect(rc, bgnd);
         }
      }

      /*
      static const TAknsItemID KAknsIIDQsnCpScrollBgBottomPressed = { EAknsMajorGeneric, 0x20f5 },
         KAknsIIDQsnCpScrollBgMiddlePressed = { EAknsMajorGeneric, 0x20f6 },
         KAknsIIDQsnCpScrollBgTopPressed = { EAknsMajorGeneric, 0x20f7 },
         KAknsIIDQsnCpScrollHandleBottomPressed = { EAknsMajorGeneric, 0x20f8 },
         KAknsIIDQsnCpScrollHandleMiddlePressed = { EAknsMajorGeneric, 0x20f9 },
         KAknsIIDQsnCpScrollHandleTopPressed = { EAknsMajorGeneric, 0x20fa },
         KAknsIIDQsnCpScrollHorizontalBgBottomPressed = { EAknsMajorGeneric, 0x20fb },
         KAknsIIDQsnCpScrollHorizontalBgMiddlePressed = { EAknsMajorGeneric, 0x20fc },
         KAknsIIDQsnCpScrollHorizontalBgTopPressed = { EAknsMajorGeneric, 0x20fd },
         KAknsIIDQsnCpScrollHorizontalHandleBottomPressed = { EAknsMajorGeneric, 0x20fe },
         KAknsIIDQsnCpScrollHorizontalHandleMiddlePressed = { EAknsMajorGeneric, 0x20ff },
         KAknsIIDQsnCpScrollHorizontalHandleTopPressed = { EAknsMajorGeneric, 0x2100 };
         */

      bool vertical = (sb.rc.sy > sb.rc.sx);
      //bool pressed = (sb.mouse_drag_pos!=-1);
      if(vertical){
         AddDirtyRect(rc);
         {
                              //draw frame
            rc.Expand(1);
            S_rect rc_top(rc.x, rc.y, rc.sx, Min(rc.sx, rc.sy/2));
            S_rect rc_bot(rc.x, rc.Bottom()-rc_top.sy, rc.sx, rc_top.sy);
            S_rect rc_mid(rc.x, rc_top.Bottom(), rc.sx, rc_bot.y-rc_top.Bottom());
            DrawCachedSkin(*this, skin_imp, rc_top, KAknsIIDQsnCpScrollBgTop);
            DrawCachedSkin(*this, skin_imp, rc_bot, KAknsIIDQsnCpScrollBgBottom);
            DrawCachedSkin(*this, skin_imp, rc_mid, KAknsIIDQsnCpScrollBgMiddle);
            rc.Compact(1);
         }
         {
            sb.MakeThumbRect(*this, rc);
            if(sb.mouse_drag_pos!=-1){
               rc.Compact();
               //rc.x++;
               //rc.sx -= 2;
            }
            S_rect rc_top(rc.x, rc.y, rc.sx, Min(rc.sx, rc.sy));
            S_rect rc_bot(rc.x, rc.Bottom()-rc_top.sy, rc.sx, rc_top.sy);
            S_rect rc_mid(rc.x, rc_top.Bottom(), rc.sx, rc_bot.y-rc_top.Bottom());
            DrawCachedSkin(*this, skin_imp, rc_top, KAknsIIDQsnCpScrollHandleTop);
            DrawCachedSkin(*this, skin_imp, rc_bot, KAknsIIDQsnCpScrollHandleBottom);
            DrawCachedSkin(*this, skin_imp, rc_mid, KAknsIIDQsnCpScrollHandleMiddle);
         }
      }else{
         /*
         if(HasMouse()){
            static const TAknsItemID KAknsIIDQsnCpScrollHorizontalBgBottom = { EAknsMajorGeneric, 0x177a },
               KAknsIIDQsnCpScrollHorizontalBgMiddle = { EAknsMajorGeneric, 0x177b },
               KAknsIIDQsnCpScrollHorizontalBgTop = { EAknsMajorGeneric, 0x177c },
               KAknsIIDQsnCpScrollHorizontalHandleBottom = { EAknsMajorGeneric, 0x177d },
               KAknsIIDQsnCpScrollHorizontalHandleMiddle = { EAknsMajorGeneric, 0x177e },
               KAknsIIDQsnCpScrollHorizontalHandleTop = { EAknsMajorGeneric, 0x177f };

                              //Symbian 9.4
            {
                                 //draw frame
               rc.Expand(1);
               S_rect rc_left(rc.x, rc.y, Min(rc.sy, rc.sx/2), rc.sy);
               S_rect rc_right(rc.Right()-rc_left.sx, rc.y, rc_left.sx, rc.sy);
               S_rect rc_mid(rc_left.Right(), rc.y, rc_right.x-rc_left.Right(), rc.sy);
               SymbianS60DrawSkin(gc, rc_left, KAknsIIDQsnCpScrollHorizontalBgTop, 0, false);
               SymbianS60DrawSkin(gc, rc_right, KAknsIIDQsnCpScrollHorizontalBgBottom, 0, false);
               SymbianS60DrawSkin(gc, rc_mid, KAknsIIDQsnCpScrollHorizontalBgMiddle, 0, false);
               rc.Compact(1);
            }
            {
               sb.MakeThumbRect(*this, rc);
               S_rect rc_left(rc.x, rc.y, Min(rc.sx, rc.sy), rc.sy);
               S_rect rc_right(rc.Right()-rc_left.sx, rc.y, rc_left.sx, rc.sy);
               S_rect rc_mid(rc_left.Right(), rc.y, rc_right.x-rc_left.Right(), rc.sy);
               SymbianS60DrawSkin(gc, rc_left, KAknsIIDQsnCpScrollHorizontalHandleTop, 0, false);
               SymbianS60DrawSkin(gc, rc_right, KAknsIIDQsnCpScrollHorizontalHandleBottom, 0, false);
               SymbianS60DrawSkin(gc, rc_mid, KAknsIIDQsnCpScrollHorizontalHandleMiddle, 0, false);
            }
            AddDirtyRect(rc);
         }else
         */
            super::DrawScrollbar(sb, bgnd);
      }
   }else
      super::DrawScrollbar(sb, bgnd);
}

//----------------------------

void C_application_skinned::DrawProgress(const C_progress_indicator &pi, dword color, bool border, dword col_bgnd){

   if(use_skins && !color){
      S_rect rc = pi.rc;
      CFbsBitGc &gc = igraph->GetBitmapGc();
      rc.Expand(1);
      AddDirtyRect(rc);
      if(border){

         S_rect rc_left(rc.x, rc.y, Min(rc.sy, rc.sx/2), rc.sy);
         S_rect rc_right(rc.Right()-rc_left.sx, rc.y, rc_left.sx, rc.sy);
         S_rect rc_mid(rc_left.Right(), rc.y, rc_right.x-rc_left.Right(), rc.sy);
         SymbianS60DrawSkin(gc, rc_left, KAknsIIDQgnGrafBarFrameSideL, 0, false);
         SymbianS60DrawSkin(gc, rc_right, KAknsIIDQgnGrafBarFrameSideR, 0, false);
         if(!SymbianS60DrawSkin(gc, rc_mid, KAknsIIDQgnGrafBarFrameCenter, 0, false)){
                              //Belle themes don't have it
            super::DrawProgress(pi, color, border, col_bgnd);
            return;
         }
         rc.Compact(1);
      }
      int sx = 0;
      dword t = pi.total;
      if(t){
         dword p = pi.pos;
                                 //don't make math overflow
         while(t>=0x800000)
            t >>= 1, p >>= 1;
         sx = Min((dword)rc.sx, (dword)rc.sx * Max(p, 0ul) / t);
      }
      if(sx){
         rc.sx = sx;
         SymbianS60DrawSkin(gc, rc, KAknsIIDQgnGrafBarProgress, 0, false);
      }
   }else
      super::DrawProgress(pi, color, border, col_bgnd);
}

//----------------------------

void C_application_skinned::DrawMenuBackground(const C_menu *menu, bool also_frame, bool dimmed){

   if(use_skins// && !menu->touch_mode
      ){
      const int border = 2;
      S_rect rc = menu->GetRect();
      rc.Expand(1);
      SymbianS60DrawSkin(igraph->GetBitmapGc(), rc, !menu->GetParentMenu() ? KAknsIIDQsnFrPopup : KAknsIIDQsnFrPopupSub, border, false);
      AddDirtyRect(rc);
      if(also_frame)
         DrawShadow(menu->GetRect(), true);
      if(dimmed)
         FillRect(rc, 0x80404040);
   }else
      super::DrawMenuBackground(menu, also_frame, dimmed);
}

//----------------------------

bool C_application_skinned::IsEditedTextFrameTransparent() const{
   return true;
}

//----------------------------

void C_application_skinned::DrawEditedTextFrame(const S_rect &rc){

   if(use_skins){
      S_rect rc1 = rc;
      rc1.Expand(1);
      AddDirtyRect(rc1);
      DrawCachedSkin(*this, skin_imp, rc1, KAknsIIDQsnFrInput, 2);
   }else
      super::DrawEditedTextFrame(rc);
}

//----------------------------

void C_application_skinned::DrawSelection(const S_rect &rc, bool clear_to_bgnd){

   if(use_skins){
      if(clear_to_bgnd)
         ClearToBackground(rc);
      DrawCachedSkin(*this, skin_imp, rc, KAknsIIDQsnFrList, 4);
      AddDirtyRect(rc);
   }else
      super::DrawSelection(rc, clear_to_bgnd);
}

//----------------------------

void C_application_skinned::DrawSeparator(int l, int sx, int y){

   if(use_skins){
      //DrawHorizontalLine(l, y, sx, 0x40000000 & GetColor(COL_TEXT_POPUP));

      const S_rect &clip_rc = GetClipRect();
      if(y>=clip_rc.y && y<clip_rc.Bottom()){
         S_rect rc(l, y, sx, 1);
         AddDirtyRect(rc);
         DrawCachedSkin(*this, skin_imp, rc,
            //KAknsIIDQgnGrafLineSecondaryHorizontal,
            KAknsIIDQgnGrafLinePrimaryHorizontal);
                              //it seems to reset gc's clip rect, need to call this
         SetClipRect(clip_rc);
      }
   }else
      super::DrawSeparator(l, sx, y);
}

//----------------------------

void C_application_skinned::DrawThickSeparator(int l, int sx, int y){
   super::DrawThickSeparator(l, sx, y);
}

//----------------------------

void C_application_skinned::DrawPreviewWindow(const S_rect &rc){

   if(use_skins){
      S_rect rc1 = rc;
      rc1.Expand(2);
      AddDirtyRect(rc1);
      SymbianS60DrawSkin(igraph->GetBitmapGc(), rc1,
         //KAknsIIDQsnFrPopupPreview, 2);
         KAknsIIDQsnFrPopup, 0);
   }else
      super::DrawPreviewWindow(rc);
}

//----------------------------

void C_application_skinned::DrawDialogBase(const S_rect &rc, bool draw_top_bar, const S_rect *rc_clip){

   if(use_skins){
      CFbsBitGc &gc = igraph->GetBitmapGc();
      S_rect save_clip_rc = GetClipRect();
      if(rc_clip){
         S_rect crc;
         crc.SetIntersection(save_clip_rc, *rc_clip);
         if(crc.IsEmpty())
            return;
         SetClipRect(crc);
      }else
         DrawShadow(rc, true);

      const int border = 1;
      S_rect rc1 = rc;
      rc1.Expand(1);
      AddDirtyRect(rc1);
      SymbianS60DrawSkin(gc, rc1, KAknsIIDQsnFrPopup, border);

      if(draw_top_bar){
         S_rect rc_top(rc.x, rc.y, rc.sx, GetDialogTitleHeight()-1);
                              //can't use KAknsIIDQsnFrPopupHeading, because it's uncommon and some themes make it colored that it is unreadable
         //SymbianS60DrawSkin(igraph->GetBitmapGc(), rc_top, KAknsIIDQsnFrPopupHeading, 2);
                              //just make color gradient
         FillRect(rc_top, 0x40000000 & GetColor(COL_TEXT_POPUP));

         int y = rc_top.Bottom()-1;
         DrawHorizontalLine(rc.x, y, rc.sx, MulAlpha(GetColor(COL_TEXT_POPUP), 0x4000));
      }
      if(rc_clip)
         SetClipRect(save_clip_rc);
   }else
      super::DrawDialogBase(rc, draw_top_bar, rc_clip);
}

//----------------------------

void C_application_skinned::DrawButton(const C_button &but, bool enabled){

   if(use_skins){
      S_rect rc1 = but.GetRect();
      rc1.Expand(1);
      AddDirtyRect(rc1);

      static const TAknsItemID KAknsIIDQsnFrFunctionButtonNormal = { EAknsMajorSkin, 0x2658 },
         KAknsIIDQsnFrFunctionButtonInactive = { EAknsMajorSkin, 0x264e },
         KAknsIIDQsnFrFunctionButtonPressed = { EAknsMajorSkin, 0x2662 };

      DrawCachedSkin(*this, skin_imp, rc1,
         !enabled ? KAknsIIDQsnFrFunctionButtonInactive : but.down ? KAknsIIDQsnFrFunctionButtonPressed : KAknsIIDQsnFrFunctionButtonNormal, rc1.sy/4);
   }else
      super::DrawButton(but, enabled);
}

//----------------------------

bool C_application_skinned::DrawSoftButtonRectangle(const C_button &but){

   if(!HasMouse())
      return false;
   if(use_skins){
      S_rect rc1 = but.GetRect();
      rc1.Expand(1);
      AddDirtyRect(rc1);

      static const TAknsItemID KAknsIIDQgnFrSctrlSkButton = { EAknsMajorSkin, 0x2400 },
         KAknsIIDQgnFrSctrlSkButtonPressed = { EAknsMajorSkin, 0x2676 };

      DrawCachedSkin(*this, skin_imp, rc1,
         but.down ? KAknsIIDQgnFrSctrlSkButtonPressed : KAknsIIDQgnFrSctrlSkButton, rc1.sy/4);

      return true;
   }else
      return super::DrawSoftButtonRectangle(but);
}

//----------------------------

void C_application_skinned::ClearWorkArea(const S_rect &rc){

   if(use_skins){
      ClearToBackground(rc);
   }else
      super::ClearWorkArea(rc);
}

//----------------------------

void C_application_skinned::DrawMenuSelection(const C_menu *menu, const S_rect &rc){
   DrawSelection(rc);
}

//----------------------------

dword C_application_skinned::GetScrollbarWidth() const{
   return super::GetScrollbarWidth();
}

//----------------------------

dword C_application_skinned::GetProgressbarHeight() const{
   return super::GetProgressbarHeight();
}

#endif//S60

//----------------------------

dword C_application_skinned::GetColor(E_COLOR col) const{

   switch(col){
   case COL_TEXT:
   case COL_TEXT_HIGHLIGHTED:
   case COL_TEXT_SELECTED:
   case COL_TEXT_SELECTED_BGND:
   case COL_TEXT_INPUT:
   case COL_EDITING_STATE:
   case COL_TEXT_SOFTKEY:
   case COL_TEXT_TITLE:
   case COL_TEXT_POPUP:
   case COL_TEXT_MENU:
   case COL_TEXT_MENU_SECONDARY:
      if(use_skins){
#ifdef S60
         TRgb rgb;
         dword ci;
#ifdef __SYMBIAN_3RD__
         TAknsItemID id = KAknsIIDQsnTextColors;
         switch(col){
         default: assert(0);
         case COL_TEXT: ci = EAknsCIQsnTextColorsCG6; break;
         case COL_TEXT_HIGHLIGHTED: ci = EAknsCIQsnTextColorsCG10; break;
         case COL_TEXT_SELECTED: ci = EAknsCIQsnTextColorsCG24; break;
         case COL_TEXT_SELECTED_BGND: id = KAknsIIDQsnHighlightColors; ci = EAknsCIQsnHighlightColorsCG2; break;
         case COL_TEXT_INPUT: ci = EAknsCIQsnTextColorsCG27; break;
         case COL_EDITING_STATE:
            //id = KAknsIIDQsnIconColors; ci = EAknsCIQsnIconColorsCG4;
                              //return color of softkeys, as normal editing state is typically at top, while we draw it at bottom
            ci = EAknsCIQsnTextColorsCG13;
            break;
         case COL_TEXT_SOFTKEY: ci = EAknsCIQsnTextColorsCG13; break;
         case COL_TEXT_TITLE: ci = EAknsCIQsnTextColorsCG1; break;
         case COL_TEXT_MENU:
         case COL_TEXT_POPUP:
            ci = EAknsCIQsnTextColorsCG19;
            break;
         case COL_TEXT_MENU_SECONDARY: ci = EAknsCIQsnTextColorsCG20; break;
         }
#else
         TAknsItemID id = KAknsIIDQsnComponentColors;
         switch(col){
         default: //assert(0);
            return super::GetColor(col);
         case COL_TEXT_INPUT:
         case COL_TEXT: ci = EAknsCIQsnComponentColorsCG5; break;
         case COL_TEXT_HIGHLIGHTED:
         case COL_TEXT_TITLE: ci = EAknsCIQsnComponentColorsCG6a; break;
         case COL_EDITING_STATE:
         case COL_TEXT_SOFTKEY: ci = EAknsCIQsnComponentColorsCG2; break;
         case COL_TEXT_MENU:
         case COL_TEXT_MENU_SECONDARY:
         case COL_TEXT_POPUP: ci = EAknsCIQsnComponentColorsCG3; break;
         }
#endif
         AknsUtils::GetCachedColor(AknsUtils::SkinInstance(), rgb, id, ci);
         return 0xff000000 | rgb.Color16M();
#endif
      }//else
         //return color_themes[config.color_theme].text_color;
      break;
   }
   return super::GetColor(col);
}

//----------------------------

void C_application_skinned::ClearTitleBar(int b){ super::ClearTitleBar(b); }
void C_application_skinned::ClearSoftButtonsArea(int t){ super::ClearSoftButtonsArea(t); }
void C_application_skinned::GetDialogRectPadding(int &l, int &t, int &r, int &b) const{ super::GetDialogRectPadding(l, t, r, b); }
void C_application_skinned::DrawCheckbox(int x, int y, int size, bool enabled, bool frame, byte alpha){ super::DrawCheckbox(x, y, size, enabled, frame, alpha); }

//----------------------------

#else
#include "..\Common\SkinsOwn.cpp"
#endif   //__SYMBIAN_3RD__
