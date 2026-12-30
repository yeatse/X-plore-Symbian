#ifndef __VIDEO_PLAYER2_H
#define __VIDEO_PLAYER2_H

#include <VideoPlayer.h>

//----------------------------
                              //from mmferrors.h, which is not in the SDK
const TInt KErrMMPartialPlayback = -12017;

//----------------------------
// Video player that renders to a graphics surface (Symbian^3 and later).
// The public SDK has this class in mediaclientvideo.lib, but not in its headers.
class CVideoPlayerUtility2: public CVideoPlayerUtility{
public:
   ~CVideoPlayerUtility2();
   IMPORT_C static CVideoPlayerUtility2 *NewL(MVideoPlayerUtilityObserver &aObserver, TInt aPriority, TInt aPref);
                              //all rectangles are relative to the window; valid only after the file is opened
   IMPORT_C void AddDisplayWindowL(RWsSession &aWs, CWsScreenDevice &aScreenDevice, RWindow &aWindow, const TRect &aVideoExtent, const TRect &aWindowClipRect);
   IMPORT_C void SetVideoExtentL(const RWindow &aWindow, const TRect &aVideoExtent);
   IMPORT_C void SetWindowClipRectL(const RWindow &aWindow, const TRect &aWindowClipRect);
};

//----------------------------
#endif
