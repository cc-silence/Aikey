// 大画面实现（画布 + 查看器）。见 mattebox_compare_viewer.h。

#include "mattebox_compare_viewer.h"

#include "mattebox_tool_bar.h"
#include "../controls/action_button.h"
#include "../controls/app_menu.h"
#include "../controls/segmented_control.h"
#include "../theme/pixel_paint.h"
#include "../theme/theme.h"
#include <QAction>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QShowEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainterPath>
#include <QPoint>
#include <QSize>
#include <QPainter>
#include <QPixmap>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>

namespace PageShared {

// ---- CompareViewer 的画布（无信号，只画图 + 接鼠标，状态归 viewer 管）
class CompareViewer::Canvas final : public QWidget {
public:
    explicit Canvas(CompareViewer *owner) : QWidget(owner), m_owner(owner) {
        setMinimumSize(480, 270);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        // 画布也接拖放：视频拖到画面上就能导（不只拖到导入页才行），
        // 事件到这里，不经过外层 viewer。
        setAcceptDrops(true);
    }
    QPixmap source;
    QPixmap result;
    QString resultLabel = QStringLiteral("合成");
    QString emptyText = QStringLiteral("还没有素材：选中导入节点，在右边选素材文件，再点节点上的开始");
    int mode = CompareViewer::WipeCompare;
    double wipe = 0.5;
    bool clickable = false;
    bool wipeDragging = false;
    bool showLabels = true;   // A/B 角标：齿轮按钮可以隐藏
    int zoomPercent = 0;      // 0 = 适应；否则 25 / 50 / 100 / 200
    QList<QPoint> fgPoints;
    QList<QPoint> bgPoints;
    QSize imageSize;
    // 竖工具栏切出来的工具模式（viewer 的 m_toolMode 镜像到这里）。
    int toolMode = CompareViewer::ToolSelect;
    // 打点极性（viewer 的 m_pointForeground 镜像到这里）：true =
    // 左键前景点 / 右键背景点，false 反过来。
    bool pointForeground = true;
    int brushRadius = 24;  // 画笔半径，原图像素
    QPoint panOffset;      // 手形拖出来的平移（只在固定缩放时有效）
    // trimap 遮罩：和原图同尺寸的 ARGB32，透明 = 没画过，
    // 白 = 一定前景，黑 = 一定背景，灰 = 未知带。画笔/橡皮/trimap
    // 工具画进这里；页里按帧存盘（trimap_overlay_%04d.png）。
    QImage trimapOverlay;
    bool painting = false;       // 画笔正在拖
    QPoint lastPaintPoint;       // 上一笔位置（快速拖动插值用）
    bool panning = false;        // 手形正在拖
    QPoint panStart;             // 手形拖动的起点（画布坐标）
    bool lassoDrawing = false;   // 套索正在拖
    QPolygon lassoStroke;        // 套索当前轨迹（原图坐标）
    bool marqueeDrawing = false;  // 框选正在拖
    QPoint marqueeStart;          // 框选起点（原图坐标）
    QPoint marqueeCurrent;        // 框选当前点（原图坐标）

    // 当前缩放百分比：固定缩放就返回它；适应时按实际适应比例算
    // （没图时返回 0，缩放按钮显示“适应”）。
    // 注意：按画布上实际画的 source 图算，不是按原图尺寸算——
    // 页里传进来的是已缩放的预览图（如 960x540），按原图算就错了。
    int effectiveZoomPercent() const {
        if (zoomPercent > 0) {
            return zoomPercent;
        }
        if (source.isNull()) {
            return 0;
        }
        const QSize fitted = source.size().scaled(size(), Qt::KeepAspectRatio);
        return qMax(1, qRound(fitted.width() * 100.0 / qMax(1, source.width())));
    }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        // 画布底色跟主题走：深色保持现在的 (20,20,24)，浅色用模板背景色。
        painter.fillRect(rect(), Theme::dark ? QColor(20, 20, 24) : Theme::background);
        const QPixmap &a = source;
        const QPixmap &b = result;
        if (a.isNull() && b.isNull()) {
            painter.setPen(Theme::dark ? QColor(180, 180, 180)
                                       : Theme::secondaryTextColor());
            painter.drawText(rect().adjusted(24, 0, -24, 0),
                             Qt::AlignCenter | Qt::TextWordWrap,
                             emptyText);
            return;
        }
        if (mode == CompareViewer::Dual) {
            const int gap = 4;
            const QRect left(0, 0, width() / 2 - gap / 2, height());
            const QRect right(width() / 2 + gap / 2, 0,
                              width() - width() / 2 - gap / 2, height());
            if (!a.isNull()) {
                const QRect area = displayRectIn(left, a);
                // 固定缩放+平移时图会溢出左半格，裁住不盖右格。
                painter.save();
                painter.setClipRect(left);
                painter.drawPixmap(area, a.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                drawPoints(painter, area);
                drawTrimapOverlay(painter, area);
                drawStrokePreview(painter, area);
                painter.restore();
                if (showLabels) {
                    drawPill(painter, area, tr("1·A·原片"), true);
                }
            }
            if (!b.isNull()) {
                const QRect area = displayRectIn(right, b);
                painter.save();
                painter.setClipRect(right);
                drawChecker(painter, area);
                painter.drawPixmap(area, b.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                painter.restore();
                if (showLabels) {
                    drawPill(painter, area, tr("2·B·%1").arg(bLabelText()), false);
                }
            } else {
                // B 缺结果：只把右边那格填暗 + 底部小 pill，不盖 A。
                // 浅色主题下用模板 hover 色当空槽底，不再是黑块。
                painter.fillRect(right, Theme::dark ? QColor(16, 16, 18) : Theme::hover);
                if (showLabels) {
                    drawPill(painter, right, tr("还没有结果：先跑一遍"), true, true);
                }
            }
            return;
        }
        // 单窗口：有结果看 B，没结果看 A。
        // A/B对比 / 擦除：左边 A、右边 B，中间一条竖线。
        if (mode == CompareViewer::Single) {
            if (!b.isNull()) {
                const QRect area = displayRect(b);
                drawChecker(painter, area);
                painter.drawPixmap(area, b.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                // 单窗口不画 B 角标：整幅就是结果，再挂“B：图像”是
                // 对比模式残留的标签（审计实测）。角标只在双窗口/
                // A/B 对比/擦除里标左右两边。
            } else {
                const QRect area = displayRect(a);
                painter.drawPixmap(area, a.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                drawPoints(painter, area);
                drawTrimapOverlay(painter, area);
                drawStrokePreview(painter, area);
                if (showLabels) {
                    drawPill(painter, area, tr("A：原片"), true);
                    // “还没有结果”只放底部小 pill，绝不居中盖在画面上。
                    drawPill(painter, area, tr("还没有结果：先跑一遍"), true, true);
                }
            }
            return;
        }
        if (a.isNull()) {
            // 只有 B 没 A（上游没图、本节点有结果）：整幅看 B，
            // 不能一片空白装没结果。
            const QRect area = displayRect(b);
            drawChecker(painter, area);
            painter.drawPixmap(area, b.scaled(area.size(), Qt::KeepAspectRatio,
                                             Qt::SmoothTransformation));
            if (showLabels) {
                drawPill(painter, area, tr("B：%1").arg(bLabelText()), false);
            }
            return;
        }
        const QRect area = displayRect(a);
        painter.drawPixmap(area, a.scaled(area.size(), Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation));
        drawPoints(painter, area);
        drawTrimapOverlay(painter, area);
        drawStrokePreview(painter, area);
        if (showLabels) {
            drawPill(painter, area, tr("A：原片"), true);
        }
        const int splitX = qRound(width() * wipe);
        if (!b.isNull()) {
            const QRect bRegion(qMax(splitX, area.left()), area.top(),
                                area.right() - qMax(splitX, area.left()) + 1,
                                area.height());
            if (!bRegion.isEmpty()) {
                drawChecker(painter, bRegion);
                painter.save();
                painter.setClipRect(bRegion);
                painter.drawPixmap(area, b.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                painter.restore();
            }
            if (showLabels) {
                drawPill(painter, area, tr("B：%1").arg(bLabelText()), false);
            }
        } else {
            // B 缺结果：只把竖线右边那块填暗，文字只居中在那块里，
            // 绝不盖在 A 画面上。
            const QRect bRegion(qMax(splitX, area.left()), area.top(),
                                area.right() - qMax(splitX, area.left()) + 1,
                                area.height());
            if (!bRegion.isEmpty()) {
                painter.fillRect(bRegion, Theme::dark ? QColor(16, 16, 18) : Theme::hover);
                painter.setPen(Theme::dark ? QColor(235, 235, 235)
                                           : Theme::secondaryTextColor());
                QFont font = painter.font();
                font.setPixelSize(15);
                painter.setFont(font);
                painter.drawText(bRegion, Qt::AlignCenter,
                                 tr("还没有结果：先跑一遍，右边才能对比"));
            }
        }
        // 竖线 2px 浅蓝白 + 44px 圆形手柄（深色半透明底、白边、白 ↔）。
        // 线和圆都走 PixelPaint（模板的画笔 owner）：页面不准自己写
        // QPen/drawLine，见 dev/tools/check_paint_contract.py。
        PixelPaint::line(painter, QPointF(splitX, 0), QPointF(splitX, height()),
                         QColor(150, 200, 255), 2);
        const QRectF handle(splitX - 22, height() / 2 - 22, 44, 44);
        PixelPaint::circleSurface(painter, handle, QColor(0, 0, 0, 160), Qt::white);
        painter.save();
        painter.setPen(Qt::white);
        QFont handleFont = painter.font();
        handleFont.setPixelSize(20);
        painter.setFont(handleFont);
        painter.drawText(handle.toRect(), Qt::AlignCenter, QStringLiteral("↔"));
        painter.restore();
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (source.isNull() && result.isNull()) {
            return;
        }
        const int splitX = qRound(width() * wipe);
        const bool nearDivider = qAbs(event->pos().x() - splitX) <= 12;
        // 擦除线优先：A/B对比模式下贴着竖线拖 = 推竖线；擦除模式下
        // 只有点选/手形/放大镜能推竖线，画笔类工具在竖线附近也是画画。
        const bool wipeTool = toolMode == CompareViewer::ToolSelect ||
                              toolMode == CompareViewer::ToolHand ||
                              toolMode == CompareViewer::ToolZoom;
        if ((mode == CompareViewer::WipeCompare && nearDivider) ||
            (mode == CompareViewer::WipeErase && nearDivider && wipeTool)) {
            wipeDragging = true;
            wipe = qBound(0.05, event->pos().x() / static_cast<double>(qMax(1, width())), 0.95);
            update();
            return;
        }
        // 放大镜：左键放大一档，右键缩小一档。
        if (toolMode == CompareViewer::ToolZoom) {
            if (event->button() == Qt::LeftButton) {
                zoomStep(1);
            } else if (event->button() == Qt::RightButton) {
                zoomStep(-1);
            }
            return;
        }
        if (event->button() != Qt::LeftButton &&
            !(event->button() == Qt::RightButton &&
              toolMode == CompareViewer::ToolSelect)) {
            // 点选模式：左键前景点、右键背景点；别的工具只认左键。
            return;
        }
        const QRect area = displayedRect();
        if (area.isEmpty()) {
            return;
        }
        // 点在画面外的黑边上不落点/不画：以前坐标钳到图边缘，
        // 在黑边点一下就在边缘多一个点。手形/放大镜不走这里。
        const bool imageTool = toolMode != CompareViewer::ToolHand
            && toolMode != CompareViewer::ToolZoom;
        if (imageTool && !area.contains(event->pos())) {
            return;
        }
        // 单窗口正显示 B 结果时，打点/套索/框选不落（点要打在
        // 原片上；画笔下面已有同样的守卫）。取色笔取的是原片
        // 颜色，保留。
        if (mode == CompareViewer::Single && !result.isNull()
            && (toolMode == CompareViewer::ToolSelect
                || toolMode == CompareViewer::ToolLasso
                || toolMode == CompareViewer::ToolMarquee)) {
            return;
        }
        const QPoint img = toImageCoords(event->pos(), area);
        switch (toolMode) {
        case CompareViewer::ToolHand:
            panning = true;
            panStart = event->pos();
            return;
        case CompareViewer::ToolEyedropper: {
            if (m_owner) {
                emit m_owner->eyedropperPicked(sampleColor(img), img);
            }
            return;
        }
        case CompareViewer::ToolBrush:
        case CompareViewer::ToolTrimap:
        case CompareViewer::ToolEraser:
            // 画笔只画在原片上：单窗口有结果时画面是 B，画了也没意义；
            // 擦除模式竖线右边是 B，也不画。
            if ((mode == CompareViewer::Single && !result.isNull()) ||
                ((mode == CompareViewer::WipeCompare ||
                  mode == CompareViewer::WipeErase) &&
                 event->pos().x() > splitX)) {
                return;
            }
            ensureOverlay();
            paintAt(img);
            lastPaintPoint = img;
            painting = true;
            update();
            return;
        case CompareViewer::ToolLasso:
            lassoDrawing = true;
            lassoStroke = QPolygon() << img;
            update();
            return;
        case CompareViewer::ToolMarquee:
            marqueeDrawing = true;
            marqueeStart = img;
            marqueeCurrent = img;
            update();
            return;
        case CompareViewer::ToolSelect:
        default:
            break;
        }
        if (!clickable) {
            return;
        }
        // B 那边（竖线右边）不打点：点要打在原片上。
        if ((mode == CompareViewer::WipeCompare ||
             mode == CompareViewer::WipeErase) &&
            event->pos().x() > splitX) {
            return;
        }
        if (m_owner) {
            // 左键按当前选的极性落点，右键按相反的极性（以前左键永远
            // 前景、右键永远背景；现在工具栏里前景点/背景点两个按钮
            // 切极性，左键跟当前选的走，右键还是能打另一个）。
            const bool foreground = event->button() == Qt::LeftButton
                                        ? pointForeground
                                        : !pointForeground;
            emit m_owner->pointClicked(img, foreground);
        }
    }

    // 画布坐标 → 原图坐标（打点/画笔/套索/框选共用）。
    QPoint toImageCoords(const QPoint &pos, const QRect &area) const {
        const QSize size = effectiveImageSize();
        if (size.isEmpty()) {
            return QPoint();
        }
        const QPoint p = pos - area.topLeft();
        const int x = qBound(0, p.x() * size.width() / qMax(1, area.width()),
                             size.width() - 1);
        const int y = qBound(0, p.y() * size.height() / qMax(1, area.height()),
                             size.height() - 1);
        return QPoint(x, y);
    }
    // 取色笔：从原片取该点的颜色。
    QColor sampleColor(const QPoint &img) const {
        if (source.isNull()) {
            return QColor();
        }
        const QImage im = source.toImage();
        const int sx = qBound(0, img.x() * im.width() / qMax(1, effectiveImageSize().width()),
                              im.width() - 1);
        const int sy = qBound(0, img.y() * im.height() / qMax(1, effectiveImageSize().height()),
                              im.height() - 1);
        return QColor(im.pixel(sx, sy));
    }
    void ensureOverlay() {
        const QSize size = effectiveImageSize();
        if (trimapOverlay.isNull() || trimapOverlay.size() != size) {
            trimapOverlay = QImage(size, QImage::Format_ARGB32);
            trimapOverlay.fill(Qt::transparent);
        }
    }
    // 画笔往遮罩上画一笔：画笔 = 白（一定前景），trimap = 灰（未知带），
    // 橡皮 = 透明（擦掉笔画，恢复没画过）。
    void paintAt(const QPoint &img) {
        ensureOverlay();
        QPainter painter(&trimapOverlay);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        QColor color;
        if (toolMode == CompareViewer::ToolBrush) {
            color = Qt::white;
        } else if (toolMode == CompareViewer::ToolTrimap) {
            color = QColor(128, 128, 128, 255);
        } else {  // ToolEraser
            color = Qt::transparent;
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        const int r = qMax(1, brushRadius);
        painter.drawEllipse(img, r, r);
    }
    void zoomStep(int direction) {
        static const int kLevels[] = {25, 50, 100, 200};
        int cur = zoomPercent > 0 ? zoomPercent : effectiveZoomPercent();
        int target = direction > 0 ? 200 : 25;
        if (direction > 0) {
            for (const int level : kLevels) {
                if (level > cur) {
                    target = level;
                    break;
                }
            }
        } else {
            for (int i = 3; i >= 0; --i) {
                if (kLevels[i] < cur) {
                    target = kLevels[i];
                    break;
                }
            }
        }
        if (m_owner) {
            m_owner->setZoomPercent(target);
        }
    }

    // 滚轮 / Ctrl+滚轮缩放（和节点画布一致）：档位 适应→25→50→
    // 100→200，以鼠标为中心——鼠标底下那个画面点缩放后还停在
    // 鼠标底下，不跳走。缩到 25 以下回适应。
    void wheelEvent(QWheelEvent *event) override {
        if (source.isNull() && result.isNull()) {
            QWidget::wheelEvent(event);
            return;
        }
        if (event->angleDelta().y() == 0) {
            return; // 横向滚轮不缩放
        }
        const int direction = event->angleDelta().y() > 0 ? 1 : -1;
        const int current = effectiveZoomPercent();
        if (direction > 0 && current >= 200 && zoomPercent == 0) {
            event->accept(); // 适应已超过 200%，再放大不能反而缩到 200
            return;
        }
        int target = 0;  // 0 = 适应
        if (direction > 0) {
            target = 200;
            for (const int level : {25, 50, 100, 200}) {
                if (level > current) {
                    target = level;
                    break;
                }
            }
        } else {
            for (const int level : {25, 50, 100, 200}) {
                if (level < current) {
                    target = level;
                }
            }
        }
        if (target == zoomPercent) {
            event->accept();
            return;
        }
        // 缩放前鼠标在图上的相对位置（0..1），缩放后按它反推平移。
        const QPixmap &pix = !source.isNull() ? source : result;
        const QRect before = displayRect(pix);
        const QPointF pos = event->position();
        QPointF fraction(0.5, 0.5);
        if (!before.isEmpty()) {
            fraction = QPointF((pos.x() - before.left())
                                   / qMax(1, before.width()),
                               (pos.y() - before.top())
                                   / qMax(1, before.height()));
        }
        zoomPercent = target;
        if (target == 0) {
            panOffset = QPoint();
        } else {
            const QSize scaled(pix.width() * target / 100,
                               pix.height() * target / 100);
            const QPoint desiredTopLeft(
                qRound(pos.x() - fraction.x() * scaled.width()),
                qRound(pos.y() - fraction.y() * scaled.height()));
            panOffset = desiredTopLeft
                - QPoint(rect().center().x() - scaled.width() / 2,
                         rect().center().y() - scaled.height() / 2);
            panOffset.setX(qBound(-width(), panOffset.x(), width()));
            panOffset.setY(qBound(-height(), panOffset.y(), height()));
        }
        if (m_owner) {
            m_owner->updateZoomLabel();
        }
        update();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override {
        if (wipeDragging) {
            wipe = qBound(0.05, event->pos().x() / static_cast<double>(qMax(1, width())), 0.95);
            update();
            return;
        }
        if (panning) {
            // 手形：只在固定缩放时平移；适应模式整张图本来就全在窗口里。
            if (zoomPercent > 0) {
                panOffset += event->pos() - panStart;
                panOffset.setX(qBound(-width(), panOffset.x(), width()));
                panOffset.setY(qBound(-height(), panOffset.y(), height()));
                panStart = event->pos();
                update();
            }
            return;
        }
        if (painting) {
            const QRect area = displayedRect();
            if (!area.isEmpty()) {
                // 快速拖动时两次鼠标事件之间隔很远，只在事件点
                // 画圆会成一串断点；沿线按半径一半插值补齐。
                const QPoint img = toImageCoords(event->pos(), area);
                const int distance = qRound(QLineF(lastPaintPoint, img)
                                                .length());
                const int step = qMax(1, brushRadius / 2);
                const int steps = qMax(1, distance / step);
                for (int i = 1; i <= steps; ++i) {
                    paintAt(QPoint(
                        lastPaintPoint.x()
                            + (img.x() - lastPaintPoint.x()) * i / steps,
                        lastPaintPoint.y()
                            + (img.y() - lastPaintPoint.y()) * i / steps));
                }
                lastPaintPoint = img;
                update();
            }
            return;
        }
        if (lassoDrawing) {
            const QRect area = displayedRect();
            if (!area.isEmpty()) {
                lassoStroke << toImageCoords(event->pos(), area);
                update();
            }
            return;
        }
        if (marqueeDrawing) {
            const QRect area = displayedRect();
            if (!area.isEmpty()) {
                marqueeCurrent = toImageCoords(event->pos(), area);
                update();
            }
            return;
        }
    }

    void mouseReleaseEvent(QMouseEvent *event) override {
        if (event->button() != Qt::LeftButton) {
            return; // 右键松开不能把左键的笔画/拖动提前结束
        }
        wipeDragging = false;
        panning = false;
        if (painting) {
            painting = false;
            // 一笔松开才发信号：页里这时把遮罩存盘，拖的过程中不写盘。
            if (m_owner) {
                emit m_owner->trimapChanged();
            }
        }
        if (lassoDrawing) {
            lassoDrawing = false;
            if (lassoStroke.size() >= 3 && m_owner) {
                emit m_owner->lassoSelected(lassoStroke);
            }
            lassoStroke.clear();
            update();
        }
        if (marqueeDrawing) {
            marqueeDrawing = false;
            const QRect rect = QRect(marqueeStart, marqueeCurrent).normalized();
            if (!rect.isEmpty() && m_owner) {
                emit m_owner->marqueeSelected(rect);
            }
            update();
        }
    }

    // 拖放（第 3 轮）：视频/序列帧拖到大画面上就导。浏览器里拖下来的
    // 本地文件是 file://，在线视频只有网址、没有本地文件，
    // 那种主窗口收到后会提示先下载到本地再拖。
    void dragEnterEvent(QDragEnterEvent *event) override {
        if (event->mimeData()->hasUrls()) {
            event->acceptProposedAction();
        }
    }
    void dropEvent(QDropEvent *event) override {
        QStringList paths;
        for (const QUrl &url : event->mimeData()->urls()) {
            if (url.isLocalFile()) {
                paths.append(url.toLocalFile());
            } else if (!url.isEmpty()) {
                paths.append(url.toString());
            }
        }
        if (!paths.isEmpty() && m_owner) {
            emit m_owner->fileDropped(paths);
        }
    }

private:
    // B 角标文字：Alpha 视图显示“Alpha 蒙版”，和参考图一致。
    QString bLabelText() const {
        return resultLabel == QStringLiteral("Alpha")
                   ? QStringLiteral("Alpha 蒙版")
                   : resultLabel;
    }
    // 图片在给定区域里的显示矩形：适应 = 等比撑满区域；
    // 固定缩放 = 按原图尺寸 × 百分比，居中（超出区域就裁掉），
    // 再加手形拖出来的平移。
    QRect displayRectIn(const QRect &bounds, const QPixmap &pix) const {
        if (pix.isNull() || bounds.isEmpty()) {
            return {};
        }
        if (zoomPercent > 0) {
            const QSize scaled(pix.width() * zoomPercent / 100,
                               pix.height() * zoomPercent / 100);
            return QRect(bounds.center().x() - scaled.width() / 2 + panOffset.x(),
                         bounds.center().y() - scaled.height() / 2 + panOffset.y(),
                         scaled.width(), scaled.height());
        }
        const QSize fitted = pix.size().scaled(bounds.size(), Qt::KeepAspectRatio);
        return QRect(bounds.center().x() - fitted.width() / 2,
                     bounds.center().y() - fitted.height() / 2,
                     fitted.width(), fitted.height());
    }
    // trimap 遮罩画在原片上面（半透明）：白 = 前景、灰 = 未知带、
    // 黑 = 背景；没画过的像素是透明的，看不见。
    void drawTrimapOverlay(QPainter &painter, const QRect &area) {
        if (trimapOverlay.isNull() || area.isEmpty()) {
            return;
        }
        painter.save();
        painter.setOpacity(0.55);
        painter.drawPixmap(area, QPixmap::fromImage(trimapOverlay));
        painter.restore();
    }
    // 套索轨迹 / 框选矩形的橡皮筋（拖的过程中画虚线）。
    void drawStrokePreview(QPainter &painter, const QRect &area) {
        if (area.isEmpty()) {
            return;
        }
        const QSize size = effectiveImageSize();
        if (size.isEmpty()) {
            return;
        }
        auto toArea = [&](const QPoint &img) {
            return QPoint(area.x() + img.x() * area.width() / size.width(),
                          area.y() + img.y() * area.height() / size.height());
        };
        // 套索预览线是虚线：虚线画笔配方只在 PixelPaint 里，页面只传路径。
        if (lassoDrawing && lassoStroke.size() >= 2) {
            QPolygon poly;
            for (const QPoint &pt : lassoStroke) {
                poly << toArea(pt);
            }
            QPainterPath previewPath;
            previewPath.addPolygon(QPolygonF(poly));
            PixelPaint::dashedPath(painter, previewPath, Qt::white, 1);
        }
        if (marqueeDrawing) {
            const QRect r = QRect(toArea(marqueeStart), toArea(marqueeCurrent)).normalized();
            QPainterPath marqueePath;
            marqueePath.addRect(QRectF(r));
            PixelPaint::dashedPath(painter, marqueePath, Qt::white, 1);
        }
    }
    QRect displayRect(const QPixmap &pix) const {
        return displayRectIn(rect(), pix);
    }
    // 棋盘格底（B 是 Alpha/合成时用，透的地方能看出来）。
    void drawChecker(QPainter &painter, const QRect &area) {
        if (area.isEmpty()) {
            return;
        }
        // 只画看得见的那块：200% 缩放时 area 可能几千像素，
        // 全画棋盘格一帧几万个 fillRect。
        const QRect visible = area.intersected(rect());
        if (visible.isEmpty()) {
            return;
        }
        painter.save();
        painter.setClipRect(visible);
        const int tile = 24;
        const QColor light(66, 66, 66), dark(42, 42, 42);
        const int startX = area.left()
            + qMax(0, (visible.left() - area.left()) / tile) * tile;
        const int startY = area.top()
            + qMax(0, (visible.top() - area.top()) / tile) * tile;
        for (int y = startY; y <= visible.bottom(); y += tile) {
            for (int x = startX; x <= visible.right(); x += tile) {
                const bool even =
                    ((x - area.left()) / tile + (y - area.top()) / tile) % 2 == 0;
                painter.fillRect(QRect(x, y, tile, tile), even ? light : dark);
            }
        }
        painter.restore();
    }
    // 深色小 pill 角标：左下角 / 右下角 / 底部居中，贴在图里面。
    void drawPill(QPainter &painter, const QRect &area, const QString &text,
                  bool left, bool centred = false) {
        if (area.isEmpty() || text.isEmpty()) {
            return;
        }
        QFont font = painter.font();
        font.setPixelSize(15);
        painter.setFont(font);
        const QFontMetrics fm(font);
        // 角标钳在画面内：文字太长先省略号截短，x/y 再钳进
        // area 与画布，B 角标不再被右缘裁掉。
        const int maxW = qMax(40, qMin(area.width(), width()) - 16);
        const QString shown = fm.elidedText(text, Qt::ElideRight,
                                            maxW - 18);
        const int w = qMin(maxW, fm.horizontalAdvance(shown) + 18);
        const int h = 28;
        int x;
        if (centred) {
            x = area.center().x() - w / 2;
        } else if (left) {
            x = area.left() + 8;
        } else {
            x = area.right() - 8 - w;
        }
        x = qBound(4, x, qMax(4, width() - w - 4));
        const int y = qBound(4, area.bottom() - 8 - h,
                             qMax(4, height() - h - 4));
        // 深色圆角 pill：填色 + 浅边都走 PixelPaint 的 roundedSurface。
        PixelPaint::roundedSurface(painter, QRectF(x, y, w, h), 6,
                                   QColor(0, 0, 0, 175), QColor(255, 255, 255, 70));
        painter.save();
        painter.setPen(Qt::white);
        painter.drawText(QRect(x, y, w, h), Qt::AlignCenter, shown);
        painter.restore();
    }
    QRect displayedRect() const {
        // 工具坐标按 A 实际显示的矩形算：双窗口 A 只占左半格，
        // 按整幅算点会偏一倍；只有 B 时按 B 的矩形算。
        if (mode == CompareViewer::Dual && !source.isNull()) {
            const int gap = 4;
            return displayRectIn(
                QRect(0, 0, width() / 2 - gap / 2, height()), source);
        }
        return displayRect(!source.isNull() ? source : result);
    }
    QSize effectiveImageSize() const {
        if (!imageSize.isEmpty()) {
            return imageSize;
        }
        return !source.isNull() ? source.size() : result.size();
    }
    void drawPoints(QPainter &painter, const QRect &area) {
        const QSize size = effectiveImageSize();
        if (size.isEmpty() || area.isEmpty()) {
            return;
        }
        auto draw = [&](const QList<QPoint> &points, const QColor &color) {
            for (const QPoint &pt : points) {
                const int x = area.x() + pt.x() * area.width() / size.width();
                const int y = area.y() + pt.y() * area.height() / size.height();
                PixelPaint::circleSurface(painter, QRectF(x - 5, y - 5, 10, 10),
                                          color, color);
            }
        };
        draw(fgPoints, QColor(0, 200, 80));
        draw(bgPoints, QColor(220, 60, 60));
    }
    CompareViewer *m_owner = nullptr;
};

CompareViewer::CompareViewer(QWidget *parent) : QWidget(parent) {
    // 顶栏本身也接拖放（点在模式切换条和缩放组之间的空地方时）：
    // 画布那块由 Canvas 自己接，这里接顶栏这条。
    setAcceptDrops(true);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *bar = new QHBoxLayout();
    bar->setSpacing(6);
    // 全屏按钮在视频面板左上角（窗口操作栏最左）：隐藏参数面板+
    // 节点面板，只留视频+时间线；F4 同一动作（主窗口接）。
    m_fullscreenAction = new QAction(tr("⛶ 全屏"), this);
    m_fullscreenAction->setToolTip(
        tr("全屏查看（F4）：隐藏参数面板和节点面板，只留视频和时间线；"
           "再点一次或按 F4 回来。"));
    auto *fullscreenButton =
        new ActionButton(m_fullscreenAction, QString(), 0, this);
    connect(fullscreenButton, &ActionButton::clicked, this,
            &CompareViewer::fullscreenClicked);
    bar->addWidget(fullscreenButton);
    // 左：模式切换（单窗口 / 双窗口 / A/B对比 / 擦除，默认 A/B对比）。
    auto *modeSeg = new SegmentedControl(
        {tr("单窗口"), tr("双窗口"), tr("A/B对比"), tr("擦除")}, this);
    m_modeSeg = modeSeg;
    modeSeg->setCurrentIndex(m_mode);
    modeSeg->setToolTip(tr("单窗口：只看结果；双窗口：左右两个 Viewer，1·A 原片、2·B 结果；"
                           "A/B对比：一个窗口，左边原片、右边结果，中间竖线；"
                           "擦除：和 A/B对比一样，图上按住拖也能推竖线。"));
    connect(modeSeg, &SegmentedControl::activated, this, [this](int index) {
        setMode(index);
        emit modeChanged(index);
    });
    bar->addWidget(modeSeg);
    // 中间：预览切换小卡片（CC 2026-12-10：第 3 轮补）：原片 / 前景 /
    // Alpha / 合成，和左边模式切换一样是个分段切换，放在顶栏中间
    // 的空地方。默认不显示——只有抠像页（主窗口）开它，别的页
    // 不动；抠像页右边的“预览”卡已经拿掉了，预览只在顶栏这一处。
    m_viewSeg = new SegmentedControl(
        {tr("原片"), tr("前景"), tr("Alpha"), tr("合成")}, this);
    m_viewSeg->setCurrentIndex(m_view);
    m_viewSeg->setToolTip(tr("B 显示什么：原片 / 前景 / Alpha / 合成。检查头发先看 Alpha。"));
    m_viewSeg->setVisible(false);
    connect(m_viewSeg, &SegmentedControl::activated, this, [this](int index) {
        setViewMode(index);
        emit viewChanged(index);
    });
    bar->addWidget(m_viewSeg);
    bar->addStretch();
    // 右：缩放组（− / 百分比 / 适应 / 1:1 / 设置）。
    // 第 4 轮：全是模板 ActionButton（QAction 驱动），不用手写 QSS 的
    // QPushButton。文字变化（百分比）走 QAction::setText。
    auto zoomButton = [&](const QString &text, const QString &tooltip,
                          QAction **actionOut = nullptr) {
        auto *action = new QAction(text, this);
        action->setToolTip(tooltip);
        if (actionOut) {
            *actionOut = action;
        }
        auto *button = new ActionButton(action, QString(), 0, this);
        bar->addWidget(button);
        return button;
    };
    auto *zoomOut = zoomButton(tr("−"), tr("缩小：200% → 100% → 50% → 25%。"));
    m_zoomOutButton = zoomOut;
    connect(zoomOut, &ActionButton::clicked, this, [this] {
        const int cur = m_canvas->effectiveZoomPercent();
        int target = 25;
        for (const int level : {25, 50, 100, 200}) {
            if (level < cur) {
                target = level;
            }
        }
        setZoomPercent(target);
    });
    m_zoomLabelButton = zoomButton(tr("—"), tr("当前缩放：点一下放大一档（25% → 50% → 100% → 200% → 适应）。"),
                                   &m_zoomLabelAction);
    connect(m_zoomLabelButton, &ActionButton::clicked, this, [this] {
        const int cur = m_canvas->effectiveZoomPercent();
        for (const int level : {25, 50, 100, 200}) {
            if (level > cur) {
                setZoomPercent(level);
                return;
            }
        }
        setZoomPercent(0);  // 已到 200%，回到适应
    });
    // 第 3 轮：放大镜按钮拿掉了（和 1:1 / 适应重复）；缩放组只留
    // − / 百分比 / 适应 / 1:1 / 设置（齿轮）。
    m_fitButton = zoomButton(tr("适应"), tr("适应：整张图放进窗口。"));
    connect(m_fitButton, &ActionButton::clicked, this, [this] { setZoomPercent(0); });
    m_oneToOneButton = zoomButton(tr("1:1"), tr("1:1：按原图 100% 显示。"));
    connect(m_oneToOneButton, &ActionButton::clicked, this, [this] { setZoomPercent(100); });
    QAction *labelsAction = nullptr;
    m_labelsButton = zoomButton(tr("⚙"), tr("设置：显示 / 隐藏 A/B 角标。"),
                                    &labelsAction);
    m_labelsAction = labelsAction;
    labelsAction->setCheckable(true);
    labelsAction->setChecked(true);
    connect(labelsAction, &QAction::toggled, this, [this](bool checked) {
        m_canvas->showLabels = checked;
        m_canvas->update();
    });
    // 导出日志（第 3 轮：从单独的工具栏行搬到顶栏最右，缩放组后面，
    // 不再自己占一行）。默认隐藏，只有抠像页开它；别的页导出日志
    // 还在各自工具栏里。
    auto *exportLogAction = new QAction(tr("导出日志"), this);
    exportLogAction->setToolTip(tr("导出这个窗口的出错日志（只导错的，成功的日志不导）。"
                                   "一条出错日志都没有时提示，不导空文件。"));
    m_exportLogButton = new ActionButton(exportLogAction, QString(), 0, this);
    m_exportLogButton->setVisible(false);
    connect(m_exportLogButton, &ActionButton::clicked, this,
            [this] { emit exportLogClicked(); });
    bar->addWidget(m_exportLogButton);
    // 窄宽溢出入口「更多」：顶栏放不下时被藏的模式/预览/缩放/
    // 角标设置都进这个菜单，关键入口（适应/1:1/导出日志/全屏）
    // 永远留在顶栏上，不再被挤出够不着。
    auto *moreAction = new QAction(tr("更多"), this);
    moreAction->setToolTip(tr("顶栏放不下的设置：查看模式、预览、缩放、角标。"));
    m_moreButton = new ActionButton(moreAction, QString(), 0, this,
                                    ActionButton::Appearance::Outline);
    m_moreButton->setVisible(false);
    connect(m_moreButton, &ActionButton::clicked, this, [this] {
        AppMenu menu(this);
        auto *modeMenu = menu.addSubMenu(tr("查看模式"));
        const QStringList modes = {tr("单窗口"), tr("双窗口"),
                                   tr("A/B对比"), tr("擦除")};
        for (int i = 0; i < modes.size(); ++i) {
            QAction *a = modeMenu->addAction(modes.at(i));
            a->setCheckable(true);
            a->setChecked(m_mode == i);
            connect(a, &QAction::triggered, this, [this, i] {
                setMode(i);
                emit modeChanged(i);
            });
        }
        if (m_viewSegWanted) {
            auto *viewMenu = menu.addSubMenu(tr("预览"));
            const QStringList views = {tr("原片"), tr("前景"),
                                       tr("Alpha"), tr("合成")};
            for (int i = 0; i < views.size(); ++i) {
                QAction *a = viewMenu->addAction(views.at(i));
                a->setCheckable(true);
                a->setChecked(m_view == i);
                connect(a, &QAction::triggered, this, [this, i] {
                    setViewMode(i);
                    emit viewChanged(i);
                });
            }
        }
        QAction *zoomOutAction = menu.addAction(tr("缩小"));
        connect(zoomOutAction, &QAction::triggered, this, [this] {
            const int cur = m_canvas->effectiveZoomPercent();
            int target = 25;
            for (const int level : {25, 50, 100, 200}) {
                if (level < cur)
                    target = level;
            }
            setZoomPercent(target);
        });
        QAction *zoomInAction = menu.addAction(tr("放大"));
        connect(zoomInAction, &QAction::triggered, this, [this] {
            const int cur = m_canvas->effectiveZoomPercent();
            for (const int level : {25, 50, 100, 200}) {
                if (level > cur) {
                    setZoomPercent(level);
                    return;
                }
            }
            setZoomPercent(0);
        });
        QAction *labels = menu.addAction(tr("显示 A/B 角标"));
        labels->setCheckable(true);
        labels->setChecked(m_canvas->showLabels);
        connect(labels, &QAction::toggled, this, [this](bool checked) {
            m_canvas->showLabels = checked;
            if (m_labelsAction)
                m_labelsAction->setChecked(checked);
            m_canvas->update();
        });
        menu.exec(m_moreButton->mapToGlobal(
            QPoint(0, m_moreButton->height())));
    });
    bar->addWidget(m_moreButton);
    layout->addLayout(bar);
    // 画布 + 悬浮竖工具栏（参考图：胶囊条浮在画面右侧，不占布局宽度，
    // 查看器恢复满宽）。工具栏是画布的子控件，不进布局；位置在
    // positionToolBar 里按画布大小算。默认隐藏，各页调 setTools
    // 传自己的工具列表后才显示。
    auto *bodyRow = new QHBoxLayout();
    bodyRow->setContentsMargins(0, 0, 0, 0);
    bodyRow->setSpacing(0);
    m_canvas = new Canvas(this);
    bodyRow->addWidget(m_canvas, 1);
    m_toolBar = new MatteBoxToolBar(m_canvas);
    m_toolBar->setVisible(false);
    m_canvas->installEventFilter(this);
    connect(m_toolBar, &MatteBoxToolBar::toolActivated, this,
            [this](const QString &id) { emit toolActivated(id); });
    connect(m_toolBar, &MatteBoxToolBar::currentToolChanged, this,
            [this](const QString &id) {
                // 没有选中工具时（切到只有动作按钮的节点/当前
                // 工具被禁用）画布工具复位点选，不然工具栏上
                // 没亮画笔、画面上却还能画 trimap。
                if (id.isEmpty()) {
                    setToolMode(ToolSelect);
                }
                emit currentToolChanged(id);
            });
    layout->addLayout(bodyRow, 1);
    updateZoomLabel();
}

void CompareViewer::setTools(const QList<MatteBoxToolItem> &tools) {
    if (m_toolBar) {
        m_toolBar->setTools(tools);
        if (m_toolBar->currentTool().isEmpty()) {
            setToolMode(ToolSelect);
        }
        positionToolBar();
    }
}

void CompareViewer::setPointForeground(bool foreground) {
    m_pointForeground = foreground;
    if (m_canvas) {
        m_canvas->pointForeground = foreground;
    }
}

void CompareViewer::positionToolBar() {
    if (!m_toolBar || !m_canvas || !m_toolBar->isVisible()) {
        return;
    }
    // 先把画布可用高度告诉工具栏：单列放不下它自己改两列/缩小
    // 按钮，全部工具可见（精修 10 个工具曾被画布底边裁掉 4 个）。
    m_toolBar->fitToHeight(qMax(0, m_canvas->height() - Theme::dp(24)));
    // 高度按布局算（按钮数各页不同），不用 adjustSize（模板门禁
    // 只允许 AppToolTip/AppDialog 用它）：直接按 sizeHint 改大小。
    const QSize hint = m_toolBar->sizeHint();
    m_toolBar->resize(hint.width(), hint.height());
    m_toolBar->raise();
    const int barWidth = m_toolBar->width();
    const int barHeight = m_toolBar->height();
    const int x = qMax(0, m_canvas->width() - barWidth - Theme::dp(12));
    // 竖向居中偏上，但上下都不出画布：底边贴住时往上收。
    const int y = qBound(
        Theme::dp(12),
        (m_canvas->height() - barHeight) / 2 - Theme::dp(32),
        qMax(Theme::dp(12), m_canvas->height() - barHeight - Theme::dp(12)));
    m_toolBar->move(x, y);
}

bool CompareViewer::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_canvas && event->type() == QEvent::Resize) {
        positionToolBar();
    }
    return QWidget::eventFilter(watched, event);
}

QString CompareViewer::currentTool() const {
    return m_toolBar ? m_toolBar->currentTool() : QString();
}

void CompareViewer::setCurrentTool(const QString &id) {
    if (m_toolBar) {
        m_toolBar->setCurrentTool(id);
    }
}

void CompareViewer::setToolEnabled(const QString &id, bool enabled) {
    if (m_toolBar) {
        m_toolBar->setToolEnabled(id, enabled);
    }
}

void CompareViewer::setToolMode(int mode) {
    m_toolMode = qBound(0, mode, 8);
    if (m_canvas) {
        m_canvas->toolMode = m_toolMode;
        // 画布光标跟工具走：手形 = 张开的手，画笔/取色 = 十字，其余 = 箭头。
        if (m_toolMode == ToolHand) {
            m_canvas->setCursor(Qt::OpenHandCursor);
        } else if (m_toolMode == ToolBrush || m_toolMode == ToolTrimap ||
                   m_toolMode == ToolEraser ||
                   m_toolMode == ToolEyedropper) {
            m_canvas->setCursor(Qt::CrossCursor);
        } else {
            m_canvas->setCursor(Qt::ArrowCursor);
        }
        m_canvas->update();
    }
}

void CompareViewer::setBrushRadius(int px) {
    m_brushRadius = qBound(1, px, 200);
    if (m_canvas) {
        m_canvas->brushRadius = m_brushRadius;
    }
}

void CompareViewer::setTrimapOverlay(const QImage &img) {
    if (m_canvas) {
        m_canvas->trimapOverlay = img;
        m_canvas->update();
    }
}

QImage CompareViewer::trimapOverlay() const {
    return m_canvas ? m_canvas->trimapOverlay : QImage();
}

void CompareViewer::setZoomPercent(int percent) {
    // 只认档位值：传进任意大百分比会让显示矩形尺寸溢出。
    int clamped = 0;
    for (const int level : {25, 50, 100, 200}) {
        if (percent >= level) {
            clamped = level;
        }
    }
    if (percent > 0 && clamped == 0) {
        clamped = 25;
    }
    if (m_canvas) {
        m_canvas->panOffset = QPoint();  // 换缩放档位时平移清零
    }
    m_canvas->zoomPercent = clamped;
    m_canvas->update();
    updateZoomLabel();
}

int CompareViewer::zoomPercent() const {
    return m_canvas ? m_canvas->zoomPercent : 0;
}

int CompareViewer::effectiveZoomPercent() const {
    return m_canvas ? m_canvas->effectiveZoomPercent() : 0;
}

void CompareViewer::updateZoomLabel() {
    if (!m_zoomLabelButton || !m_canvas) {
        return;
    }
    // 没图时显示“—”：以前显示“适应”，和旁边的“适应”按钮撞字。
    // 有图时适应档显示实际百分比（如 91%），和“适应”按钮不撞。
    if (!m_zoomLabelAction) {
        return;
    }
    if (m_canvas->source.isNull()) {
        m_zoomLabelAction->setText(QStringLiteral("—"));
        return;
    }
    const int percent = m_canvas->effectiveZoomPercent();
    // 缩放标签只显示百分比/—，不写「适应」和适应按钮撞字。
    m_zoomLabelAction->setText(percent <= 0 ? QStringLiteral("—")
                                            : QStringLiteral("%1%").arg(percent));
}

void CompareViewer::adjustTopBar() {
    // 顶栏窄宽逐级藏次要项（预览切换→模式切换→缩放百分比/缩小→
    // 角标齿轮），被藏的进「更多」溢出菜单；关键入口适应/1:1/
    // 导出日志/全屏永远可达。以前反过来藏关键按钮，小窗+参数
    // 面板最宽时适应/1:1/导出日志全够不着。
    const int w = width();
    const bool showView = m_viewSegWanted && w >= 980;
    const bool showMode = w >= 760;
    const bool showZoom = w >= 640;
    const bool showLabels = w >= 560;
    if (m_viewSeg)
        m_viewSeg->setVisible(showView);
    if (m_modeSeg)
        m_modeSeg->setVisible(showMode);
    if (m_zoomOutButton)
        m_zoomOutButton->setVisible(showZoom);
    if (m_zoomLabelButton)
        m_zoomLabelButton->setVisible(showZoom);
    if (m_labelsButton)
        m_labelsButton->setVisible(showLabels);
    if (m_fitButton)
        m_fitButton->setVisible(true);
    if (m_oneToOneButton)
        m_oneToOneButton->setVisible(true);
    if (m_exportLogButton)
        m_exportLogButton->setVisible(m_exportLogWanted);
    if (m_moreButton)
        m_moreButton->setVisible(!showMode || !showZoom || !showLabels
                                 || (m_viewSegWanted && !showView));
}

void CompareViewer::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    adjustTopBar();
    updateZoomLabel();
    positionToolBar();
}

void CompareViewer::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    positionToolBar();
}

void CompareViewer::setSourceImage(const QPixmap &pix) {
    // 逐帧播放/切帧每帧都调这里：同尺寸换帧不能清平移，
    // 不然固定缩放下拖好的位置一播放就跳回中心。换了尺寸
    // （换素材/换节点）才清。
    if (pix.size() != m_sourceOrig.size()) {
        m_canvas->panOffset = QPoint();
    }
    m_sourceOrig = pix;
    m_canvas->source = applyChannel(pix);
    if (!pix.isNull() && m_canvas->imageSize.isEmpty()) {
        m_canvas->imageSize = pix.size();
    }
    m_canvas->update();
    updateZoomLabel();  // 有图后“适应”按实际比例显示百分比（如 91%）
}
void CompareViewer::setResultImage(const QPixmap &pix, const QString &label) {
    m_resultOrig = pix;
    m_resultLabel = label.isEmpty() ? QStringLiteral("合成") : label;
    m_canvas->result = applyChannel(pix);
    m_canvas->resultLabel = m_resultLabel;
    m_canvas->update();
}
void CompareViewer::setPreviewPixmap(const QPixmap &pix) { setSourceImage(pix); }
void CompareViewer::setImageSize(const QSize &size) {
    m_canvas->imageSize = size;
    updateZoomLabel();  // 打点用的原图尺寸变了，适应百分比也要重算
}
void CompareViewer::setPoints(const QList<QPoint> &fg, const QList<QPoint> &bg) {
    m_canvas->fgPoints = fg;
    m_canvas->bgPoints = bg;
    m_canvas->update();
}
void CompareViewer::setClickable(bool clickable) { m_canvas->clickable = clickable; }
void CompareViewer::setMode(int mode) {
    m_mode = qBound(0, mode, 3);
    m_canvas->mode = m_mode;
    // 页里代码切模式（如粗选页设单窗口）时，切换条也要跟着亮，
    // 不然条上还亮着“A/B对比”，画面却是单窗口。
    if (m_modeSeg) {
        m_modeSeg->setCurrentIndex(m_mode);
    }
    m_canvas->update();
}
void CompareViewer::setViewMode(int index) {
    m_view = qBound(0, index, 3);
    // 页里代码切视图时（如抠像页初始化），顶栏的预览切换条也要跟着亮。
    if (m_viewSeg) {
        m_viewSeg->setCurrentIndex(m_view);
    }
    // 第 4 轮：B 角标跟视图走——上一个视图的旧角标不能留着。
    // 标准视图（原片/前景/Alpha/合成）按新视图重算角标；自定义角标
    // （如粗选页传进来的“mask”）不是这四个词，不动它。
    // 注意：setResultImage（页里按视图换 B 图时调）也会重设角标，
    // 这里是兜底：只调 setViewMode、没换 B 图的调用方也不会留旧角标。
    static const QString kViewLabels[] = {QStringLiteral("原片"),
                                          QStringLiteral("前景"),
                                          QStringLiteral("Alpha"),
                                          QStringLiteral("合成")};
    for (const QString &label : kViewLabels) {
        if (m_resultLabel == label) {
            m_resultLabel = kViewLabels[m_view];
            break;
        }
    }
    if (m_canvas) {
        m_canvas->resultLabel = m_resultLabel;
        m_canvas->update();
    }
}

// 预览切换条只在抠像页显示：别的页（导入/粗选/精修/导出）不动。
void CompareViewer::setPreviewSwitchVisible(bool visible) {
    m_viewSegWanted = visible;
    adjustTopBar();
}

void CompareViewer::setExportLogVisible(bool visible) {
    m_exportLogWanted = visible;
    adjustTopBar();
}

// 通道显示（Fusion R/G/B/A/C）：只重算显示用的图，原图不动；
// 切回全彩直接用原图，不损失精度。Alpha 通道画成灰度
// （白 = 不透明，黑 = 全透明），和参考图的 B: Alpha 蒙版一致。
void CompareViewer::setChannel(int channel) {
    m_channel = qBound(0, channel, 4);
    m_canvas->source = applyChannel(m_sourceOrig);
    m_canvas->result = applyChannel(m_resultOrig);
    m_canvas->update();
}

QPixmap CompareViewer::applyChannel(const QPixmap &pix) const {
    if (pix.isNull() || m_channel == ChannelFull) {
        return pix;
    }
    QImage img = pix.toImage().convertToFormat(QImage::Format_ARGB32);
    const int w = img.width();
    const int h = img.height();
    for (int y = 0; y < h; ++y) {
        auto *line = reinterpret_cast<QRgb *>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb p = line[x];
            int v = 0;
            if (m_channel == ChannelRed) {
                v = qRed(p);
                line[x] = qRgba(v, 0, 0, qAlpha(p));
            } else if (m_channel == ChannelGreen) {
                v = qGreen(p);
                line[x] = qRgba(0, v, 0, qAlpha(p));
            } else if (m_channel == ChannelBlue) {
                v = qBlue(p);
                line[x] = qRgba(0, 0, v, qAlpha(p));
            } else {  // ChannelAlpha：灰度 = alpha 值
                v = qAlpha(p);
                line[x] = qRgba(v, v, v, 255);
            }
        }
    }
    return QPixmap::fromImage(img);
}

void CompareViewer::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void CompareViewer::dropEvent(QDropEvent *event) {
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        } else if (!url.isEmpty()) {
            paths.append(url.toString());
        }
    }
    if (!paths.isEmpty()) {
        emit fileDropped(paths);
    }
}

void CompareViewer::setFrameText(const QString &) {}


void CompareViewer::setFullscreenState(bool fullscreen) {
    if (m_fullscreenAction) {
        m_fullscreenAction->setText(fullscreen ? tr("⛶ 退出全屏")
                                               : tr("⛶ 全屏"));
    }
}

void CompareViewer::setEmptyText(const QString &text) {
    m_canvas->emptyText = text;
    m_canvas->update();
}
}  // namespace PageShared
