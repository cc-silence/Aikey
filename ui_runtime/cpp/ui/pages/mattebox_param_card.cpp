// 参数卡片 + 滑条行实现。见 mattebox_param_card.h.

#include "mattebox_param_card.h"

#include "mattebox_page_switch.h"
#include "../controls/action_button.h"
#include "../controls/scale_slider.h"
#include <QAction>
#include <QHBoxLayout>
#include <QLabel>
#include <QSlider>

namespace PageShared {




// ------------------------------------------------------------------ 界面重设计
// （CC 2026-12-10 晚上批准）：画面最大、参数进卡片、A/B 擦除是默认查看方式。
// 实现放在第二个 namespace PageShared 块里，和上面第一个块是同一个命名空间。

QGroupBox *makeParamCard(const QString &title, QWidget *parent,
                         QVBoxLayout **contentOut) {
    // 一张卡 = 一个 QGroupBox（标题栏 + 圆角边框，模板主题自带样式，
    // 这里不写私有 QSS）。标题行是一整个 ActionButton（小箭头 + 标题字），
    // 点哪都收起/展开卡身：展开是向下箭头（chevron），收起是向右箭头
    // （chevron-right），和文件收藏夹的折叠箭头是同一套模板图标。
    // 以前标题前那个 ✓ 是 QGroupBox 的 checkable，看着像启用/禁用开关，
    // 容易误会成“关掉这张卡的功能”，已经拿掉了。
    // 折叠只是隐藏卡身，不改参数值，不禁用功能。
    auto *card = new QGroupBox(parent);
    auto *cardLayout = new QVBoxLayout(card);
    // 第 4 轮（CC 2026-12-10 20:57：第 3 轮右面板太松了）：卡内边距
    // 收到 12/10/12/12、卡身行距 8，按参考图密度收紧；第 3 轮的
    // 20/16/20/20 + 行距 16 太稀，v2 的 8/6 又太挤，都不对。
    // 标题现在是卡里面的一行（不是 QGroupBox 自带的框上标题），
    // 上边距收到 8，标题行和卡身之间只留 4，卡才不显空。
    cardLayout->setContentsMargins(12, 8, 12, 12);
    cardLayout->setSpacing(4);
    auto *body = new QWidget(card);
    auto *bodyLayout = new QVBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(8);
    auto *toggleAction = new QAction(title, card);
    toggleAction->setToolTip(
        QStringLiteral("点一下收起这张卡，再点展开。只藏参数，不改值。"));
    auto *toggle = new ActionButton(toggleAction, QStringLiteral("chevron"), 0,
                                    card, ActionButton::Appearance::Plain,
                                    ActionButton::Density::Compact);
    toggle->setLeadingAligned(true);
    auto *headerRow = new QHBoxLayout();
    headerRow->setContentsMargins(0, 0, 0, 0);
    headerRow->addWidget(toggle);
    headerRow->addStretch();
    cardLayout->addLayout(headerRow);
    cardLayout->addWidget(body);
    QObject::connect(toggle, &ActionButton::clicked, card, [toggle, body, toggleAction] {
        const bool expanded = body->isVisible();
        body->setVisible(!expanded);
        toggle->setGlyph(expanded ? QStringLiteral("chevron-right")
                                  : QStringLiteral("chevron"));
        toggleAction->setToolTip(
            expanded ? QStringLiteral("点一下展开这张卡。只藏参数，不改值。")
                     : QStringLiteral("点一下收起这张卡，再点展开。只藏参数，不改值。"));
    });
    if (contentOut) {
        *contentOut = bodyLayout;
    }
    return card;
}


// 滑杆参数行（第 3 轮重排，参考图样式）：一行两段式——
// 上行：中文标签左、当前值右对齐；中间：细滑条通栏。
// 第 5 轮：去掉下行的最小/最大值小字（CC 2026-12-10 22:08），
// 面板更紧凑；范围仍在 tooltip 里说明，滑条本身可拖到两端。
// 返回 QLayout*（不再是 QHBoxLayout*）：外层是 QVBoxLayout，
// 调用方只管 addLayout，不用管里面是横是竖。
QLayout *makeSliderRow(const QString &label, int min, int max, int step,
                       int value, const QString &unit, const QString &tooltip,
                       ScaleSlider **out, QLabel **valueOut,
                       const std::function<QString(int)> &format) {
    // 第 4 轮：滑条是模板 ScaleSlider（Purpose::Palette：细滑条，
    // 不画 UiScale 那种 24 格刻度 + 底部数字，高度也只有 32dp），
    // 不是原生 QSlider + 手写 QSS。Palette 有个小毛病：它每次值变
    // 都把 tooltip 改成“x.x%”，这里在 valueChanged 后面再接一个
    // 连接把参数 tooltip 盖回去（模板自己的连接先注册，先触发）。
    auto *column = new QVBoxLayout();
    column->setContentsMargins(0, 4, 0, 4);
    column->setSpacing(2);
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
    auto *slider = new ScaleSlider(nullptr, ScaleSlider::Purpose::Palette);
    slider->setRange(min, max);
    slider->setSingleStep(step);
    slider->setValue(value);
    slider->setToolTip(tooltip);
    QObject::connect(slider, &QSlider::valueChanged, valueLabel, refresh);
    QObject::connect(slider, &QSlider::valueChanged, slider,
                     [slider, tooltip] { slider->setToolTip(tooltip); });
    column->addWidget(slider);
    if (out) {
        *out = slider;
    }
    if (valueOut) {
        *valueOut = valueLabel;
    }
    return column;
}
void makeFullWidthRow(QVBoxLayout *card, const QString &label,
                      QWidget *control, const QString &tooltip) {
    auto *text = new QLabel(label);
    text->setToolTip(tooltip);
    control->setToolTip(tooltip);
    card->addWidget(text);
    card->addWidget(control);
}

QHBoxLayout *switchRow(const QString &label, Switch *sw,
                       const QString &tooltip) {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 6, 0, 6);  // 开关行上下留空，别贴着
    row->setSpacing(8);
    auto *text = new QLabel(label);
    text->setToolTip(tooltip);
    sw->setToolTip(tooltip);
    row->addWidget(text);
    row->addStretch();
    row->addWidget(sw);
    return row;
}

}  // namespace PageShared
