#pragma once
#include <QMargins>
#include <QSize>
#include <QString>
#include <QWindow>
#ifdef FRAMELESS_NATIVE_HAS_X11_SHAPE
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
Display *sharedXDisplay();
bool canUseX11Shape();
qreal normalizedDpr(qreal);
int nativeCornerRadiusPx(int, qreal);
int nativePx(int, qreal);
QSize nativeSizePx(const QSize &, qreal);
QSize x11WindowSizePx(Display *, Window);
bool dprTraceEnabled();
XRectangle makeRect(short, short, unsigned short, unsigned short);
void setGtkFrameExtentsForWindow(QWindow *, const QMargins &, qreal);
void setX11NormalWindowTypeForDesktop(QWindow *);
bool sendNetWmMoveResize(QWindow *);
#endif
