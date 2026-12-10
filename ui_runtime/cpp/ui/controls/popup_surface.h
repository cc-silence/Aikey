#pragma once
#include <QtGlobal>
class QWidget;
class QPainter;
class QRectF;
class QPoint;
class QEvent;
namespace PopupSurface {
// Prepare before native handle creation; Windows alpha requires frameless.
enum class Input { Interactive,Passive };
void prepare(QWidget *,Input input=Input::Interactive);
// Ancestor clipping, without subtracting opaque children from their host.
bool hasVisibleGeometry(const QWidget *);
void focusEditor(QWidget *);
void setEditorComposition(QWidget *,bool composing);
bool consumeCompositionKey(QWidget *,QEvent *);
void reconcileAnchorHover(QWidget *);
void reconcileContentHover(QWidget *,const QPoint &globalPosition);
void setNativePointerOwner(QWidget *,bool active);
void trackPointerOcclusion(QWidget *);
bool acceptsPointer(const QWidget *,const QPoint &globalPosition);
bool pointerOver(const QWidget *);
QPoint pointerPosition();
QPoint pointerPositionForEvent(QEvent *);
QPoint pointerPositionForWindowBoundary(QEvent *);
bool pointerOver(const QWidget *,const QPoint &globalPosition);
void trackHover(QWidget *);
void trackInputOutline(QWidget *);
qreal inputOutlineProgress(const QWidget *);
void paintShadow(QPainter &,const QRectF &,qreal radius,qreal strength);
}
