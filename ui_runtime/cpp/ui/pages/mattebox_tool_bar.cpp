// 竖工具栏实现。见 mattebox_tool_bar.h。
//
// 样式说明：胶囊条宽 60dp（CC 2026-12-11 14:05：72dp 有点大，收小一档；
// 原来 v6 是 48dp 窄条，72dp 是按参考图放大的，现在 60dp 取中间），
// 按钮 48dp 圆形、图标约 27dp、间距 10dp、上下留白 8dp。48dp 的按钮
// 手指/鼠标都点得中，图标和按钮之间留白协调。选中态 = 模板 Primary
// 外观（蓝色），未选中 = Plain；禁用置灰是 ActionButton 自带的。
// 胶囊底在 paintEvent 里走 PixelPaint::roundedSurface 画（和查看器
// 里 A/B 角标同一个画法），没有手写 QSS。

#include "mattebox_tool_bar.h"

#include "../controls/action_button.h"
#include "../theme/pixel_paint.h"
#include "../theme/theme.h"
#include <QPainter>
#include <QPaintEvent>
#include <QVBoxLayout>

namespace {
constexpr int kBarWidthDp = 60;
constexpr int kButtonSizeDp = 48;
constexpr int kSpacingDp = 10;
constexpr int kPaddingDp = 8;
}  // namespace

MatteBoxToolBar::MatteBoxToolBar(QWidget *parent) : QWidget(parent) {
    setFixedWidth(Theme::dp(kBarWidthDp));
    // 不设 WA_TranslucentBackground（模板门禁只允许 PopupSurface 用它）：
    // 本组件不设 autoFillBackground，paintEvent 只画胶囊本身，
    // 四个角外不画，画布就从角外透出来。
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, Theme::dp(kPaddingDp), 0,
                                  Theme::dp(kPaddingDp));
    m_layout->setSpacing(Theme::dp(kSpacingDp));
    m_layout->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    m_group = new QActionGroup(this);
    m_group->setExclusive(true);
}

void MatteBoxToolBar::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    // 胶囊底：主题 surface 色加透明度 + 主题 surface 描边，圆角取
    // 条宽一半（上下都是半圆）。和参考图一致：浮在画面上、有底色
    // 圆角，不占布局宽度。颜色走 Theme 角色，不写死数值。
    QColor fill = Theme::surface;
    fill.setAlpha(215);
    PixelPaint::roundedSurface(painter, QRectF(rect()), width() / 2.0,
                               fill, Theme::surfaceOutlineColor());
}

void MatteBoxToolBar::setTools(const QList<MatteBoxToolItem> &tools) {
    // 先清掉旧按钮（QActionGroup 里的旧 QAction 一起清）。
    // 必须先 hide 再 deleteLater：deleteLater 要等事件循环处理
    // DeferredDelete 才真删，同一回合内连续换工具又立刻绘制时
    // （截图 harness 的 processEvents+repaint+grab、批量选中），
    // 没隐藏的旧按钮还停在旧槽位，未选中新按钮是透明底，旧图标
    // 透出来和新图标叠成一团（CC 2026-12-12 红圈“乱套了”）。
    for (auto *button : m_buttons) {
        m_layout->removeWidget(button);
        button->hide();
        button->deleteLater();
    }
    m_buttons.clear();
    for (auto *action : m_actions) {
        m_group->removeAction(action);
        action->deleteLater();
    }
    m_actions.clear();
    m_currentId.clear();

    setVisible(!tools.isEmpty());
    if (tools.isEmpty()) {
        return;
    }
    // 高度按按钮数算死：sizeHint 在新按钮还没 polish 时会算出
    // 塌掉的高度，查看器按它 resize 就把胶囊压成一条（节点界面
    // 按选中节点频繁换工具时实测）。定高后 sizeHint 就是对的。
    setFixedHeight(Theme::dp(kPaddingDp * 2
                             + int(tools.size()) * kButtonSizeDp
                             + (int(tools.size()) - 1) * kSpacingDp));
    for (const auto &item : tools) {
        auto *action = new QAction(this);
        action->setCheckable(item.checkable);
        action->setEnabled(item.enabled);
        action->setData(item.id);
        QString tip = item.label;
        if (!item.tooltip.isEmpty()) {
            tip += QStringLiteral("\n") + item.tooltip;
        }
        if (!item.shortcutText.isEmpty()) {
            tip += QStringLiteral("（") + item.shortcutText +
                   QStringLiteral("）");
        }
        action->setToolTip(tip);
        // 模板 ActionButton：图标模式、图标名直接取模板 Icons。
        auto *button = new ActionButton(action, item.iconName,
                                        Theme::dp(kButtonSizeDp), this,
                                        ActionButton::Appearance::Plain,
                                        ActionButton::Density::Compact);
        button->setIconOnly(true);
        // 圆形按钮（CC 2026-12-11：方形按钮的四个角会伸出胶囊的圆角边、
        // 看着像被切掉一块；圆形贴着胶囊圆角就不会被切）。
        // 几何上能放下：胶囊宽 60dp、顶端是半径 30dp 的半圆，48dp 圆
        // 按钮圆心离半圆圆心只有 2dp（8dp 上留白 + 24dp 半径 - 30dp），
        // 2 + 24 < 30，整圆都在胶囊里面；底部同理。
        // 注意：模板 ActionButton 的圆形模式只认颜色样本当底色
        // （不设样本就是透明），选中态的蓝色圆底靠 syncSelection 里
        // 的 setColorSwatch 给；只调 setCircular 不给样本，选中态
        // 的蓝底会丢（已实测踩过一次）。
        button->setCircular(true);
        // 图标模式的按钮 sizeHint 是 (高, 高)，宽参数不起作用：
        // 必须再定高 48dp，按钮才是 48dp 见方的（参考图里那种方块），
        // 不然按钮只有 28dp 高、图标会溢出。
        button->setDesignHeight(kButtonSizeDp);
        button->setGlyphScale(140);  // 图标约 28dp：48dp 按钮里的字形放大
        button->setToolTip(tip);
        m_layout->addWidget(button);
        m_buttons.append(button);
        m_actions.append(action);
        if (item.checkable) {
            m_group->addAction(action);
        }
        connect(button, &ActionButton::clicked, this, [this, item] {
            if (item.checkable) {
                m_currentId = item.id;
                syncSelection();
                emit currentToolChanged(item.id);
            }
            emit toolActivated(item.id);
        });
    }
    // 默认选中第一项可切换工具（参考图：画笔默认蓝色高亮）。
    for (const auto &item : tools) {
        if (item.checkable && item.enabled) {
            setCurrentTool(item.id);
            break;
        }
    }
}

void MatteBoxToolBar::setCurrentTool(const QString &id) {
    if (m_currentId == id) {
        return;
    }
    // 空串 = 全部不选；不存在的 id 不动。
    if (!id.isEmpty()) {
        bool found = false;
        for (auto *action : m_actions) {
            if (action->data().toString() == id && action->isCheckable() &&
                action->isEnabled()) {
                found = true;
                break;
            }
        }
        if (!found) {
            return;
        }
    }
    m_currentId = id;
    syncSelection();
    emit currentToolChanged(id);
}

void MatteBoxToolBar::setToolEnabled(const QString &id, bool enabled) {
    for (auto *action : m_actions) {
        if (action->data().toString() == id) {
            action->setEnabled(enabled);
            if (!enabled && m_currentId == id) {
                setCurrentTool(QString());
            }
            return;
        }
    }
}

void MatteBoxToolBar::syncSelection() {
    for (int i = 0; i < m_actions.size(); ++i) {
        auto *action = m_actions[i];
        action->setChecked(action->data().toString() == m_currentId);
        // 选中态 = 模板 Primary（蓝色高亮），未选中 = Plain。
        // 圆形模式的底色只认颜色样本：选中给模板 accent 蓝圆底，
        // 未选中清掉样本（透明底，只剩图标）；悬停时模板自己描边。
        m_buttons[i]->setAppearance(
            action->isChecked() ? ActionButton::Appearance::Primary
                                : ActionButton::Appearance::Plain);
        m_buttons[i]->setColorSwatch(action->isChecked() ? Theme::accent
                                                         : QColor());
    }
}
