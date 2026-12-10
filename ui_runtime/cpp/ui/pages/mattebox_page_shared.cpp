// MatteBox 页面共享实现：5 个页共用的助手函数 + 可点预览图。
// 原来 mattebox_pages.cpp / mattebox_pages_matte.cpp 各抄了一份助手函数
//（第二份带 2 后缀）；现在只留一份，5 个页都调 PageShared:: 里的。

#include "mattebox_page_shared.h"

#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/segmented_control.h"
#include "../theme/pixel_paint.h"
#include <QAction>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QColor>
#include <QList>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPen>
#include <QPoint>
#include <QSize>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>
#include <functional>
#include <memory>


namespace PageShared {

// 桥一次只等一个请求：正忙时 sendRequest 返回 -1（界面会弹提示）。
// 页面刚打开就问模型列表/压缩列表时，容易撞上主窗口启动时的 listModules，
// 直接放弃的话下拉一直是空的。500ms 后重试，最多 10 次（5 秒）；
// 再不行就不重试了——切页回来会重建页面、重新问一次。
// trySend 返回请求 id：-1 表示桥忙要重试，0 表示现在别发也别重试，
// 正数表示发出去了。
// D-8：以前 lambda 只捕获 weak_ptr 打破自引用——sendWithRetry 返回后
// 唯一的 shared_ptr 就没了，weak 断开，第一次重试里 lock() 失败，
// 实际只重试了 1 次就停了。现在 lambda 直接捕获 shared_ptr 保持存活，
// 重试满 10 次；结束时（成功或满 10 次）把 *retry 置空打破循环引用，
// 不留泄漏。
void sendWithRetry(QWidget *owner, const std::function<int()> &trySend) {
    if (trySend() != -1) {
        return;
    }
    auto attempts = std::make_shared<int>(0);
    auto retry = std::make_shared<std::function<void()>>();
    *retry = [owner, trySend, attempts, retry] {
        if (*attempts >= 10) {
            *retry = std::function<void()>();  // 打破自引用循环
            return;
        }
        ++(*attempts);
        if (trySend() == -1) {
            QTimer::singleShot(500, owner, *retry);
        } else {
            *retry = std::function<void()>();  // 发出去了，不用再重试
        }
    };
    QTimer::singleShot(500, owner, *retry);
}

// 模板规矩：按钮是 QAction 驱动的 ActionButton。按钮的启用/禁用改 QAction。
ActionButton *makeButton(QAction **actionOut, const QString &text,
                         const QString &tooltip, bool enabled, QWidget *parent) {
    auto *action = new QAction(text, parent);
    action->setToolTip(tooltip);
    action->setEnabled(enabled);
    if (actionOut) {
        *actionOut = action;
    }
    return new ActionButton(action, QString(), 0, parent);
}

// 参数存取：走 RuntimePaths 的 settings（模板规矩：配置归它管）。
QVariant settingsValue(const QString &key, const QVariant &fallback) {
    return RuntimePaths::settings().value(key, fallback);
}
void setSettingsValue(const QString &key, const QVariant &value) {
    auto settings = RuntimePaths::settings();
    settings.setValue(key, value);
    settings.sync();
}

// 一行“中文主标签 + 控件”：标签中文，英文放括号里小字（见头文件规矩）。
QHBoxLayout *labeledRow(const QString &label, QWidget *control,
                        const QString &tooltip) {
    auto *row = new QHBoxLayout();
    auto *text = new QLabel(label);
    text->setToolTip(tooltip);
    control->setToolTip(tooltip);
    row->addWidget(text);
    row->addWidget(control, 1);
    return row;
}

QString bridgeErrorText(const QJsonObject &error) {
    const QString code = error.value(QStringLiteral("code")).toString();
    const QString message = error.value(QStringLiteral("message")).toString();
    if (message.isEmpty()) {
        return QStringLiteral("失败了（%1），看桥日志。").arg(code);
    }
    return message;
}


}  // namespace PageShared

// ------------------------------------------------------------------ 可点预览图
PreviewLabel::PreviewLabel(QWidget *parent) : QLabel(parent) {
    setAlignment(Qt::AlignCenter);
    setMinimumSize(320, 180);
    setText(QStringLiteral("还没有视频：先在导入页拖入视频"));
}

void PreviewLabel::setImageSize(const QSize &size) { m_imageSize = size; }

void PreviewLabel::setPreviewPixmap(const QPixmap &pix) {
    m_pix = pix;
    setPixmap(pix);
}

void PreviewLabel::setPoints(const QList<QPoint> &fg, const QList<QPoint> &bg) {
    m_fg = fg;
    m_bg = bg;
    update();
}

void PreviewLabel::mousePressEvent(QMouseEvent *event) {
    // D-16：只响应左键（前景点）和右键（背景点）——以前中键也被
    // 当成“不是左键 = 背景点”打上去，滚轮中键一点就多一个背景点。
    if (event->button() != Qt::LeftButton &&
        event->button() != Qt::RightButton) {
        return;
    }
    if (m_pix.isNull() || m_imageSize.isEmpty()) {
        return;
    }
    // 显示区按比例缩放：把点击位置换算回原图坐标。
    const QSize shown = m_pix.size();
    const QPoint p = event->pos() - QPoint((width() - shown.width()) / 2,
                                           (height() - shown.height()) / 2);
    const int x = qBound(0, p.x() * m_imageSize.width() / qMax(1, shown.width()),
                         m_imageSize.width() - 1);
    const int y = qBound(0, p.y() * m_imageSize.height() / qMax(1, shown.height()),
                         m_imageSize.height() - 1);
    emit pointClicked(QPoint(x, y), event->button() == Qt::LeftButton);
}

void PreviewLabel::paintEvent(QPaintEvent *event) {
    QLabel::paintEvent(event);
    if (m_pix.isNull() || m_imageSize.isEmpty()) {
        return;
    }
    QPainter painter(this);
    const QSize shown = m_pix.size();
    const QPoint origin((width() - shown.width()) / 2,
                        (height() - shown.height()) / 2);
    auto draw = [&](const QList<QPoint> &points, const QColor &color) {
        // 绘图门禁（dev/tools/check_paint_contract.py）：UI 细线/画笔
        // 归 PixelPaint 管，页面里不准自己写 QPen 配方。打点是实心圆，
        // 用 PixelPaint::circleSurface 画，和模板其他控件同一个 owner。
        for (const QPoint &pt : points) {
            const int x = origin.x() + pt.x() * shown.width() / m_imageSize.width();
            const int y = origin.y() + pt.y() * shown.height() / m_imageSize.height();
            PixelPaint::circleSurface(painter, QRectF(x - 5, y - 5, 10, 10),
                                      color, color);
        }
    };
    draw(m_fg, QColor(0, 200, 80));   // 前景点：绿
    draw(m_bg, QColor(220, 60, 60));  // 背景点：红
}


// ------------------------------------------------------------------ 界面重设计
// （CC 2026-12-10 晚上批准）：画面最大、参数进卡片、A/B 擦除是默认查看方式。
// 实现放在第二个 namespace PageShared 块里，和上面第一个块是同一个命名空间。
namespace PageShared {

QGroupBox *makeParamCard(const QString &title, QWidget *parent,
                         QVBoxLayout **contentOut) {
    // 一张卡 = 一个 QGroupBox（标题栏 + 圆角边框，模板主题自带样式，
    // 这里不写私有 QSS）。标题前的勾可以收起/展开卡身：勾掉时卡身
    // 藏起来，画面更大；不是“禁用”，别和置灰的参数搞混。
    auto *card = new QGroupBox(title, parent);
    card->setCheckable(true);
    card->setChecked(true);
    auto *cardLayout = new QVBoxLayout(card);
    cardLayout->setContentsMargins(8, 8, 8, 8);
    cardLayout->setSpacing(6);
    auto *body = new QWidget(card);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(6);
    cardLayout->addWidget(body);
    QObject::connect(card, &QGroupBox::toggled, body, &QWidget::setVisible);
    if (contentOut) {
        *contentOut = bodyLayout;
    }
    return card;
}

int fillInstalledModels(QComboBox *combo, const QJsonArray &models,
                        const QString &module, const QString &savedId) {
    // CC 2026-12-10 确认：下拉只列已下载的模型。没装的、跑不了的
    // （supported==false）一律不列——以前列出来还标“（未下载）”，
    // 用户选了才报错，是假可选。现在一个都没装就返回 0，页面显示
    // “未安装模型，去模型管理下载”的提示行。
    combo->clear();
    int count = 0;
    for (const QJsonValue &v : models) {
        const QJsonObject m = v.toObject();
        if (m.value(QStringLiteral("module")).toString() != module) {
            continue;
        }
        if (!m.value(QStringLiteral("supported")).toBool(true)) {
            continue;
        }
        if (!m.value(QStringLiteral("installed")).toBool()) {
            continue;
        }
        const QString label = QStringLiteral("%1（%2）")
                                  .arg(m.value(QStringLiteral("name")).toString(),
                                       m.value(QStringLiteral("remark")).toString());
        combo->addItem(label, m.value(QStringLiteral("id")).toString());
        ++count;
        if (m.value(QStringLiteral("id")).toString() == savedId) {
            combo->setCurrentIndex(combo->count() - 1);
        }
    }
    return count;
}

QWidget *makeModelHint(QWidget *parent, ActionButton **buttonOut) {
    auto *hint = new QWidget(parent);
    // 竖排：提示一行、按钮一行。横排时“未安装模型，去模型管理下载”
    // +“打开模型管理”两个都宽，280 像素卡片里按钮会被挤到卡片外面
    // （截图里只剩文字、按钮看不见）。
    auto *col = new QVBoxLayout(hint);
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(4);
    auto *text = new QLabel(QStringLiteral("未安装模型，去模型管理下载"), hint);
    text->setWordWrap(true);
    col->addWidget(text);
    auto *button = makeButton(nullptr, QStringLiteral("打开模型管理"),
                              QStringLiteral("打开模型管理弹窗，按功能下载模型。关了弹窗下载还在后台跑。"),
                              true, hint);
    col->addWidget(button, 0, Qt::AlignLeft);
    if (buttonOut) {
        *buttonOut = button;
    }
    hint->setVisible(false);
    return hint;
}

// ---- CompareViewer 的画布（无信号，只画图 + 接鼠标，状态归 viewer 管）
class CompareViewer::Canvas final : public QWidget {
public:
    explicit Canvas(CompareViewer *owner) : QWidget(owner), m_owner(owner) {
        setMinimumSize(480, 270);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    QPixmap source;
    QPixmap result;
    QString resultLabel = QStringLiteral("合成");
    int mode = CompareViewer::WipeCompare;
    double wipe = 0.5;
    bool clickable = false;
    bool wipeDragging = false;
    QList<QPoint> fgPoints;
    QList<QPoint> bgPoints;
    QSize imageSize;

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(20, 20, 24));
        const QPixmap &a = source;
        const QPixmap &b = result;
        auto fitRect = [](const QRect &area, const QSize &size) {
            if (size.isEmpty()) {
                return area;
            }
            const QSize fitted = size.scaled(area.size(), Qt::KeepAspectRatio);
            return QRect(area.center().x() - fitted.width() / 2,
                         area.center().y() - fitted.height() / 2,
                         fitted.width(), fitted.height());
        };
        auto drawLabel = [&](const QRect &area, const QString &text) {
            painter.setPen(QColor(240, 240, 240));
            painter.drawText(area.adjusted(8, 6, -8, -6),
                             Qt::AlignLeft | Qt::AlignTop, text);
        };
        if (a.isNull() && b.isNull()) {
            painter.setPen(QColor(180, 180, 180));
            painter.drawText(rect(), Qt::AlignCenter,
                             tr("还没有视频：先在导入页拖入视频"));
            return;
        }
        if (mode == CompareViewer::Dual) {
            const int gap = 4;
            const QRect left(0, 0, width() / 2 - gap / 2, height());
            const QRect right(width() / 2 + gap / 2, 0,
                              width() - width() / 2 - gap / 2, height());
            if (!a.isNull()) {
                const QRect area = fitRect(left, a.size());
                painter.drawPixmap(area, a.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                drawLabel(left, tr("1·A·原片"));
                drawPoints(painter, area);
            }
            if (!b.isNull()) {
                const QRect area = fitRect(right, b.size());
                painter.drawPixmap(area, b.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                drawLabel(right, tr("2·B·%1").arg(resultLabel));
            } else {
                painter.setPen(QColor(180, 180, 180));
                painter.drawText(right, Qt::AlignCenter, tr("还没有结果：先跑一遍"));
            }
            return;
        }
        // 单窗口：有结果看 B，没结果看 A。
        // A/B对比 / 擦除：左边 A、右边 B，中间一条竖线。
        const QPixmap &shown = (mode == CompareViewer::Single)
                                   ? (b.isNull() ? a : b)
                                   : a;
        if (shown.isNull()) {
            return;
        }
        const QRect area = fitRect(rect(), shown.size());
        painter.drawPixmap(area, shown.scaled(area.size(), Qt::KeepAspectRatio,
                                             Qt::SmoothTransformation));
        drawLabel(rect(), mode == CompareViewer::Single
                              ? (b.isNull() ? tr("A·原片") : tr("B·%1").arg(resultLabel))
                              : tr("A·原片"));
        drawPoints(painter, area);
        if (mode == CompareViewer::WipeCompare ||
            mode == CompareViewer::WipeErase) {
            if (!b.isNull()) {
                const int splitX = qRound(width() * wipe);
                painter.save();
                painter.setClipRect(QRect(splitX, 0, width() - splitX, height()));
                painter.drawPixmap(area, b.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                painter.restore();
                drawLabel(QRect(splitX, 0, width() - splitX, height()),
                          tr("B·%1").arg(resultLabel));
            } else {
                // 提示放画面上部：放正中间会和擦除手柄（↔，也在正中间）
                // 叠在一起，字被手柄盖住一半。
                painter.setPen(QColor(180, 180, 180));
                painter.drawText(QRect(0, height() / 4, width(), 30),
                                 Qt::AlignCenter,
                                 tr("还没有结果：先跑一遍，右边才能对比"));
            }
            // 竖线：画线归 PixelPaint::separator 管，页面不自己写 QPen 配方
            // （模板绘图门禁：本地画线配方构建失败）。
            const int splitX = qRound(width() * wipe);
            PixelPaint::separator(painter, QPointF(splitX, 0),
                                  QPointF(splitX, height()), QColor(80, 160, 255));
            PixelPaint::circleSurface(painter,
                                     QRectF(splitX - 11, height() / 2 - 11, 22, 22),
                                     QColor(80, 160, 255), QColor(80, 160, 255));
            painter.setPen(Qt::white);
            painter.drawText(QRectF(splitX - 11, height() / 2 - 11, 22, 22),
                             Qt::AlignCenter, QStringLiteral("↔"));
        }
    }

    void mousePressEvent(QMouseEvent *event) override {
        if (source.isNull() || imageSize.isEmpty()) {
            return;
        }
        const int splitX = qRound(width() * wipe);
        const bool nearDivider = qAbs(event->pos().x() - splitX) <= 12;
        if ((mode == CompareViewer::WipeCompare && nearDivider) ||
            mode == CompareViewer::WipeErase) {
            // 擦除：图上按住拖也能推竖线；A/B对比：只拖竖线手柄。
            wipeDragging = true;
            wipe = qBound(0.05, event->pos().x() / static_cast<double>(qMax(1, width())), 0.95);
            update();
            return;
        }
        if (!clickable) {
            return;
        }
        if (event->button() != Qt::LeftButton &&
            event->button() != Qt::RightButton) {
            return;
        }
        // B 那边（竖线右边）不打点：点要打在原片上。
        if ((mode == CompareViewer::WipeCompare ||
             mode == CompareViewer::WipeErase) &&
            event->pos().x() > splitX) {
            return;
        }
        const QRect area = displayedRect();
        if (area.isEmpty()) {
            return;
        }
        const QPoint p = event->pos() - area.topLeft();
        const int x = qBound(0, p.x() * imageSize.width() / qMax(1, area.width()),
                             imageSize.width() - 1);
        const int y = qBound(0, p.y() * imageSize.height() / qMax(1, area.height()),
                             imageSize.height() - 1);
        if (m_owner) {
            emit m_owner->pointClicked(QPoint(x, y), event->button() == Qt::LeftButton);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override {
        if (!wipeDragging) {
            return;
        }
        wipe = qBound(0.05, event->pos().x() / static_cast<double>(qMax(1, width())), 0.95);
        update();
    }

    void mouseReleaseEvent(QMouseEvent *) override { wipeDragging = false; }

private:
    QRect displayedRect() const {
        const QPixmap &pix = source;
        if (pix.isNull()) {
            return {};
        }
        const QSize fitted = pix.size().scaled(size(), Qt::KeepAspectRatio);
        return QRect((width() - fitted.width()) / 2, (height() - fitted.height()) / 2,
                     fitted.width(), fitted.height());
    }
    void drawPoints(QPainter &painter, const QRect &area) {
        if (imageSize.isEmpty() || area.isEmpty()) {
            return;
        }
        auto draw = [&](const QList<QPoint> &points, const QColor &color) {
            for (const QPoint &pt : points) {
                const int x = area.x() + pt.x() * area.width() / imageSize.width();
                const int y = area.y() + pt.y() * area.height() / imageSize.height();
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
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *bar = new QHBoxLayout();
    auto *modeSeg = new SegmentedControl(
        {tr("单窗口"), tr("双窗口"), tr("A/B对比"), tr("擦除")}, this);
    modeSeg->setCurrentIndex(m_mode);
    modeSeg->setToolTip(tr("单窗口：只看结果；双窗口：左右两个 Viewer，1·A 原片、2·B 结果；"
                           "A/B对比：一个窗口，左边原片、右边结果，中间竖线；"
                           "擦除：和 A/B对比一样，图上按住拖也能推竖线。"));
    connect(modeSeg, &SegmentedControl::activated, this, [this](int index) {
        setMode(index);
        emit modeChanged(index);
    });
    bar->addWidget(modeSeg);
    auto *viewSeg = new SegmentedControl(
        {tr("原片"), tr("前景"), tr("Alpha"), tr("合成")}, this);
    viewSeg->setCurrentIndex(0);
    viewSeg->setToolTip(tr("B 显示什么：原片 / 前景 / Alpha / 合成。没跑出结果时 B 显示“还没有结果”。"));
    connect(viewSeg, &SegmentedControl::activated, this, [this](int index) {
        m_view = index;
        emit viewChanged(index);
    });
    bar->addWidget(viewSeg);
    bar->addStretch();
    layout->addLayout(bar);
    m_canvas = new Canvas(this);
    layout->addWidget(m_canvas, 1);
}

void CompareViewer::setSourceImage(const QPixmap &pix) {
    m_canvas->source = pix;
    if (!pix.isNull() && m_canvas->imageSize.isEmpty()) {
        m_canvas->imageSize = pix.size();
    }
    m_canvas->update();
}
void CompareViewer::setResultImage(const QPixmap &pix, const QString &label) {
    m_canvas->result = pix;
    m_canvas->resultLabel = label.isEmpty() ? QStringLiteral("合成") : label;
    m_canvas->update();
}
void CompareViewer::setPreviewPixmap(const QPixmap &pix) { setSourceImage(pix); }
void CompareViewer::setImageSize(const QSize &size) { m_canvas->imageSize = size; }
void CompareViewer::setPoints(const QList<QPoint> &fg, const QList<QPoint> &bg) {
    m_canvas->fgPoints = fg;
    m_canvas->bgPoints = bg;
    m_canvas->update();
}
void CompareViewer::setClickable(bool clickable) { m_canvas->clickable = clickable; }
void CompareViewer::setMode(int mode) {
    m_mode = qBound(0, mode, 3);
    m_canvas->mode = m_mode;
    m_canvas->update();
}
void CompareViewer::setViewMode(int index) { m_view = qBound(0, index, 3); }
void CompareViewer::setFrameText(const QString &) {}

// ---- TimelineBar
TimelineBar::TimelineBar(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *row = new QHBoxLayout();
    m_playButton = PageShared::makeButton(&m_playAction, tr("播放"),
                                          tr("按帧率播放预览（只看效果，不导出）。"), true, this);
    row->addWidget(m_playButton);
    m_slider = new QSlider(Qt::Horizontal, this);
    m_slider->setRange(0, 0);
    m_slider->setToolTip(tr("拖动切帧：预览图跟着换到那帧。"));
    row->addWidget(m_slider, 1);
    m_frameLabel = new QLabel(tr("000000 / 000000"), this);
    row->addWidget(m_frameLabel);
    layout->addLayout(row);
    m_thumbs = new QWidget(this);
    auto *thumbLayout = new QHBoxLayout(m_thumbs);
    thumbLayout->setContentsMargins(0, 0, 0, 0);
    thumbLayout->setSpacing(4);
    layout->addWidget(m_thumbs);
    m_timer = new QTimer(this);
    connect(m_playButton, &ActionButton::clicked, this, &TimelineBar::onPlayToggled);
    connect(m_slider, &QSlider::valueChanged, this, &TimelineBar::onSliderChanged);
    connect(m_timer, &QTimer::timeout, this, &TimelineBar::onTick);
}

void TimelineBar::setFrames(int totalFrames, const QString &frameDir, double fps) {
    m_total = qMax(0, totalFrames);
    m_fps = fps > 0 ? fps : 25.0;
    m_slider->setRange(0, qMax(0, m_total - 1));
    setFrame(qMin(m_frame, qMax(0, m_total - 1)));
    // 帧缩略图：帧文件夹里均匀取最多 10 帧；没有帧文件夹就不画假缩略图。
    auto *thumbLayout = qobject_cast<QHBoxLayout *>(m_thumbs->layout());
    QLayoutItem *item = nullptr;
    while ((item = thumbLayout->takeAt(0)) != nullptr) {
        delete item->widget();
        delete item;
    }
    if (frameDir.isEmpty() || m_total <= 0) {
        auto *tip = new QLabel(tr("没有帧缩略图：先导入视频"), m_thumbs);
        thumbLayout->addWidget(tip);
        thumbLayout->addStretch();
        return;
    }
    const int count = qMin(10, m_total);
    for (int i = 0; i < count; ++i) {
        const int frame = count == 1 ? 0 : i * (m_total - 1) / (count - 1);
        // 注意：QString::arg() 只认 %1 这类占位，不认 %04d，这里直接替换。
        QString name = QStringLiteral("frame_%04d.png");
        name.replace(QStringLiteral("%04d"),
                     QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
        const QPixmap pix(QDir(frameDir).filePath(name));
        auto *thumb = new QLabel(m_thumbs);
        if (!pix.isNull()) {
            thumb->setPixmap(pix.scaled(72, 40, Qt::KeepAspectRatio,
                                        Qt::SmoothTransformation));
        } else {
            thumb->setText(QString::number(frame));
        }
        thumb->setToolTip(tr("第 %1 帧").arg(frame));
        thumbLayout->addWidget(thumb);
    }
    thumbLayout->addStretch();
}

void TimelineBar::setFrame(int frame) {
    m_frame = qBound(0, frame, qMax(0, m_total - 1));
    const QSignalBlocker block(m_slider);
    m_slider->setValue(m_frame);
    m_frameLabel->setText(QStringLiteral("%1 / %2")
                              .arg(m_frame, 6, 10, QLatin1Char('0'))
                              .arg(qMax(0, m_total), 6, 10, QLatin1Char('0')));
}

void TimelineBar::onPlayToggled() {
    if (m_total <= 1) {
        return;  // 没帧可播，别假装在播
    }
    m_playing = !m_playing;
    m_playAction->setText(m_playing ? tr("暂停") : tr("播放"));
    if (m_playing) {
        if (m_frame >= m_total - 1) {
            setFrame(0);
        }
        m_timer->start(qMax(16, static_cast<int>(1000.0 / m_fps)));
    } else {
        m_timer->stop();
    }
}

void TimelineBar::onSliderChanged(int value) {
    m_frame = value;
    m_frameLabel->setText(QStringLiteral("%1 / %2")
                              .arg(m_frame, 6, 10, QLatin1Char('0'))
                              .arg(qMax(0, m_total), 6, 10, QLatin1Char('0')));
    emit frameChanged(value);
}

void TimelineBar::onTick() {
    if (m_frame + 1 >= m_total) {
        m_playing = false;
        m_timer->stop();
        m_playAction->setText(tr("播放"));
        return;
    }
    setFrame(m_frame + 1);
    emit frameChanged(m_frame);
}

}  // namespace PageShared
