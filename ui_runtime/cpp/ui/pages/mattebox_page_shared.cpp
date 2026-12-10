// MatteBox 页面共享实现：5 个页共用的助手函数 + 可点预览图。
// 原来 mattebox_pages.cpp / mattebox_pages_matte.cpp 各抄了一份助手函数
//（第二份带 2 后缀）；现在只留一份，5 个页都调 PageShared:: 里的。

#include "mattebox_page_shared.h"
#include "mattebox_page_thumb_strip.h"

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
#include <QPushButton>
#include <QSize>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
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
    // 控件横向不撑宽面板：下拉/数值框的最小宽度是按最长条目算的
    // （如“1080p 画质（默认推荐）”），会把 280px 的参数面板撑宽，
    // 右侧的数值/开关就被滚动区裁掉。让控件在行里撑满剩余空间，
    // 窄了只截断自己的文字，不把整张卡撑出去。
    control->setSizePolicy(QSizePolicy::Ignored,
                           control->sizePolicy().verticalPolicy());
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

// 滑杆参数行：中文标签左、QSlider 中间撑满、数值右对齐（参考图样式）。
QHBoxLayout *makeSliderRow(const QString &label, int min, int max, int step,
                           int value, const QString &unit, const QString &tooltip,
                           QSlider **out, QLabel **valueOut,
                           const std::function<QString(int)> &format) {
    auto *row = new QHBoxLayout();
    row->setSpacing(8);
    auto *text = new QLabel(label);
    text->setToolTip(tooltip);
    row->addWidget(text);
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(min, max);
    slider->setSingleStep(step);
    slider->setValue(value);
    slider->setToolTip(tooltip);
    // 蓝色轨道 + 白色圆手柄（参考图样式）；置灰时轨道和手柄一起变暗。
    slider->setStyleSheet(QStringLiteral(
        "QSlider::groove:horizontal { height: 4px; background: #3a3f44; border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: #2f7de1; border-radius: 2px; }"
        "QSlider::add-page:horizontal { background: #3a3f44; border-radius: 2px; }"
        "QSlider::handle:horizontal { width: 16px; height: 16px; margin: -6px 0; "
        "background: #ffffff; border: 1px solid #999999; border-radius: 8px; }"
        "QSlider::handle:horizontal:disabled { background: #777777; }"
        "QSlider::sub-page:horizontal:disabled { background: #555555; }"));
    row->addWidget(slider, 1);
    auto *valueLabel = new QLabel();
    valueLabel->setToolTip(tooltip);
    valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    valueLabel->setMinimumWidth(44);
    auto refresh = [valueLabel, unit, format](int v) {
        valueLabel->setText(format ? format(v)
                                   : QStringLiteral("%1%2").arg(v).arg(unit));
    };
    refresh(value);
    QObject::connect(slider, &QSlider::valueChanged, valueLabel, refresh);
    row->addWidget(valueLabel);
    if (out) {
        *out = slider;
    }
    if (valueOut) {
        *valueOut = valueLabel;
    }
    return row;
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
    bool showLabels = true;   // A/B 角标：齿轮按钮可以隐藏
    int zoomPercent = 0;      // 0 = 适应；否则 25 / 50 / 100 / 200
    QList<QPoint> fgPoints;
    QList<QPoint> bgPoints;
    QSize imageSize;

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
        painter.fillRect(rect(), QColor(20, 20, 24));
        const QPixmap &a = source;
        const QPixmap &b = result;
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
                const QRect area = displayRectIn(left, a);
                painter.drawPixmap(area, a.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                drawPoints(painter, area);
                if (showLabels) {
                    drawPill(painter, area, tr("1·A·原片"), true);
                }
            }
            if (!b.isNull()) {
                const QRect area = displayRectIn(right, b);
                drawChecker(painter, area);
                painter.drawPixmap(area, b.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                if (showLabels) {
                    drawPill(painter, area, tr("2·B·%1").arg(bLabelText()), false);
                }
            } else {
                // B 缺结果：只把右边那格填暗 + 底部小 pill，不盖 A。
                painter.fillRect(right, QColor(16, 16, 18));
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
                if (showLabels) {
                    drawPill(painter, area, tr("B：%1").arg(bLabelText()), false);
                }
            } else {
                const QRect area = displayRect(a);
                painter.drawPixmap(area, a.scaled(area.size(), Qt::KeepAspectRatio,
                                                 Qt::SmoothTransformation));
                drawPoints(painter, area);
                if (showLabels) {
                    drawPill(painter, area, tr("A：原片"), true);
                    // “还没有结果”只放底部小 pill，绝不居中盖在画面上。
                    drawPill(painter, area, tr("还没有结果：先跑一遍"), true, true);
                }
            }
            return;
        }
        if (a.isNull()) {
            return;
        }
        const QRect area = displayRect(a);
        painter.drawPixmap(area, a.scaled(area.size(), Qt::KeepAspectRatio,
                                         Qt::SmoothTransformation));
        drawPoints(painter, area);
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
                painter.fillRect(bRegion, QColor(16, 16, 18));
                painter.setPen(QColor(235, 235, 235));
                QFont font = painter.font();
                font.setPixelSize(15);
                painter.setFont(font);
                painter.drawText(bRegion, Qt::AlignCenter,
                                 tr("还没有结果：先跑一遍，右边才能对比"));
            }
        }
        // 竖线 2px 浅蓝白 + 44px 圆形手柄（深色半透明底、白边、白 ↔）。
        painter.save();
        painter.setPen(QPen(QColor(150, 200, 255), 2));
        painter.drawLine(splitX, 0, splitX, height());
        painter.restore();
        const QRectF handle(splitX - 22, height() / 2 - 22, 44, 44);
        painter.save();
        painter.setPen(QPen(Qt::white, 2));
        painter.setBrush(QColor(0, 0, 0, 160));
        painter.drawEllipse(handle);
        painter.setPen(Qt::white);
        QFont handleFont = painter.font();
        handleFont.setPixelSize(20);
        painter.setFont(handleFont);
        painter.drawText(handle.toRect(), Qt::AlignCenter, QStringLiteral("↔"));
        painter.restore();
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
    // B 角标文字：Alpha 视图显示“Alpha 蒙版”，和参考图一致。
    QString bLabelText() const {
        return resultLabel == QStringLiteral("Alpha")
                   ? QStringLiteral("Alpha 蒙版")
                   : resultLabel;
    }
    // 图片在给定区域里的显示矩形：适应 = 等比撑满区域；
    // 固定缩放 = 按原图尺寸 × 百分比，居中（超出区域就裁掉）。
    QRect displayRectIn(const QRect &bounds, const QPixmap &pix) const {
        if (pix.isNull() || bounds.isEmpty()) {
            return {};
        }
        if (zoomPercent > 0) {
            const QSize scaled(pix.width() * zoomPercent / 100,
                               pix.height() * zoomPercent / 100);
            return QRect(bounds.center().x() - scaled.width() / 2,
                         bounds.center().y() - scaled.height() / 2,
                         scaled.width(), scaled.height());
        }
        const QSize fitted = pix.size().scaled(bounds.size(), Qt::KeepAspectRatio);
        return QRect(bounds.center().x() - fitted.width() / 2,
                     bounds.center().y() - fitted.height() / 2,
                     fitted.width(), fitted.height());
    }
    QRect displayRect(const QPixmap &pix) const {
        return displayRectIn(rect(), pix);
    }
    // 棋盘格底（B 是 Alpha/合成时用，透的地方能看出来）。
    void drawChecker(QPainter &painter, const QRect &area) {
        if (area.isEmpty()) {
            return;
        }
        painter.save();
        painter.setClipRect(area);
        const int tile = 24;
        const QColor light(66, 66, 66), dark(42, 42, 42);
        for (int y = area.top(); y <= area.bottom(); y += tile) {
            for (int x = area.left(); x <= area.right(); x += tile) {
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
        const int w = fm.horizontalAdvance(text) + 18;
        const int h = 28;
        int x;
        if (centred) {
            x = area.center().x() - w / 2;
        } else if (left) {
            x = area.left() + 8;
        } else {
            x = area.right() - 8 - w;
        }
        const int y = area.bottom() - 8 - h;
        painter.save();
        painter.setPen(QPen(QColor(255, 255, 255, 70), 1));
        painter.setBrush(QColor(0, 0, 0, 175));
        painter.drawRoundedRect(QRect(x, y, w, h), 6, 6);
        painter.setPen(Qt::white);
        painter.drawText(QRect(x, y, w, h), Qt::AlignCenter, text);
        painter.restore();
    }
    QRect displayedRect() const {
        return displayRect(source);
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
    bar->setSpacing(6);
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
    bar->addStretch();
    // 右：缩放组（− / 百分比 / 放大镜 / 适应 / 1:1 / 齿轮）。
    // 工具条长在查看器内部：所有页面共用这一个实现，不各写一份。
    const QString zoomStyle = QStringLiteral(
        "QPushButton { background: #2c2c30; color: #e8e8e8; border: 1px solid #444444; "
        "border-radius: 6px; padding: 4px 10px; min-height: 22px; }"
        "QPushButton:hover { background: #3a3a40; }"
        "QPushButton:checked { background: #2f7de1; color: white; }");
    auto zoomButton = [&](const QString &text, const QString &tooltip) {
        auto *button = new QPushButton(text, this);
        button->setStyleSheet(zoomStyle);
        button->setToolTip(tooltip);
        bar->addWidget(button);
        return button;
    };
    auto *zoomOut = zoomButton(tr("−"), tr("缩小：200% → 100% → 50% → 25%。"));
    connect(zoomOut, &QPushButton::clicked, this, [this] {
        const int cur = m_canvas->effectiveZoomPercent();
        int target = 25;
        for (const int level : {25, 50, 100, 200}) {
            if (level < cur) {
                target = level;
            }
        }
        setZoomPercent(target);
    });
    m_zoomLabelButton = zoomButton(tr("适应"), tr("当前缩放：点一下放大一档（25% → 50% → 100% → 200% → 适应）。"));
    connect(m_zoomLabelButton, &QPushButton::clicked, this, [this] {
        const int cur = m_canvas->effectiveZoomPercent();
        for (const int level : {25, 50, 100, 200}) {
            if (level > cur) {
                setZoomPercent(level);
                return;
            }
        }
        setZoomPercent(0);  // 已到 200%，回到适应
    });
    auto *zoomIn = zoomButton(tr("🔍"), tr("放大镜：100% / 适应之间切换。"));
    connect(zoomIn, &QPushButton::clicked, this, [this] {
        setZoomPercent(m_canvas->zoomPercent == 100 ? 0 : 100);
    });
    auto *fitButton = zoomButton(tr("适应"), tr("适应：整张图放进窗口。"));
    connect(fitButton, &QPushButton::clicked, this, [this] { setZoomPercent(0); });
    auto *oneToOne = zoomButton(tr("1:1"), tr("1:1：按原图 100% 显示。"));
    connect(oneToOne, &QPushButton::clicked, this, [this] { setZoomPercent(100); });
    auto *labelsButton = zoomButton(tr("⚙"), tr("显示 / 隐藏 A/B 角标。"));
    labelsButton->setCheckable(true);
    labelsButton->setChecked(true);
    connect(labelsButton, &QPushButton::toggled, this, [this](bool checked) {
        m_canvas->showLabels = checked;
        m_canvas->update();
    });
    layout->addLayout(bar);
    m_canvas = new Canvas(this);
    layout->addWidget(m_canvas, 1);
    updateZoomLabel();
}

void CompareViewer::setZoomPercent(int percent) {
    m_canvas->zoomPercent = percent;
    m_canvas->update();
    updateZoomLabel();
}

void CompareViewer::updateZoomLabel() {
    if (!m_zoomLabelButton || !m_canvas) {
        return;
    }
    const int percent = m_canvas->effectiveZoomPercent();
    m_zoomLabelButton->setText(percent <= 0 ? tr("适应")
                                            : QStringLiteral("%1%").arg(percent));
}

void CompareViewer::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    updateZoomLabel();
}

void CompareViewer::setSourceImage(const QPixmap &pix) {
    m_canvas->source = pix;
    if (!pix.isNull() && m_canvas->imageSize.isEmpty()) {
        m_canvas->imageSize = pix.size();
    }
    m_canvas->update();
    updateZoomLabel();  // 有图后“适应”按实际比例显示百分比（如 91%）
}
void CompareViewer::setResultImage(const QPixmap &pix, const QString &label) {
    m_canvas->result = pix;
    m_canvas->resultLabel = label.isEmpty() ? QStringLiteral("合成") : label;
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
    m_canvas->update();
}
void CompareViewer::setFrameText(const QString &) {}

// ---- TimelineBar：两行时间轴（参考图样式）。
// 第一行：上一帧 / 播放 / 下一帧 + 帧号 + 帧率 + 时间码 + 播放头帧号；
// 第二行：大运输按钮（跳到开头 / 上一帧 / 播放 / 下一帧 / 跳到结尾）+ 缩略图条。
TimelineBar::TimelineBar(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    auto *row1 = new QHBoxLayout();
    row1->setSpacing(6);
    auto *prevButton = makeTransportButton(tr("⏮"), tr("上一帧"));
    connect(prevButton, &QToolButton::clicked, this, [this] { onStepFrame(-1); });
    row1->addWidget(prevButton);
    m_playButton = makeTransportButton(tr("▶"), tr("播放 / 暂停"));
    connect(m_playButton, &QToolButton::clicked, this, &TimelineBar::onPlayToggled);
    row1->addWidget(m_playButton);
    auto *nextButton = makeTransportButton(tr("⏭"), tr("下一帧"));
    connect(nextButton, &QToolButton::clicked, this, [this] { onStepFrame(1); });
    row1->addWidget(nextButton);
    m_frameLabel = new QLabel(tr("帧：000000 / 000000"), this);
    row1->addWidget(m_frameLabel);
    m_fpsLabel = new QLabel(tr("25fps"), this);
    row1->addWidget(m_fpsLabel);
    m_timecodeLabel = new QLabel(tr("00:00:00:00"), this);
    row1->addWidget(m_timecodeLabel);
    row1->addStretch();
    m_markerLabel = new QLabel(QStringLiteral("0"), this);
    m_markerLabel->setAlignment(Qt::AlignCenter);
    m_markerLabel->setStyleSheet(QStringLiteral(
        "QLabel { background: #2f7de1; color: white; border-radius: 4px; "
        "padding: 2px 8px; }"));
    row1->addWidget(m_markerLabel);
    layout->addLayout(row1);

    auto *row2 = new QHBoxLayout();
    row2->setSpacing(6);
    auto *toStart = makeTransportButton(tr("|◀"), tr("跳到开头"), 40);
    connect(toStart, &QToolButton::clicked, this, &TimelineBar::onJumpToStart);
    row2->addWidget(toStart);
    auto *stepBack = makeTransportButton(tr("◀"), tr("上一帧"), 40);
    connect(stepBack, &QToolButton::clicked, this, [this] { onStepFrame(-1); });
    row2->addWidget(stepBack);
    m_playButtonBig = makeTransportButton(tr("▶"), tr("播放 / 暂停"), 40);
    connect(m_playButtonBig, &QToolButton::clicked, this, &TimelineBar::onPlayToggled);
    row2->addWidget(m_playButtonBig);
    auto *stepForward = makeTransportButton(tr("▶"), tr("下一帧"), 40);
    connect(stepForward, &QToolButton::clicked, this, [this] { onStepFrame(1); });
    row2->addWidget(stepForward);
    auto *toEnd = makeTransportButton(tr("▶|"), tr("跳到结尾"), 40);
    connect(toEnd, &QToolButton::clicked, this, &TimelineBar::onJumpToEnd);
    row2->addWidget(toEnd);
    m_strip = new ThumbStrip(this);
    connect(m_strip, &ThumbStrip::frameSelected, this, &TimelineBar::onThumbSelected);
    row2->addWidget(m_strip, 1);
    layout->addLayout(row2);

    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &TimelineBar::onTick);
    updateLabels();
    updatePlayButtons();
}

QToolButton *TimelineBar::makeTransportButton(const QString &text,
                                              const QString &tooltip,
                                              int minHeight) {
    auto *button = new QToolButton(this);
    button->setText(text);
    button->setToolTip(tooltip);
    button->setMinimumHeight(minHeight > 0 ? minHeight : 28);
    button->setMinimumWidth(minHeight > 0 ? 52 : 34);
    button->setStyleSheet(QStringLiteral(
        "QToolButton { background: #2c2c30; color: #e8e8e8; border: 1px solid #444444; "
        "border-radius: 6px; font-size: 15px; padding: 2px 8px; }"
        "QToolButton:hover { background: #3a3a40; }"
        "QToolButton:pressed { background: #2f7de1; }"));
    return button;
}

void TimelineBar::updateLabels() {
    m_frameLabel->setText(QStringLiteral("帧：%1 / %2")
                              .arg(m_frame, 6, 10, QLatin1Char('0'))
                              .arg(qMax(0, m_total), 6, 10, QLatin1Char('0')));
    const int fpsInt = qMax(1, qRound(m_fps));
    m_fpsLabel->setText(m_fps == fpsInt
                            ? QStringLiteral("%1fps").arg(fpsInt)
                            : QStringLiteral("%1fps").arg(m_fps, 0, 'f', 2));
    // 时间码 HH:MM:SS:FF（FF 是帧号对帧率取余）。
    const int totalSeconds = static_cast<int>(m_frame / m_fps);
    const int hh = totalSeconds / 3600;
    const int mm = (totalSeconds % 3600) / 60;
    const int ss = totalSeconds % 60;
    const int ff = m_frame % fpsInt;
    m_timecodeLabel->setText(QStringLiteral("%1:%2:%3:%4")
                                 .arg(hh, 2, 10, QLatin1Char('0'))
                                 .arg(mm, 2, 10, QLatin1Char('0'))
                                 .arg(ss, 2, 10, QLatin1Char('0'))
                                 .arg(ff, 2, 10, QLatin1Char('0')));
    m_markerLabel->setText(QString::number(m_frame));
}

void TimelineBar::updatePlayButtons() {
    const QString text = m_playing ? tr("❚❚") : tr("▶");
    m_playButton->setText(text);
    m_playButtonBig->setText(text);
}

void TimelineBar::setFrames(int totalFrames, const QString &frameDir, double fps) {
    m_total = qMax(0, totalFrames);
    m_fps = fps > 0 ? fps : 25.0;
    setFrame(qMin(m_frame, qMax(0, m_total - 1)));
    // 帧缩略图：帧文件夹里均匀取最多 10 帧；没有帧文件夹就不画假缩略图。
    QList<int> frames;
    QList<QPixmap> pixmaps;
    if (!frameDir.isEmpty() && m_total > 0) {
        const int count = qMin(10, m_total);
        for (int i = 0; i < count; ++i) {
            const int frame = count == 1 ? 0 : i * (m_total - 1) / (count - 1);
            // 注意：QString::arg() 只认 %1 这类占位，不认 %04d，这里直接替换。
            QString name = QStringLiteral("frame_%04d.png");
            name.replace(QStringLiteral("%04d"),
                         QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
            const QPixmap pix(QDir(frameDir).filePath(name));
            frames.append(frame);
            pixmaps.append(pix.isNull()
                               ? QPixmap()
                               : pix.scaled(72, 40, Qt::KeepAspectRatioByExpanding,
                                            Qt::SmoothTransformation));
        }
    }
    m_strip->setThumbs(frames, pixmaps);
    updateLabels();
}

void TimelineBar::setFrame(int frame) {
    m_frame = qBound(0, frame, qMax(0, m_total - 1));
    updateLabels();
    if (m_strip) {
        m_strip->setCurrentFrame(m_frame);
    }
}

void TimelineBar::onPlayToggled() {
    if (m_total <= 1) {
        return;  // 没帧可播，别假装在播
    }
    m_playing = !m_playing;
    updatePlayButtons();
    if (m_playing) {
        if (m_frame >= m_total - 1) {
            setFrame(0);
        }
        m_timer->start(qMax(16, static_cast<int>(1000.0 / m_fps)));
    } else {
        m_timer->stop();
    }
}

void TimelineBar::onStepFrame(int delta) {
    if (m_total <= 0) {
        return;
    }
    setFrame(m_frame + delta);
    emit frameChanged(m_frame);
}

void TimelineBar::onJumpToStart() {
    if (m_total <= 0) {
        return;
    }
    setFrame(0);
    emit frameChanged(m_frame);
}

void TimelineBar::onJumpToEnd() {
    if (m_total <= 0) {
        return;
    }
    setFrame(m_total - 1);
    emit frameChanged(m_frame);
}

void TimelineBar::onThumbSelected(int frame) {
    setFrame(frame);
    emit frameChanged(m_frame);
}

void TimelineBar::onTick() {
    if (m_frame + 1 >= m_total) {
        m_playing = false;
        m_timer->stop();
        updatePlayButtons();
        return;
    }
    setFrame(m_frame + 1);
    emit frameChanged(m_frame);
}

}  // namespace PageShared
