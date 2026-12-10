// 缩略图条：自绘 10 张帧缩略图，当前帧蓝框 + 竖直播放头线；点图切帧。

#include "mattebox_page_thumb_strip.h"

#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>

namespace PageShared {

ThumbStrip::ThumbStrip(QWidget *parent) : QWidget(parent) {
    setFixedHeight(52);
    setMinimumWidth(760);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void ThumbStrip::setThumbs(const QList<int> &frames, const QList<QPixmap> &pixmaps) {
    m_frames = frames;
    m_pixmaps = pixmaps;
    update();
}

void ThumbStrip::setCurrentFrame(int frame) {
    m_current = frame;
    update();
}

int ThumbStrip::currentIndex() const {
    if (m_frames.isEmpty()) {
        return -1;
    }
    int best = 0;
    for (int i = 1; i < m_frames.size(); ++i) {
        if (qAbs(m_frames[i] - m_current) < qAbs(m_frames[best] - m_current)) {
            best = i;
        }
    }
    return best;
}

void ThumbStrip::paintEvent(QPaintEvent *) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(24, 24, 28));
    const int thumbW = 72, thumbH = 40, gap = 4, top = 6;
    for (int i = 0; i < m_frames.size(); ++i) {
        const int x = i * (thumbW + gap);
        const QRect area(x, top, thumbW, thumbH);
        if (i < m_pixmaps.size() && !m_pixmaps[i].isNull()) {
            painter.drawPixmap(area, m_pixmaps[i]);
        } else {
            painter.fillRect(area, QColor(60, 60, 66));
            painter.setPen(QColor(200, 200, 200));
            painter.drawText(area, Qt::AlignCenter, QString::number(m_frames[i]));
        }
    }
    const int cur = currentIndex();
    if (cur >= 0) {
        const int x = cur * (thumbW + gap);
        painter.setPen(QPen(QColor(47, 125, 225), 2));
        painter.drawRect(QRect(x + 1, top + 1, thumbW - 2, thumbH - 2));
        // 竖直播放头线：穿过当前缩略图，上下通长。
        const int cx = x + thumbW / 2;
        painter.drawLine(cx, 0, cx, height());
    }
}

void ThumbStrip::mousePressEvent(QMouseEvent *event) {
    if (event->button() != Qt::LeftButton) {
        return;
    }
    const int thumbW = 72, gap = 4;
    const int i = event->pos().x() / (thumbW + gap);
    if (i >= 0 && i < m_frames.size()) {
        emit frameSelected(m_frames[i]);
    }
}

}  // namespace PageShared
