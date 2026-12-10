// MatteBox 页面共享实现：5 个页共用的助手函数 + 可点预览图。
// 原来 mattebox_pages.cpp / mattebox_pages_matte.cpp 各抄了一份助手函数
//（第二份带 2 后缀）；现在只留一份，5 个页都调 PageShared:: 里的。

#include "mattebox_page_shared.h"

#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../theme/pixel_paint.h"
#include <QAction>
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
#include <QTimer>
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

