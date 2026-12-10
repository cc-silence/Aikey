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
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QColor>
#include <QList>
#include <QMimeData>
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
#include <QSpinBox>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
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
    // 第 3 轮：行上下各留 6 像素呼吸，别贴着上一行。
    row->setContentsMargins(0, 6, 0, 6);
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
    // 第 3 轮（CC 2026-12-10）：参考图的卡片很宽松，咱们的又死板又挤。
    // 卡内边距 20/16、卡身行距 16，卡和卡之间由页面里的 right 布局
    // 间距定（抠像页 16）。以前是 8/6，字都贴着卡边。
    cardLayout->setContentsMargins(20, 16, 20, 20);
    cardLayout->setSpacing(12);
    auto *body = new QWidget(card);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(16);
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

// 滑杆参数行（第 3 轮重排，参考图样式）：一行两段式——
// 上行：中文标签左、当前值右对齐；中间：细滑条通栏；下行：
// 最小值左、最大值右的小灰字。以前是标签+滑条+数值挤在一行，
// 又矮又挤，参考图是一行占两行高、很透气。
// 返回 QLayout*（不再是 QHBoxLayout*）：外层是 QVBoxLayout，
// 调用方只管 addLayout，不用管里面是横是竖。
QLayout *makeSliderRow(const QString &label, int min, int max, int step,
                       int value, const QString &unit, const QString &tooltip,
                       QSlider **out, QLabel **valueOut,
                       const std::function<QString(int)> &format) {
    auto *column = new QVBoxLayout();
    column->setContentsMargins(0, 8, 0, 8);
    column->setSpacing(4);
    auto *topRow = new QHBoxLayout();
    topRow->setContentsMargins(0, 0, 0, 0);
    auto *text = new QLabel(label);
    text->setToolTip(tooltip);
    topRow->addWidget(text);
    topRow->addStretch();
    auto *valueLabel = new QLabel();
    valueLabel->setToolTip(tooltip);
    valueLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto refresh = [valueLabel, unit, format](int v) {
        valueLabel->setText(format ? format(v)
                                   : QStringLiteral("%1%2").arg(v).arg(unit));
    };
    refresh(value);
    topRow->addWidget(valueLabel);
    column->addLayout(topRow);
    auto *slider = new QSlider(Qt::Horizontal);
    slider->setRange(min, max);
    slider->setSingleStep(step);
    slider->setValue(value);
    slider->setToolTip(tooltip);
    // 细轨道（3px）+ 蓝色已填部分 + 白色圆手柄（参考图样式）；
    // 置灰时轨道和手柄一起变暗。
    slider->setStyleSheet(QStringLiteral(
        "QSlider::groove:horizontal { height: 3px; background: #3a3f44; border-radius: 2px; }"
        "QSlider::sub-page:horizontal { background: #2f7de1; border-radius: 2px; }"
        "QSlider::add-page:horizontal { background: #3a3f44; border-radius: 2px; }"
        "QSlider::handle:horizontal { width: 18px; height: 18px; margin: -8px 0; "
        "background: #ffffff; border: 1px solid #999999; border-radius: 9px; }"
        "QSlider::handle:horizontal:disabled { background: #777777; }"
        "QSlider::sub-page:horizontal:disabled { background: #555555; }"));
    QObject::connect(slider, &QSlider::valueChanged, valueLabel, refresh);
    column->addWidget(slider);
    // 下行最小/最大值小字（参考图样式）：最小值左、最大值右。
    auto *minMaxRow = new QHBoxLayout();
    minMaxRow->setContentsMargins(0, 0, 0, 0);
    auto *minLabel = new QLabel(format ? format(min)
                                       : QStringLiteral("%1%2").arg(min).arg(unit));
    auto *maxLabel = new QLabel(format ? format(max)
                                       : QStringLiteral("%1%2").arg(max).arg(unit));
    for (auto *edge : {minLabel, maxLabel}) {
        edge->setStyleSheet(QStringLiteral("QLabel { color: #9a9a9a; font-size: 11px; }"));
        edge->setToolTip(tooltip);
    }
    maxLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    minMaxRow->addWidget(minLabel);
    minMaxRow->addStretch();
    minMaxRow->addWidget(maxLabel);
    column->addLayout(minMaxRow);
    if (out) {
        *out = slider;
    }
    if (valueOut) {
        *valueOut = valueLabel;
    }
    return column;
}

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
    // 顶栏本身也接拖放（点在模式切换条和缩放组之间的空地方时）：
    // 画布那块由 Canvas 自己接，这里接顶栏这条。
    setAcceptDrops(true);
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
    // 第 3 轮：放大镜按钮拿掉了（和 1:1 / 适应重复）；缩放组只留
    // − / 百分比 / 适应 / 1:1 / 设置（齿轮）。
    auto *fitButton = zoomButton(tr("适应"), tr("适应：整张图放进窗口。"));
    connect(fitButton, &QPushButton::clicked, this, [this] { setZoomPercent(0); });
    auto *oneToOne = zoomButton(tr("1:1"), tr("1:1：按原图 100% 显示。"));
    connect(oneToOne, &QPushButton::clicked, this, [this] { setZoomPercent(100); });
    auto *labelsButton = zoomButton(tr("⚙"), tr("设置：显示 / 隐藏 A/B 角标。"));
    labelsButton->setCheckable(true);
    labelsButton->setChecked(true);
    connect(labelsButton, &QPushButton::toggled, this, [this](bool checked) {
        m_canvas->showLabels = checked;
        m_canvas->update();
    });
    // 导出日志（第 3 轮：从单独的工具栏行搬到顶栏最右，缩放组后面，
    // 不再自己占一行）。默认隐藏，只有抠像页开它；别的页导出日志
    // 还在各自工具栏里。
    m_exportLogButton = new QPushButton(tr("导出日志"), this);
    m_exportLogButton->setStyleSheet(zoomStyle);
    m_exportLogButton->setToolTip(tr("导出这个窗口的出错日志（只导错的，成功的日志不导）。"
                                     "一条出错日志都没有时提示，不导空文件。"));
    m_exportLogButton->setVisible(false);
    connect(m_exportLogButton, &QPushButton::clicked, this,
            [this] { emit exportLogClicked(); });
    bar->addWidget(m_exportLogButton);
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
    if (m_canvas->source.isNull()) {
        m_zoomLabelButton->setText(QStringLiteral("—"));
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
    m_canvas->update();
}

// 预览切换条只在抠像页显示：别的页（导入/粗选/精修/导出）不动。
void CompareViewer::setPreviewSwitchVisible(bool visible) {
    if (m_viewSeg) {
        m_viewSeg->setVisible(visible);
    }
}

void CompareViewer::setExportLogVisible(bool visible) {
    if (m_exportLogButton) {
        m_exportLogButton->setVisible(visible);
    }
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

// ---- TimelineBar：Fusion 风格时间轴（第 3 轮重做）。
// 上行：刻度尺（帧号 + 播放头 + 入/出范围，点一下定位，拖入/出点改范围）；
// 下行左：入点 / 出点数字框 + 帧号 / 帧率 / 时间码；
// 下行右：运输按钮（只有一套：跳到范围开头 / 上一帧 / 播放 / 下一帧 /
// 跳到范围结尾 / 循环），再往右是绿色主按钮（开始抠像 / 暂停 / 继续 /
// 取消）。缩略图条已删（CC：缩略图没用，这是抠像不是剪辑）。
// 刻度尺是 .cpp 里的局部类，不走 moc：不用信号，用回调，
// TimelineBar 在构造时把回调接上。
class TimelineRuler final : public QWidget {
public:
    explicit TimelineRuler(QWidget *parent = nullptr) : QWidget(parent) {
        setMinimumHeight(30);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMouseTracking(true);
    }
    void setValues(int total, int frame, int inFrame, int outFrame) {
        m_total = qMax(0, total);
        m_frame = frame;
        m_in = inFrame;
        m_out = outFrame;
        update();
    }
    std::function<void(int)> onSeek;
    std::function<void(int, int)> onRange;

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(26, 26, 30));
        if (m_total <= 0) {
            painter.setPen(QColor(140, 140, 140));
            painter.drawText(rect(), Qt::AlignCenter, tr("没有帧"));
            return;
        }
        const int w = width();
        const int h = height();
        auto frameToX = [this, w](int frame) {
            if (m_total <= 1) {
                return 0;
            }
            return qRound(frame * (w - 1.0) / (m_total - 1));
        };
        // 范围底色：入/出点之间浅蓝，之外暗灰。
        const int inX = frameToX(qBound(0, m_in, m_total - 1));
        const int outX = frameToX(qBound(0, m_out, m_total - 1));
        painter.fillRect(QRect(inX, 0, outX - inX + 1, h),
                         QColor(47, 125, 225, 60));
        // 刻度：帧号每隔一段标一个，间距按宽度自适应（约 70 像素一个号）。
        int step = 1;
        for (const int cand : {1, 5, 10, 25, 50, 100, 250, 500}) {
            if (m_total / cand * 70 <= w || cand == 500) {
                step = cand;
                break;
            }
        }
        painter.setPen(QColor(150, 150, 150));
        QFont font = painter.font();
        font.setPixelSize(11);
        painter.setFont(font);
        for (int f = 0; f < m_total; f += step) {
            const int x = frameToX(f);
            painter.drawLine(x, h - 8, x, h);
            painter.drawText(QRect(x + 3, 2, 60, 14), Qt::AlignLeft | Qt::AlignTop,
                             QString::number(f));
        }
        // 入/出点手柄：两条竖线 + 小三角。
        painter.setPen(QPen(QColor(47, 125, 225), 2));
        painter.drawLine(inX, 0, inX, h);
        painter.drawLine(outX, 0, outX, h);
        // 播放头：蓝色竖线 + 顶部帧号。
        const int px = frameToX(qBound(0, m_frame, m_total - 1));
        painter.setPen(QPen(QColor(80, 160, 255), 2));
        painter.drawLine(px, 0, px, h);
        painter.setPen(Qt::white);
        painter.drawText(QRect(qBound(0, px - 24, w - 48), 2, 48, 14),
                         Qt::AlignCenter, QString::number(m_frame));
    }
    void mousePressEvent(QMouseEvent *event) override {
        if (m_total <= 1) {
            return;
        }
        const int w = width();
        auto xToFrame = [this, w](int x) {
            return qBound(0, qRound(x * (m_total - 1.0) / qMax(1, w - 1)),
                          m_total - 1);
        };
        auto frameToX = [this, w](int frame) {
            return qRound(frame * (w - 1.0) / (m_total - 1));
        };
        const int x = event->pos().x();
        if (qAbs(x - frameToX(m_in)) <= 6) {
            m_drag = 1;  // 拖入点
        } else if (qAbs(x - frameToX(m_out)) <= 6) {
            m_drag = 2;  // 拖出点
        } else {
            m_drag = 3;  // 点播：定位播放头，按住拖继续定位
            if (onSeek) {
                onSeek(xToFrame(x));
            }
        }
    }
    void mouseMoveEvent(QMouseEvent *event) override {
        if (m_total <= 1 || m_drag == 0) {
            return;
        }
        const int w = width();
        const int frame = qBound(
            0, qRound(event->pos().x() * (m_total - 1.0) / qMax(1, w - 1)),
            m_total - 1);
        if (m_drag == 1) {
            m_in = qMin(frame, m_out);
            if (onRange) {
                onRange(m_in, m_out);
            }
        } else if (m_drag == 2) {
            m_out = qMax(frame, m_in);
            if (onRange) {
                onRange(m_in, m_out);
            }
        } else if (m_drag == 3) {
            if (onSeek) {
                onSeek(frame);
            }
        }
        update();
    }
    void mouseReleaseEvent(QMouseEvent *) override { m_drag = 0; }

private:
    int m_total = 0;
    int m_frame = 0;
    int m_in = 0;
    int m_out = 0;
    int m_drag = 0;  // 0 没拖，1 拖入点，2 拖出点，3 点播拖动
};

TimelineBar::TimelineBar(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    // 上行：刻度尺。
    auto *ruler = new TimelineRuler(this);
    m_ruler = ruler;
    ruler->onSeek = [this](int frame) { onRulerSeek(frame); };
    ruler->onRange = [this](int inFrame, int outFrame) {
        onRulerRangeChanged(inFrame, outFrame);
    };
    layout->addWidget(ruler);
    // 下行：左 = 范围 + 帧信息，右 = 运输 + 主按钮。
    auto *row = new QHBoxLayout();
    row->setSpacing(10);
    auto *inLabel = new QLabel(tr("入点"), this);
    row->addWidget(inLabel);
    m_inSpin = new QSpinBox(this);
    m_inSpin->setRange(0, 0);
    m_inSpin->setToolTip(tr("渲染范围起点（入点）：播放、抠像都从这里开始。"));
    connect(m_inSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int value) {
                if (value != m_in) {
                    setRange(value, m_out);
                    emit rangeChanged(m_in, m_out);
                }
            });
    row->addWidget(m_inSpin);
    auto *outLabel = new QLabel(tr("出点"), this);
    row->addWidget(outLabel);
    m_outSpin = new QSpinBox(this);
    m_outSpin->setRange(0, 0);
    m_outSpin->setToolTip(tr("渲染范围终点（出点）：播放、抠像到这里停。"));
    connect(m_outSpin, QOverload<int>::of(&QSpinBox::valueChanged), this,
            [this](int value) {
                if (value != m_out) {
                    setRange(m_in, value);
                    emit rangeChanged(m_in, m_out);
                }
            });
    row->addWidget(m_outSpin);
    m_frameLabel = new QLabel(tr("帧：000000 / 000000"), this);
    row->addWidget(m_frameLabel);
    m_fpsLabel = new QLabel(tr("25fps"), this);
    row->addWidget(m_fpsLabel);
    m_timecodeLabel = new QLabel(tr("00:00:00:00"), this);
    row->addWidget(m_timecodeLabel);
    m_markerLabel = new QLabel(QStringLiteral("0"), this);
    m_markerLabel->setAlignment(Qt::AlignCenter);
    m_markerLabel->setStyleSheet(QStringLiteral(
        "QLabel { background: #2f7de1; color: white; border-radius: 4px; "
        "padding: 2px 8px; }"));
    row->addWidget(m_markerLabel);
    row->addStretch();
    // 运输按钮（只有一套，不重复）：跳到范围开头 / 上一帧 / 播放 /
    // 下一帧 / 跳到范围结尾 / 循环。扁平样式（第 3 轮已改）。
    auto *toStart = makeTransportButton(tr("|◀"), tr("跳到范围开头（Ctrl+[ 也是）"));
    connect(toStart, &QToolButton::clicked, this, &TimelineBar::onJumpToStart);
    row->addWidget(toStart);
    auto *prevButton = makeTransportButton(tr("◀"), tr("上一帧（[ 或 ←）"));
    connect(prevButton, &QToolButton::clicked, this, [this] { onStepFrame(-1); });
    row->addWidget(prevButton);
    m_playButton = makeTransportButton(tr("▶"), tr("播放 / 暂停（空格）"));
    // 播放按钮填蓝底：不然它和“下一帧”都是一个 ▶，分不清哪个是播放。
    m_playButton->setStyleSheet(QStringLiteral(
        "QToolButton { background: #2f7de1; color: white; border: none; "
        "border-radius: 6px; font-size: 17px; padding: 2px 8px; }"
        "QToolButton:hover { background: #4a90e2; }"
        "QToolButton:pressed { background: #1f6fc4; }"));
    connect(m_playButton, &QToolButton::clicked, this, &TimelineBar::onPlayToggled);
    row->addWidget(m_playButton);
    auto *nextButton = makeTransportButton(tr("▶"), tr("下一帧（] 或 →）"));
    connect(nextButton, &QToolButton::clicked, this, [this] { onStepFrame(1); });
    row->addWidget(nextButton);
    auto *toEnd = makeTransportButton(tr("▶|"), tr("跳到范围结尾（Ctrl+] 也是）"));
    connect(toEnd, &QToolButton::clicked, this, &TimelineBar::onJumpToEnd);
    row->addWidget(toEnd);
    m_loopButton = makeTransportButton(tr("↻"), tr("循环：在入/出点之间循环播放"));
    m_loopButton->setCheckable(true);
    connect(m_loopButton, &QToolButton::toggled, this, &TimelineBar::onLoopToggled);
    row->addWidget(m_loopButton);
    // 最右：绿色主按钮（第 3 轮：从查看器顶栏搬到这里，时间轴行最右）。
    // 没开始是绿色“▶ 开始抠像”；跑起来变成“❚❚ 暂停”+“✕ 取消”；
    // 暂停后“▶ 继续”+“✕ 取消”。默认全藏着——只有抠像页开它。
    const QString primaryBase = QStringLiteral(
        "QPushButton { border-radius: 6px; padding: 6px 18px; min-height: 30px; "
        "font-size: 15px; font-weight: bold; }");
    m_primaryStart = new QPushButton(tr("▶ 开始抠像"), this);
    m_primaryStart->setStyleSheet(primaryBase + QStringLiteral(
        "QPushButton { background: #1faa59; color: white; }"
        "QPushButton:hover { background: #23c466; }"
        "QPushButton:pressed { background: #178a48; }"
        "QPushButton:disabled { background: #555555; color: #bbbbbb; }"));
    m_primaryStart->setToolTip(tr("开始抠像：用第一帧 mask 跑 MatAnyone 2，全片出软 alpha。"));
    m_primaryStart->setVisible(false);
    connect(m_primaryStart, &QPushButton::clicked, this,
            [this] { emit primaryStartClicked(); });
    row->addWidget(m_primaryStart);
    m_primaryPause = new QPushButton(tr("❚❚ 暂停"), this);
    m_primaryPause->setStyleSheet(primaryBase + QStringLiteral(
        "QPushButton { background: #d9930d; color: #1a1a1a; }"
        "QPushButton:hover { background: #e8a91c; }"
        "QPushButton:pressed { background: #b57e0b; }"));
    m_primaryPause->setToolTip(tr("暂停抠像：runner 先停住不动，点“继续”接着跑，不用重头来。"));
    m_primaryPause->setVisible(false);
    connect(m_primaryPause, &QPushButton::clicked, this,
            [this] { emit primaryPauseClicked(); });
    row->addWidget(m_primaryPause);
    m_primaryResume = new QPushButton(tr("▶ 继续"), this);
    m_primaryResume->setStyleSheet(primaryBase + QStringLiteral(
        "QPushButton { background: #1faa59; color: white; }"
        "QPushButton:hover { background: #23c466; }"
        "QPushButton:pressed { background: #178a48; }"));
    m_primaryResume->setToolTip(tr("继续抠像：从暂停的地方接着跑。"));
    m_primaryResume->setVisible(false);
    connect(m_primaryResume, &QPushButton::clicked, this,
            [this] { emit primaryResumeClicked(); });
    row->addWidget(m_primaryResume);
    m_primaryCancel = new QPushButton(tr("✕ 取消"), this);
    m_primaryCancel->setStyleSheet(primaryBase + QStringLiteral(
        "QPushButton { background: transparent; color: #ff6b5e; border: 1px solid #c0392b; }"
        "QPushButton:hover { background: #c0392b; color: white; }"
        "QPushButton:pressed { background: #96281b; color: white; }"));
    m_primaryCancel->setToolTip(tr("取消抠像：停掉当前任务，导航解开，能切页。之前写出的文件不完整，别当正式结果用。"));
    m_primaryCancel->setVisible(false);
    connect(m_primaryCancel, &QPushButton::clicked, this,
            [this] { emit primaryCancelClicked(); });
    row->addWidget(m_primaryCancel);
    layout->addLayout(row);

    m_timer = new QTimer(this);
    connect(m_timer, &QTimer::timeout, this, &TimelineBar::onTick);
    updateLabels();
    updatePlayButtons();
    updatePrimaryButtons();
}

QToolButton *TimelineBar::makeTransportButton(const QString &text,
                                              const QString &tooltip,
                                              int minHeight) {
    auto *button = new QToolButton(this);
    button->setText(text);
    button->setToolTip(tooltip);
    button->setMinimumHeight(minHeight > 0 ? minHeight : 30);
    button->setMinimumWidth(minHeight > 0 ? 44 : 36);
    // 扁平运输按钮（参考图样式）——透明底、无边框、白色字，
    // 悬停才有一点深色底，按下变蓝。勾选态（循环）是蓝色底。
    button->setStyleSheet(QStringLiteral(
        "QToolButton { background: transparent; color: #e8e8e8; border: none; "
        "border-radius: 6px; font-size: 17px; padding: 2px 8px; }"
        "QToolButton:hover { background: #3a3a40; }"
        "QToolButton:pressed { background: #2f7de1; }"
        "QToolButton:checked { background: #2f7de1; color: white; }"));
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
    if (auto *ruler = static_cast<TimelineRuler *>(m_ruler)) {
        ruler->setValues(m_total, m_frame, m_in, m_out);
    }
    if (m_inSpin) {
        const QSignalBlocker blockIn(m_inSpin);
        const QSignalBlocker blockOut(m_outSpin);
        m_inSpin->setRange(0, qMax(0, m_total - 1));
        m_outSpin->setRange(0, qMax(0, m_total - 1));
        m_inSpin->setValue(m_in);
        m_outSpin->setValue(m_out);
    }
}

void TimelineBar::updatePlayButtons() {
    const QString text = m_playing ? tr("❚❚") : tr("▶");
    if (m_playButton) {
        m_playButton->setText(text);
    }
}

void TimelineBar::updatePrimaryButtons() {
    const bool show = m_primaryState != PrimaryHidden;
    if (m_primaryStart) {
        m_primaryStart->setVisible(show && m_primaryState == PrimaryIdle);
    }
    if (m_primaryPause) {
        m_primaryPause->setVisible(show && m_primaryState == PrimaryRunning);
    }
    if (m_primaryResume) {
        m_primaryResume->setVisible(show && m_primaryState == PrimaryPaused);
    }
    if (m_primaryCancel) {
        m_primaryCancel->setVisible(show && (m_primaryState == PrimaryRunning ||
                                             m_primaryState == PrimaryPaused));
    }
}

void TimelineBar::setPrimaryState(PrimaryState state) {
    m_primaryState = state;
    updatePrimaryButtons();
}

void TimelineBar::setPrimaryEnabled(bool enabled) {
    if (m_primaryStart) {
        m_primaryStart->setEnabled(enabled);
    }
}

bool TimelineBar::loop() const {
    return m_loopButton && m_loopButton->isChecked();
}

void TimelineBar::setLoop(bool on) {
    if (m_loopButton) {
        m_loopButton->setChecked(on);
    }
}

void TimelineBar::setRange(int inFrame, int outFrame) {
    if (m_total <= 0) {
        m_in = 0;
        m_out = 0;
        updateLabels();
        return;
    }
    m_in = qBound(0, inFrame, m_total - 1);
    m_out = qBound(m_in, outFrame, m_total - 1);
    // 播放头在范围外就拉回入点，别让画面停在范围外。
    if (m_frame < m_in || m_frame > m_out) {
        m_frame = m_in;
    }
    updateLabels();
}

void TimelineBar::setFrames(int totalFrames, const QString &frameDir, double fps) {
    Q_UNUSED(frameDir)  // 第 3 轮：缩略图条删了，帧文件夹不再用来取缩略图
    m_total = qMax(0, totalFrames);
    m_fps = fps > 0 ? fps : 25.0;
    m_in = 0;
    m_out = qMax(0, m_total - 1);
    setFrame(qMin(m_frame, qMax(0, m_total - 1)));
    updateLabels();
}

void TimelineBar::setFrame(int frame) {
    m_frame = qBound(0, frame, qMax(0, m_total - 1));
    updateLabels();
}

void TimelineBar::setPlaying(bool playing, int direction) {
    if (m_total <= 1) {
        return;  // 没帧可播，别假装在播
    }
    m_playing = playing;
    m_direction = direction >= 0 ? 1 : -1;
    updatePlayButtons();
    if (m_playing) {
        if (m_direction > 0 && m_frame >= m_out) {
            setFrame(m_in);
        } else if (m_direction < 0 && m_frame <= m_in) {
            setFrame(m_out);
        }
        m_timer->start(qMax(16, static_cast<int>(1000.0 / m_fps)));
    } else {
        m_timer->stop();
    }
}

void TimelineBar::onPlayToggled() {
    if (m_playing) {
        setPlaying(false, m_direction);
    } else {
        setPlaying(true, 1);
    }
}

void TimelineBar::playPause() { onPlayToggled(); }
void TimelineBar::playForward() {
    if (m_playing && m_direction > 0) {
        setPlaying(false, 1);  // 已经在正放，再按 L 停播（Fusion 习惯）
    } else {
        setPlaying(true, 1);
    }
}
void TimelineBar::playReverse() {
    if (m_playing && m_direction < 0) {
        setPlaying(false, -1);
    } else {
        setPlaying(true, -1);
    }
}
void TimelineBar::stopPlayback() { setPlaying(false, m_direction); }

void TimelineBar::onStepFrame(int delta) {
    stepFrame(delta);
}

void TimelineBar::stepFrame(int delta) {
    if (m_total <= 0) {
        return;
    }
    setFrame(m_frame + delta);
    emit frameChanged(m_frame);
}

void TimelineBar::jumpFrames(int delta) { stepFrame(delta); }

void TimelineBar::onJumpToStart() { jumpToRangeStart(); }
void TimelineBar::onJumpToEnd() { jumpToRangeEnd(); }

void TimelineBar::jumpToRangeStart() {
    if (m_total <= 0) {
        return;
    }
    setFrame(m_in);
    emit frameChanged(m_frame);
}

void TimelineBar::jumpToRangeEnd() {
    if (m_total <= 0) {
        return;
    }
    setFrame(m_out);
    emit frameChanged(m_frame);
}

void TimelineBar::onLoopToggled(bool on) {
    Q_UNUSED(on)
    // 循环只改开关状态，播放到出点时 onTick 里按它决定是回入点还是停。
}

void TimelineBar::onRulerSeek(int frame) {
    setFrame(frame);
    emit frameChanged(m_frame);
}

void TimelineBar::onRulerRangeChanged(int inFrame, int outFrame) {
    setRange(inFrame, outFrame);
    emit rangeChanged(m_in, m_out);
}

void TimelineBar::onTick() {
    const int next = m_frame + m_direction;
    if (m_direction > 0 && next > m_out) {
        if (loop()) {
            setFrame(m_in);
            emit frameChanged(m_frame);
            return;
        }
        setFrame(m_out);
        emit frameChanged(m_frame);
        setPlaying(false, 1);
        return;
    }
    if (m_direction < 0 && next < m_in) {
        if (loop()) {
            setFrame(m_out);
            emit frameChanged(m_frame);
            return;
        }
        setFrame(m_in);
        emit frameChanged(m_frame);
        setPlaying(false, -1);
        return;
    }
    setFrame(next);
    emit frameChanged(m_frame);
}

}  // namespace PageShared
