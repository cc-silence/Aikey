#pragma once

// 缩略图条：自绘最多 10 张帧缩略图，当前帧蓝框 + 一条竖直播放头线；
// 点缩略图切到那帧。时间轴（TimelineBar）第二行用。
// 从 mattebox_page_shared.h/.cpp 里拆出来——shared.cpp 超 1000 行了
//（CC 2026-12-10：行数超了先拆文件）。

#include <QList>
#include <QPixmap>
#include <QWidget>

namespace PageShared {

class ThumbStrip final : public QWidget {
    Q_OBJECT
public:
    explicit ThumbStrip(QWidget *parent = nullptr);
    void setThumbs(const QList<int> &frames, const QList<QPixmap> &pixmaps);
    void setCurrentFrame(int frame);
signals:
    void frameSelected(int frame);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    int currentIndex() const;
    QList<int> m_frames;
    QList<QPixmap> m_pixmaps;
    int m_current = 0;
};

}  // namespace PageShared
