#ifndef XPL_WAIT_WINDOW_H
#define XPL_WAIT_WINDOW_H

// A window over the application for work that blocks its main thread. It has its own window server
// session, so it can read keys and touches while the application's events wait.
#ifdef __cplusplus
extern "C" {
#endif

// Every piece of work has a begin and an end. They may be nested, the outermost end closes the window.
void XplWaitBegin(void);
// Returns whether the user cancelled.
int XplWaitEnd(void);
// Call often during the work. Opens the window after a second. Returns non-zero once the user cancelled.
int XplWait(int waited_ms);
// The same for work that shows its progress. The window has only "cancel" until something calls XplWait
// after waiting for a second.
int XplWaitProgress(int waited_ms);
// Whether the window took the focus from the application since the last call.
int XplWaitTookFocus(void);

#ifdef __cplusplus
}
// Set by the application, returns the text for "please wait" or for "cancel".
extern const wchar_t *(*wait_window_text)(bool cancel);
#endif

#endif
