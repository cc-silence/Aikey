#pragma once
#include <QPixmap>
#include <QColor>
#include <memory>
#include <functional>
class QPainter;
class QObject;
namespace RasterIcons {
// Immutable qrc artwork; only live consumers own pixels, not this weak index.
std::shared_ptr<const QImage> sharedImage(const QString &path,QSize physicalSize={},qreal dpr=1.);
qint64 sharedImageBytes();
qint64 memoryBytes();
QPixmap pixmap(const QString &name,bool dark,int logicalSize,qreal dpr,QObject *transientOwner=nullptr);
QPixmap symbol(const QString &name,bool dark,int pixels,const QColor &color,QObject *transientOwner=nullptr,bool fitMenuInk=false);
bool paintFileArtwork(QPainter &,const QRectF &,int kind,bool dark,const std::function<void(QPainter &,const QRectF &)> &,
                      QObject *transientOwner=nullptr);
}
