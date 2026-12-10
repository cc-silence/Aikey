// 开关（44x24 药丸，开蓝关灰，置灰点不动）。

#include "mattebox_page_switch.h"

#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>

namespace PageShared {

Switch::Switch(QWidget *parent) : QWidget(parent) {
    setFixedSize(44, 24);
}

void Switch::setChecked(bool checked) {
    if (m_checked == checked) {
        return;
    }
    m_checked = checked;
    update();
    emit toggled(checked);
}

void Switch::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor track = !isEnabled()   ? QColor(58, 58, 62)
                         : m_checked     ? QColor(47, 125, 225)
                                         : QColor(90, 90, 96);
    painter.setPen(Qt::NoPen);
    painter.setBrush(track);
    painter.drawRoundedRect(rect(), 12, 12);
    const int knob = 20;
    const int x = m_checked ? width() - knob - 2 : 2;
    painter.setBrush(!isEnabled() ? QColor(130, 130, 130) : Qt::white);
    painter.drawEllipse(QRect(x, 2, knob, knob));
}

void Switch::mousePressEvent(QMouseEvent *event) {
    if (!isEnabled() || event->button() != Qt::LeftButton) {
        return;
    }
    setChecked(!m_checked);
}

}  // namespace PageShared
