#include "icons.h"
#include "../../runtime/file_types.h"
#include "theme.h"
#include "raster_icons.h"
#include "symbol_definitions.h"
#include "pixel_paint.h"
#include <QPainterPath>
#include <QDir>
#include <QCache>
#include <QIconEngine>
namespace {void archiveArtwork(QPainter &,QPointF);}
namespace {
// Process-lifetime caches must not retain GUI resources past QApplication.
// QImage is detached from the platform/theme icon engines and is safe to
// destroy during static teardown; callers receive a short-lived QIcon.
auto &nativeMenuIconCache(){static QCache<QString,QImage> cache(2*1024*1024);return cache;}
// QPixmapIconEngine does not enlarge a small native bitmap to its requested
// slot. Paint the cropped artwork at the destination size on either menu host.
class MenuArtworkEngine final:public QIconEngine {
  QImage m_image;
public:
  explicit MenuArtworkEngine(const QImage &image):m_image(image){}
  QIconEngine *clone()const override{return new MenuArtworkEngine(m_image);}
  QPixmap pixmap(const QSize &size,QIcon::Mode mode,QIcon::State state)override{
    if(size.isEmpty())return {};
    QPixmap result(size);result.fill(Qt::transparent);
    QPainter painter(&result);paint(&painter,QRect(QPoint(),size),mode,state);return result;
  }
  void paint(QPainter *p,const QRect &rect,QIcon::Mode mode,QIcon::State)override{
    p->save();
    if(mode==QIcon::Disabled)p->setOpacity(p->opacity()*.45);
    const QSizeF size=QSizeF(m_image.size()).scaled(QSizeF(rect.size()),Qt::KeepAspectRatio);
    const QPointF topLeft=QRectF(rect).center()-QPointF(size.width()/2,size.height()/2);
    p->setRenderHint(QPainter::SmoothPixmapTransform);
    p->drawImage(QRectF(topLeft,size),m_image);
    p->restore();
  }
};
class GlyphIconEngine final:public QIconEngine {
  QString m_name;
  bool m_menuFit;
public:
  explicit GlyphIconEngine(QString name,bool menuFit=false):m_name(std::move(name)),m_menuFit(menuFit){}
  QIconEngine *clone()const override{return new GlyphIconEngine(m_name,m_menuFit);}
  QPixmap pixmap(const QSize &size,QIcon::Mode mode,QIcon::State state)override{
    if(size.isEmpty())return {};
    QPixmap result(size);result.fill(Qt::transparent);
    QPainter painter(&result);paint(&painter,QRect(QPoint(),size),mode,state);return result;
  }
  void paint(QPainter *p,const QRect &rect,QIcon::Mode mode,QIcon::State)override{
    if(m_name.endsWith("-artwork"))Icons::file(*p,rect,m_name=="folder-artwork",m_name=="archive-artwork"?"archive.7z":"file.txt");
    else {
      const qreal side=Theme::menuGlyphExtent(qMin(rect.width(),rect.height()));
      const auto center=QRectF(rect).center();
      const QRectF bounds=m_menuFit?QRectF(center-QPointF(side/2,side/2),QSizeF(side,side)):QRectF(rect);
      Icons::paint(*p,bounds,m_name,mode==QIcon::Disabled?Theme::disabledTextColor():Theme::text,nullptr,m_menuFit);
    }
  }
};
}
QIcon Icons::glyph(const QString &name){return name.isEmpty()?QIcon():QIcon(new GlyphIconEngine(name));}
qint64 Icons::nativeMenuIconCacheBytes(){return nativeMenuIconCache().totalCost();}

QIcon Icons::nativeMenuIcon(const QVariantMap &metadata){
  const auto encoded=metadata.value("icon").toString();
  if(encoded.isEmpty()){
    for(const auto &name:metadata.value("themeIcons").toStringList()){
      const auto icon=QIcon::fromTheme(name);if(icon.isNull())continue;
      const auto image=visibleArtwork(icon.pixmap(64,64).toImage());
      if(!image.isNull())return QIcon(new MenuArtworkEngine(image));
    }
    return {};
  }
  if(encoded.size()>90000)return {};
  auto &cache=nativeMenuIconCache();
  if(auto *found=cache.object(encoded))return QIcon(new MenuArtworkEngine(*found));
  const auto image=visibleArtwork(QImage::fromData(QByteArray::fromBase64(encoded.toLatin1()),"PNG"));
  if(image.isNull()||image.width()>256||image.height()>256)return {};
  cache.insert(encoded,new QImage(image),qMax(1,int(image.sizeInBytes()+encoded.size()*sizeof(QChar)+sizeof(QImage)+128)));
  return QIcon(new MenuArtworkEngine(image));
}
QIcon Icons::shellCommandIcon(const QVariantMap &metadata){
  if(metadata.value("applicationCommand").toBool()){
    const auto name=metadata.value("glyph").toString();
    return name.isEmpty()?QIcon():QIcon(new GlyphIconEngine(name,true));
  }
  if(metadata.value("openWith").toBool()&&!metadata.value("groupPath").toStringList().isEmpty())return glyph("more");
  return nativeMenuIcon(metadata);
}

QStringList Icons::names(){
  QStringList result;
  for(const auto &file:QDir(":/ui_runtime/resources/icons/ui/light").entryList({"*.png"},QDir::Files))
    result.append(file.chopped(4));
  result.append({"check","chevron","chevron-up","chevron-down","chevron-left","sort","menu","cut","rename","back","forward","up","refresh","account",
                 "folder-artwork","file-artwork","archive-artwork","archive","star-filled","paste","lock","unlock",
                 "server","import","export","terminal","play","stop","deployment","save",
                 // MatteBox 竖工具栏的工具图标（见 Icons::paint 里的同名分支）。
                 "brush","trimap","eraser","lasso","marquee","eyedropper","hand","zoom","heal","frames","point"});
  result.removeDuplicates();result.sort();
  const QStringList grouped{
    "folder","folder-artwork","file","file-artwork","archive-artwork",
    "home","back","forward","up","chevron-left","chevron-right","chevron","chevron-down","refresh",
    "copy","cut","paste","link","duplicate","share","download","save","trash","rename","plus","check","sort","more","details","archive",
    "account","people","devices","server","apps","help","about",
    "settings","menu","palette","sun","moon","eye","eye-off",
    "minimize","maximize","restore","pin","pin-filled","close","close-action"};
  QStringList ordered;
  for(const auto &name:grouped)if(result.removeOne(name))ordered.append(name);
  ordered.append(result);return ordered;
}

void Icons::paint(QPainter &p, const QRectF &rect, const QString &name,
                  const QColor &color,QObject *transientOwner,bool fitMenuInk) {
  p.save();
  p.translate(rect.center());
  const qreal canvasScale=qMin(rect.width(),rect.height())/20.;
  p.scale(canvasScale,canvasScale);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(color, 1.2));
  p.setBrush(Qt::NoBrush);
  const QPointF c;
  if(name=="save"){
    p.setPen(QPen(color,1.2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    QPainterPath outline;outline.moveTo(-7,-8);outline.lineTo(4,-8);outline.lineTo(7,-5);
    outline.lineTo(7,8);outline.lineTo(-7,8);outline.closeSubpath();p.drawPath(outline);
    p.drawRect(QRectF(-4,-8,7,5));p.drawRoundedRect(QRectF(-4,2,8,6),.5,.5);
  }else if(name=="play"||name=="stop"||name=="deployment"){
    p.setPen(QPen(color,1.2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if(name=="play"){
      QPainterPath shape;shape.moveTo(-4.5,-5.4);shape.quadTo(-4.5,-7,-3.1,-6.15);
      shape.lineTo(5.6,-.85);shape.quadTo(7,0,5.6,.85);shape.lineTo(-3.1,6.15);
      shape.quadTo(-4.5,7,-4.5,5.4);shape.closeSubpath();p.drawPath(shape);
    }
    else if(name=="stop")p.drawRoundedRect(QRectF(-6.5,-6.5,13,13),2.,2.);
    else{
      p.drawRoundedRect(QRectF(-7,2,14,6),1.2,1.2);p.drawEllipse(QPointF(-3.5,5),.65,.65);
      p.drawLine(QPointF(0,-8),QPointF(0,-1));p.drawLine(QPointF(-3,-4),QPointF(0,-1));p.drawLine(QPointF(0,-1),QPointF(3,-4));
    }
  }else if(name=="import"||name=="export"){
    p.setPen(QPen(color,1.2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    QPainterPath tray;tray.moveTo(-7,3);tray.lineTo(-7,7);tray.lineTo(7,7);tray.lineTo(7,3);p.drawPath(tray);
    p.drawLine(QPointF(0,-8),QPointF(0,2));
    const qreal tip=name=="import"?2.:-8.;
    const qreal base=name=="import"?-2.:-4.;
    p.drawLine(QPointF(-4,base),QPointF(0,tip));p.drawLine(QPointF(0,tip),QPointF(4,base));
  }else if(name=="terminal"){
    p.setPen(QPen(color,1.2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    p.drawRoundedRect(QRectF(-8,-6.5,16,13),1.5,1.5);
    p.drawLine(QPointF(-4.5,-2.5),QPointF(-1.5,0));p.drawLine(QPointF(-1.5,0),QPointF(-4.5,2.5));
    p.drawLine(QPointF(1.5,3),QPointF(5,3));
  }else if(name=="server"){
    p.drawRoundedRect(QRectF(-7,-8,14,7),1.2,1.2);
    p.drawRoundedRect(QRectF(-7,1,14,7),1.2,1.2);
    p.drawEllipse(QPointF(-3.5,-4.5),.65,.65);
    p.drawEllipse(QPointF(-3.5,4.5),.65,.65);
    p.drawLine(QPointF(0,-4.5),QPointF(4,-4.5));
    p.drawLine(QPointF(0,4.5),QPointF(4,4.5));
  } else if (name == "check") {
    PixelPaint::checkGlyph(p,QRectF(-10,-10,20,20),color,PixelPaint::CheckGlyphKind::Command);
  } else if (name == "chevron" || name == "chevron-up" || name == "chevron-down" || name == "chevron-right" || name == "chevron-left") {
    PixelPaint::chevron(p,QRectF(-10,-10,20,20),name=="chevron-up"?Qt::UpArrow:name=="chevron-left"?Qt::LeftArrow:name=="chevron-right"?Qt::RightArrow:Qt::DownArrow,color);
  } else if(name=="lock"||name=="unlock"){
    p.translate(0,-1);
    p.drawRoundedRect(QRectF(-6,-1,12,9),1.5,1.5);
    QPainterPath shackle;shackle.moveTo(-4,-1);shackle.lineTo(-4,-3);
    if(name=="lock"){shackle.cubicTo(-4,-7,4,-7,4,-3);shackle.lineTo(4,-1);}
    else {
      // Prefix of the original cubic at 82% of the full shackle length.
      // Keep the same opening on the Qt 6.8 and Qt 6.11 runtimes.
      constexpr qreal t=.763,tt=t*t;
      shackle.lineTo(-4,-4);shackle.cubicTo(-4,-4-4*t,-4+8*tt,-4-8*t+4*tt,-4+8*tt*(3-2*t),-4-12*t*(1-t));
    }
    p.drawPath(shackle);p.drawLine(QPointF(0,2),QPointF(0,5));
  } else if(name=="archive"){
    p.drawRoundedRect(QRectF(-7,-6,14,14),1,1);
    p.drawLine(QPointF(-7,-2),QPointF(7,-2));
    p.drawLine(QPointF(-2,-6),QPointF(-2,4));
    for(int y=-5;y<=1;y+=3)p.drawLine(QPointF(-2,y),QPointF(1,y));
    p.drawRoundedRect(QRectF(-3,3,3,3),.5,.5);
  } else if(name=="star-filled"){
    const QPolygonF points{QPointF(0,-9),QPointF(2.6,-3),QPointF(9,-2.2),QPointF(4.2,2),QPointF(5.5,8.5),QPointF(0,5.1),QPointF(-5.5,8.5),QPointF(-4.2,2),QPointF(-9,-2.2),QPointF(-2.6,-3)};
    p.translate(0,-.8);p.setPen(QPen(color.darker(125),.6));p.setBrush(color);p.drawPolygon(points);
  } else if (name == "sort") {
    QPainterPath path;path.moveTo(-7,-6);path.lineTo(6,-6);path.moveTo(-7,0);path.lineTo(2,0);path.moveTo(-7,6);path.lineTo(-2,6);p.drawPath(path);
  } else if (name == "menu") {
    for(int y:{-5,0,5})p.drawLine(QPointF(-7,y),QPointF(7,y));
  } else if (name == "rename") {
    QPainterPath path;path.moveTo(-7,7);path.lineTo(-5,1);path.lineTo(3,-7);path.lineTo(7,-3);path.lineTo(-1,5);path.closeSubpath();
    path.moveTo(1,-5);path.lineTo(5,-1);p.drawPath(path);
  } else if (name == "paste") {
    QPainterPath board;
    board.moveTo(-3,-6);
    board.lineTo(-6,-6);
    board.lineTo(-6,8);
    board.lineTo(6,8);
    board.lineTo(6,-6);
    board.lineTo(3,-6);
    p.drawPath(board);
    p.drawRoundedRect(QRectF(-3,-8,6,4),1,1);
    p.drawLine(QPointF(-3,0),QPointF(3,0));
    p.drawLine(QPointF(-3,4),QPointF(3,4));
  } else if (name == "cut") {
    p.drawEllipse(QRectF(-7,3,5,5)); p.drawEllipse(QRectF(2,3,5,5));
    QPainterPath path; path.moveTo(-4.5,3); path.lineTo(5,-7); path.moveTo(4.5,3); path.lineTo(-5,-7); p.drawPath(path);
  } else if (name == "back" || name == "forward" || name == "up") {
    if (name == "forward") p.rotate(180);
    if (name == "up") p.rotate(90);
    QPainterPath path; path.moveTo(6,0); path.lineTo(-6,0); path.moveTo(-1,-5); path.lineTo(-6,0); path.lineTo(-1,5); p.drawPath(path);
  } else if (name == "refresh") {
    QPainterPath path; path.moveTo(6,-2); path.cubicTo(3,-9,-7,-6,-6,2); path.cubicTo(-5,7,3,8,6,3);
    path.moveTo(6,-7); path.lineTo(6,-2); path.lineTo(1,-2); p.drawPath(path);
  } else if (name == "account") {
    const qreal unit=20./32.;
    p.translate(c);p.scale(unit,unit);
    p.drawEllipse(QRectF(-15,-15,30,30));
    p.drawEllipse(QRectF(-6,-10,12,12));
    QPainterPath path;
    path.moveTo(-11,12);
    path.cubicTo(-11,-2,11,-2,11,12);
    p.drawPath(path);
  } else if (name == "brush" || name == "trimap" || name == "eraser" ||
             name == "lasso" || name == "marquee" || name == "eyedropper" ||
             name == "hand" || name == "zoom" || name == "heal" ||
             name == "frames" || name == "point") {
    // MatteBox 竖工具栏的 10 个工具图标（模板自己的矢量图标系统，
    // 和 save/play/import 那些分支同一个画法：20x20 画布、1.2 细线，
    // 不用手画 PNG、不挪用别的图标冒充）。
    p.setPen(QPen(color,1.2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if (name == "brush") {
      // 画笔：斜着的笔，笔毛粗、笔杆细，笔尖朝左下。
      p.setPen(QPen(color,3,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
      p.drawLine(QPointF(-7,7),QPointF(-1,1));
      p.setPen(QPen(color,1.2,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
      p.drawLine(QPointF(-1,1),QPointF(7,-7));
    } else if (name == "trimap") {
      // trimap 网格：3x3 格，左上那格涂满（一定前景），其余是线。
      for (const qreal v : {-8., -8./3., 8./3., 8.}) {
        p.drawLine(QPointF(v,-8),QPointF(v,8));
        p.drawLine(QPointF(-8,v),QPointF(8,v));
      }
      p.setBrush(color);
      p.setPen(Qt::NoPen);
      p.drawRect(QRectF(-8,-8,16./3.,16./3.));
    } else if (name == "eraser") {
      // 橡皮：斜着的长方形 + 中间一道线。
      QPolygonF body{QPointF(-6,4),QPointF(0,-6),QPointF(8,2),QPointF(2,8)};
      p.drawPolygon(body);
      p.drawLine(QPointF(-3,1),QPointF(5,-3));
    } else if (name == "lasso") {
      // 套索：一个圈 + 拖出来的绳尾 + 绳结。
      p.drawEllipse(QRectF(-8,-7,11,11));
      p.drawLine(QPointF(-2,4),QPointF(7,8));
      p.drawEllipse(QPointF(7,8),.9,.9);
    } else if (name == "marquee") {
      // 框选：虚线长方形。
      p.setPen(QPen(color,1.2,Qt::DashLine,Qt::RoundCap,Qt::RoundJoin));
      p.drawRect(QRectF(-7,-6,14,12));
    } else if (name == "eyedropper") {
      // 取色笔：斜着的滴管，右上是胶头圆，左下笔尖滴一滴。
      p.drawEllipse(QRectF(3,-8,5,5));
      p.drawLine(QPointF(3,-3),QPointF(-5,5));
      p.drawLine(QPointF(-5,5),QPointF(-7,7));
      p.drawEllipse(QPointF(-7,8),.9,.9);
    } else if (name == "hand") {
      // 手形：手掌 + 三根手指。
      p.drawRoundedRect(QRectF(-6,-1,12,9),2,2);
      p.drawLine(QPointF(-3.5,-1),QPointF(-3.5,-7));
      p.drawLine(QPointF(0,-1),QPointF(0,-8));
      p.drawLine(QPointF(3.5,-1),QPointF(3.5,-7));
    } else if (name == "zoom") {
      // 放大镜：圆 + 手柄。
      p.drawEllipse(QRectF(-8,-8,12,12));
      p.drawLine(QPointF(1,1),QPointF(8,8));
    } else if (name == "heal") {
      // 细节修复：圆圈 + 里面的十字（修补）。
      p.drawEllipse(QRectF(-7,-7,14,14));
      p.drawLine(QPointF(-3,0),QPointF(3,0));
      p.drawLine(QPointF(0,-3),QPointF(0,3));
    } else if (name == "frames") {
      // 图片序列：前后错开的两帧。
      p.drawRoundedRect(QRectF(-8,-6,11,11),1,1);
      p.drawRoundedRect(QRectF(-3,-1,11,11),1,1);
    } else if (name == "point") {
      // 点选：准星——圆圈 + 上下左右四根短刻度，中间一点。
      p.drawEllipse(QRectF(-6,-6,12,12));
      p.drawLine(QPointF(0,-9),QPointF(0,-6));
      p.drawLine(QPointF(0,6),QPointF(0,9));
      p.drawLine(QPointF(-9,0),QPointF(-6,0));
      p.drawLine(QPointF(6,0),QPointF(9,0));
      p.drawEllipse(QPointF(0,0),.9,.9);
    }
  } else {
    if(name=="star")p.translate(0,-.8);
    QString id=(name=="restore"||name=="pin"||name=="pin-filled"||name=="settings")?name:QString("more");
    for(const auto &definition:Icons::symbols)if(name==QLatin1String(definition.id)){
      id=name;break;
    }
    const auto transform=p.deviceTransform();
    const qreal extent=qMax(QLineF(transform.map(QPointF()),transform.map(QPointF(20,0))).length(),
                           QLineF(transform.map(QPointF()),transform.map(QPointF(0,20))).length());
    const auto image=RasterIcons::symbol(id,Theme::dark,qCeil(extent),color,transientOwner,fitMenuInk);
    // Axis-aligned UI symbols are decoded at their final physical demand.
    // Snap the destination to that grid instead of filtering the raster again
    // through fractional widget/glyph transforms. Rotated artwork keeps Qt's
    // normal transformed path.
    if(transform.type()<=QTransform::TxScale&&!image.isNull()){
      bool invertible=false;const auto inverse=transform.inverted(&invertible);
      if(invertible){
        const auto center=transform.map(QPointF());
        const QRectF physical(qRound(center.x()-image.width()/2.),qRound(center.y()-image.height()/2.),image.width(),image.height());
        p.setRenderHint(QPainter::SmoothPixmapTransform,false);
        p.drawPixmap(inverse.mapRect(physical),image,QRectF(image.rect()));
      }
    }else{
      p.setRenderHint(QPainter::SmoothPixmapTransform);
      p.drawPixmap(QRectF(-10,-10,20,20),image,QRectF(image.rect()));
    }
  }
  p.restore();
}

bool Icons::archiveName(const QString &name){return FileTypes::archiveName(name);}

QImage Icons::visibleArtwork(const QImage &image){
  // 第 27 轮 Linux 首跑：实现挪到 frame_theme 的 RasterIcons::visibleArtwork
  //（分层：低层不能调高层），这里只转发，调用者不用改。
  return RasterIcons::visibleArtwork(image);
}
namespace {
void paintFileVector(QPainter &p,const QRectF &rect,bool folder,bool archive) {
  p.save(); p.setRenderHint(QPainter::Antialiasing); p.translate(rect.center());
  const qreal scale = qMin(rect.width(), rect.height()) / 38.; p.scale(scale, scale); p.translate(-18, -15);
  if(archive)archiveArtwork(p,{1,1});
  else if (folder) {
    p.setPen(Qt::NoPen); p.setBrush(Theme::dark ? QColor("#b77b18") : QColor("#d58a00"));
    p.drawRoundedRect(QRectF(0,0,15,13), 4,4);
    QLinearGradient fill(0,4,0,29); fill.setColorAt(0, QColor("#ffdc72")); fill.setColorAt(1, QColor("#efaf28"));
    p.setBrush(fill); p.setPen(QPen(Theme::dark ? QColor("#c8942f") : QColor("#c38b26"),.8));
    p.drawRoundedRect(QRectF(0,5,36,25),3,3);
  } else {
    QLinearGradient fill(0,0,25,32); fill.setColorAt(0, Theme::dark ? QColor("#d5e8f2") : QColor("#ffffff"));
    const QColor ink("#106ebe");
    fill.setColorAt(1, Theme::dark ? QColor("#91b7cc") : QColor("#d5e8f4"));
    p.setBrush(fill); p.setPen(QPen(ink,.8));
    QPainterPath shape; shape.moveTo(7,0); shape.lineTo(24,0); shape.lineTo(32,8); shape.lineTo(32,30);
    shape.quadTo(32,33,29,33); shape.lineTo(7,33); shape.quadTo(4,33,4,30); shape.lineTo(4,3); shape.quadTo(4,0,7,0); p.drawPath(shape);
    p.setBrush(ink); p.setPen(Qt::NoPen); QPainterPath fold; fold.moveTo(24,0); fold.lineTo(24,8); fold.lineTo(32,8); fold.closeSubpath(); p.drawPath(fold);
    p.setBrush(ink); p.drawRoundedRect(QRectF(10,15,16,2),1,1); p.drawRoundedRect(QRectF(10,21,12,2),1,1);
  }
  p.restore();
}
}
void Icons::file(QPainter &p,const QRectF &rect,bool folder,const QString &name,QObject *transientOwner){
  const bool archive=!folder&&archiveName(name);
  const auto draw=[folder,archive](QPainter &painter,const QRectF &bounds){
    paintFileVector(painter,bounds,folder,archive);
  };
  if(!RasterIcons::paintFileArtwork(p,rect,folder?1:archive?2:0,Theme::dark,draw,transientOwner))draw(p,rect);
}
void Icons::zip(QPainter &p, QPointF a) {
  p.save();
  p.translate(a);p.scale(Theme::scaleFactor(),Theme::scaleFactor());a=QPointF();
  archiveArtwork(p,a);p.restore();
}
namespace {
void archiveArtwork(QPainter &p,QPointF a){
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(Qt::NoPen);
  p.setBrush(QColor("#d58a00"));
  p.drawRoundedRect(QRectF(a.x(), a.y(), 14, 12), 4, 4);
  QLinearGradient gradient(a, a + QPointF(0, 27));
  gradient.setColorAt(0, QColor("#ffcf43"));
  gradient.setColorAt(1, QColor("#ffad13"));
  p.setBrush(gradient);
  p.setPen(QPen(QColor("#ca8500"), .8));
  p.drawRoundedRect(QRectF(a.x(), a.y() + 4, 34, 24), 3, 3);
  // Horizontal dark zipper and open pull, shared by every archive surface.
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen(QColor("#985900"),1.35,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
  QPainterPath pull;pull.setFillRule(Qt::OddEvenFill);
  pull.moveTo(a.x()+2.0,a.y()+14.8);
  pull.lineTo(a.x()+12.0,a.y()+13.5);
  pull.cubicTo(a+QPointF(21.1,12.2),a+QPointF(21.1,23.9),a+QPointF(12.0,22.6));
  pull.lineTo(a.x()+2.0,a.y()+21.3);
  pull.lineTo(a.x()+2.0,a.y()+19.0);pull.lineTo(a.x()+6.4,a.y()+19.0);
  pull.cubicTo(a+QPointF(8.2,19.0),a+QPointF(8.2,17.0),a+QPointF(6.4,17.0));
  pull.lineTo(a.x()+2.0,a.y()+17.0);pull.closeSubpath();
  pull.addEllipse(QRectF(a.x()+11.5,a.y()+15.0,5.8,6.1));
  p.setPen(Qt::NoPen);p.setBrush(QColor("#784000"));p.drawPath(pull);
  p.setBrush(Qt::NoBrush);
  p.setPen(QPen(QColor("#784000"),1.35,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
  p.drawLine(a+QPointF(1.2,18.0),a+QPointF(5.5,18.0));
  for(int j=0;j<6;++j){
    const qreal x=20.0+j*2.15;
    const qreal inset=j%2?1.3:0.;
    p.drawLine(a+QPointF(x,15.7+inset),a+QPointF(x,20.7-inset));
  }
}
}
