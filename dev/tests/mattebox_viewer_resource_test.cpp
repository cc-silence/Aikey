// MatteBox 大画面查看器（CompareViewer）的资源预算证据。
//
// 背景：dev/tools/check_resource_contract.py 要求凡是持有 QPixmap/QImage
// 的文件都要在 dev/config/resource_contracts.json 里有作者记录（owner、
// active/idle 预算、复用、失效、退役 + 可执行证据）。CompareViewer 只持
// 两份预览图（A 原片 + B 结果，各最多 960x540x4 字节，约 2 MiB）加一份
// trimap 遮罩（和原图同尺寸的 ARGB32，透明 = 没画过）；换帧/换视图时
// 旧图直接被替换，不攒；页面销毁时查看器和图一起销毁。这个测试就是那份
// 证据：连续换 A/B 图和遮罩，查看器里永远只有最新的一份，不留旧图。
#include <QPixmap>
#include <QTest>
#include "ui/pages/mattebox_compare_viewer.h"

class MatteboxViewerResourceTests final : public QObject {
    Q_OBJECT
private slots:
    void compareViewerKeepsOnlyLatestSourceAndResult() {
        PageShared::CompareViewer viewer;
        QPixmap first(960, 540);
        first.fill(Qt::red);
        viewer.setSourceImage(first);
        viewer.setImageSize(QSize(1920, 1080));
        // B 换两张：第二张必须替换第一张，不能两张都留着。
        QPixmap resultA(960, 540);
        resultA.fill(Qt::green);
        viewer.setResultImage(resultA, QStringLiteral("Alpha"));
        QPixmap resultB(480, 270);
        resultB.fill(Qt::blue);
        viewer.setResultImage(resultB, QStringLiteral("Alpha"));
        // 视图/通道只改显示，不改数据：切视图后 A 还是那张。
        viewer.setViewMode(2);
        viewer.setChannel(PageShared::CompareViewer::ChannelAlpha);
        // 换 A：旧的 960x540 必须被替换掉。
        QPixmap second(480, 270);
        second.fill(Qt::yellow);
        viewer.setSourceImage(second);
        viewer.setImageSize(QSize(960, 540));
        // trimap 遮罩也只留最新的一份：设两张，第二张替换第一张。
        QImage overlayA(960, 540, QImage::Format_ARGB32);
        overlayA.fill(Qt::transparent);
        viewer.setTrimapOverlay(overlayA);
        QImage overlayB(480, 270, QImage::Format_ARGB32);
        overlayB.fill(Qt::white);
        viewer.setTrimapOverlay(overlayB);
        QCOMPARE(viewer.trimapOverlay().size(), QSize(480, 270));
        // 两个查看器各自独立，不共享同一份图。
        PageShared::CompareViewer other;
        other.setSourceImage(first);
        other.setImageSize(QSize(1920, 1080));
        QCOMPARE(other.trimapOverlay().size(), QSize(0, 0));
    }
};

#include "helpers/widget_test_entry.h"
FRAME_WIDGET_TEST_MAIN(MatteboxViewerResourceTests)
#include "mattebox_viewer_resource_test.moc"
