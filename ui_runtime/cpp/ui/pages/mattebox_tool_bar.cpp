// 竖工具栏实现。见 mattebox_tool_bar.h。
//
// 样式说明：条宽 48dp（左导航 56dp 的窄版），图标按钮 40dp、图标 24dp，
// 间距 8dp，上下留白 8dp。选中态 = 模板 Primary 外观（蓝色），未选中 =
// Plain；禁用置灰是 ActionButton 自带的。没有手写 QSS。

#include "mattebox_tool_bar.h"

#include "../controls/action_button.h"
#include "../theme/theme.h"
#include <QVBoxLayout>

namespace {
constexpr int kBarWidthDp = 48;
constexpr int kButtonSizeDp = 40;
constexpr int kSpacingDp = 8;
}  // namespace

MatteBoxToolBar::MatteBoxToolBar(QWidget *parent) : QWidget(parent) {
    setFixedWidth(Theme::dp(kBarWidthDp));
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, Theme::dp(kSpacingDp), 0,
                                  Theme::dp(kSpacingDp));
    m_layout->setSpacing(Theme::dp(kSpacingDp));
    m_layout->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    m_group = new QActionGroup(this);
    m_group->setExclusive(true);
}

void MatteBoxToolBar::setTools(const QList<MatteBoxToolItem> &tools) {
    // 先清掉旧按钮（QActionGroup 里的旧 QAction 一起清）。
    for (auto *button : m_buttons) {
        m_layout->removeWidget(button);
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
        button->setGlyphScale(120);  // 图标 24dp：40dp 按钮里的字形放大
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
        m_buttons[i]->setAppearance(
            action->isChecked() ? ActionButton::Appearance::Primary
                                : ActionButton::Appearance::Plain);
    }
}
