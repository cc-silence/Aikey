// MatteBox Phase 1：5 个抠像页实现。规矩见 mattebox_pages.h。

#include "mattebox_pages.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"
#include "mattebox_task_bar.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QProgressBar>
#include <QShowEvent>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <functional>
#include <memory>

namespace {

// 桥一次只等一个请求：正忙时 sendRequest 返回 -1（界面会弹提示）。
// 页面刚打开就问模型列表时，容易撞上主窗口启动时的 listModules，
// 直接放弃的话下拉一直是空的。500ms 后重试，最多 10 次（5 秒）；
// 再不行就不重试了——切页回来会重建页面、重新问一次。
// trySend 返回请求 id：-1 表示桥忙要重试，0 表示现在别发也别重试，
// 正数表示发出去了。weak_ptr 打破 lambda 的自引用，别留循环引用。
void sendWithRetry(QWidget *owner, const std::function<int()> &trySend) {
    if (trySend() != -1) {
        return;
    }
    auto attempts = std::make_shared<int>(1);
    auto retry = std::make_shared<std::function<void()>>();
    std::weak_ptr<std::function<void()>> weak = retry;
    *retry = [owner, trySend, attempts, weak] {
        if (*attempts >= 10) {
            return;
        }
        ++(*attempts);
        if (trySend() == -1) {
            if (auto fn = weak.lock()) {
                QTimer::singleShot(500, owner, *fn);
            }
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

}  // namespace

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
        painter.setPen(QPen(color, 2));
        painter.setBrush(color);
        for (const QPoint &pt : points) {
            const int x = origin.x() + pt.x() * shown.width() / m_imageSize.width();
            const int y = origin.y() + pt.y() * shown.height() / m_imageSize.height();
            painter.drawEllipse(QPoint(x, y), 5, 5);
        }
    };
    draw(m_fg, QColor(0, 200, 80));   // 前景点：绿
    draw(m_bg, QColor(220, 60, 60));  // 背景点：红
}

// ------------------------------------------------------------------ 导入页
ImportPage::ImportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    setAcceptDrops(true);
    auto *layout = new QVBoxLayout(this);
    // 状态 label 要先建：任务栏（停止 + 导出日志）要往它上面写字。
    m_statusLabel = new QLabel(tr("就绪"), this);
    auto *toolbar = new QHBoxLayout();
    m_chooseButton = makeButton(
        nullptr, tr("选择视频（Ctrl+O）"),
        tr("打开文件对话框选 MP4 / MOV / AVI。也可以直接把视频拖进来。"),
        true, this);
    toolbar->addWidget(m_chooseButton);
    toolbar->addWidget(new MatteTaskBar(m_bridge, QStringLiteral("import"),
                                        m_statusLabel, this));
    toolbar->addStretch();
    m_preview = new PreviewLabel(this);
    m_preview->setToolTip(tr("第一帧预览。粗选页在这里打点。"));
    m_infoView = new MarkdownView(this);
    m_infoView->setMarkdownText(tr("还没有导入视频。\n\n把视频拖进来，或点左上“选择视频”。"));
    m_proxyCombo = new QComboBox(this);
    m_proxyCombo->addItems({tr("原片"), tr("1/2 分辨率"), tr("1/4 分辨率")});
    m_proxyCombo->setToolTip(tr("代理模式：4K 先用 1/2 或 1/4 预览，导出再用原片。"));
    m_startFrame = new QSpinBox(this);
    m_startFrame->setRange(0, 1000000);
    m_startFrame->setToolTip(tr("开始帧：只处理从这帧开始的范围。"));
    m_endFrame = new QSpinBox(this);
    m_endFrame->setRange(-1, 1000000);
    m_endFrame->setSpecialValueText(tr("到结尾"));
    m_endFrame->setValue(-1);
    m_endFrame->setToolTip(tr("结束帧：只处理到这帧为止。-1（到结尾）= 整段都处理。超过 10 秒先切段。"));
    layout->addLayout(toolbar);
    layout->addWidget(m_preview, 1);
    layout->addLayout(labeledRow(tr("代理模式"), m_proxyCombo,
                                 tr("代理模式：4K 先用 1/2 或 1/4 预览，导出再用原片。")));
    auto *rangeRow = new QHBoxLayout();
    rangeRow->addWidget(new QLabel(tr("帧范围")));
    rangeRow->addWidget(m_startFrame);
    rangeRow->addWidget(new QLabel(tr("到")));
    rangeRow->addWidget(m_endFrame);
    rangeRow->addStretch();
    layout->addLayout(rangeRow);
    layout->addWidget(m_infoView, 1);
    layout->addWidget(m_statusLabel);

    connect(m_chooseButton, &ActionButton::clicked, this,
            &ImportPage::onChooseClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &ImportPage::onBridgeRequestFinished);
    auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+O")), this);
    connect(shortcut, &QShortcut::activated, this, &ImportPage::onChooseClicked);
    // 页面切换会销毁本页：代理和帧范围改了就存，下次打开还是上次的值。
    loadParams();
    connect(m_proxyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ImportPage::saveParams);
    connect(m_startFrame, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &ImportPage::saveParams);
    connect(m_endFrame, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &ImportPage::saveParams);
}

void ImportPage::loadParams() {
    m_proxyCombo->setCurrentIndex(
        settingsValue("mattebox/import/proxy", 0).toInt());
    m_startFrame->setValue(settingsValue("mattebox/import/start_frame", 0).toInt());
    m_endFrame->setValue(settingsValue("mattebox/import/end_frame", -1).toInt());
}

void ImportPage::saveParams() {
    setSettingsValue("mattebox/import/proxy", m_proxyCombo->currentIndex());
    setSettingsValue("mattebox/import/start_frame", m_startFrame->value());
    setSettingsValue("mattebox/import/end_frame", m_endFrame->value());
}

void ImportPage::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void ImportPage::dropEvent(QDropEvent *event) {
    const QList<QUrl> urls = event->mimeData()->urls();
    if (!urls.isEmpty()) {
        // B23：以前拖什么都接，拖个音频/图片进来也要等桥走完
        // ffprobe 才报错。文件对话框有扩展过滤，拖放也要有。
        const QString path = urls.first().toLocalFile();
        const QString suffix = QFileInfo(path).suffix().toLower();
        static const QStringList kVideoSuffixes = {QStringLiteral("mp4"),
            QStringLiteral("mov"), QStringLiteral("avi"), QStringLiteral("mkv")};
        if (!kVideoSuffixes.contains(suffix)) {
            m_statusLabel->setText(tr("拖进来的不是视频：只支持 MP4 / MOV / AVI / MKV"));
            MatteBoxErrorLog::record(
                QStringLiteral("import"), tr("拖入视频"), QStringLiteral("NOT_A_VIDEO"),
                tr("拖进来的不是视频：只支持 MP4 / MOV / AVI / MKV：%1").arg(path));
            return;
        }
        importVideo(path);
    }
}

void ImportPage::onChooseClicked() {
    const QString path = QFileDialog::getOpenFileName(
        this, tr("选择视频"), QString(),
        tr("视频 (*.mp4 *.mov *.avi *.mkv);;全部文件 (*)"));
    if (!path.isEmpty()) {
        importVideo(path);
    }
}

void ImportPage::importVideo(const QString &path) {
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("上一个导入还没完，等它跑完再点"));
        return;
    }
    QJsonObject params;
    params[QStringLiteral("path")] = path;
    // window：告诉桥这是哪个窗口调的，桥和 runner 的错按它分文件记
    // （logs/导入.log），导出日志时只导这个窗口的。
    params[QStringLiteral("window")] = QStringLiteral("导入");
    // 帧范围和代理以前收了但没发给桥，导入完跟踪照样报“没有帧文件夹”；
    // 现在一起发过去，桥在导入时就把视频解成帧。
    params[QStringLiteral("start_frame")] = m_startFrame->value();
    params[QStringLiteral("end_frame")] = m_endFrame->value();
    static const char *kProxy[] = {"none", "half", "quarter"};
    params[QStringLiteral("proxy")] =
        QString::fromLatin1(kProxy[qBound(0, m_proxyCombo->currentIndex(), 2)]);
    // B3：以前没传 timeout，默认 30 秒；解帧超过 30 秒的长片/4K
    // 界面就报“导入失败”，桥还在后台解，重导一次等于解两遍。
    // 桥的解帧超时是 3600 秒，这里跟它对齐。
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("importVideo"), params,
                                             3600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void ImportPage::setBusy(bool busy) {
    m_chooseButton->setEnabled(!busy);
    // R13-1：导入进行中把范围/代理也锁住——导入完 project 里记的
    // startFrame/endFrame 是发请求时那两个旋钮的值，导入途中改了
    // 旋钮，记下来的值就和实际解出来的帧对不上，粗选/精修页的帧号
    // 提示会错。
    m_proxyCombo->setEnabled(!busy);
    m_startFrame->setEnabled(!busy);
    m_endFrame->setEnabled(!busy);
    m_statusLabel->setText(busy ? tr("正在读视频信息…") : tr("就绪"));
}

void ImportPage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (!ok) {
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            // 用户点的停止：不算失败。状态栏只写一行短的，完整原因
            // （半成品在哪、不完整）写在上面的信息区里。
            m_infoView->setMarkdownText(bridgeErrorText(payload));
            m_statusLabel->setText(tr("已停止：导入没跑完，半成品不完整，见上面"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("import"),
                                      tr("导入视频"), payload);
        m_infoView->setMarkdownText(bridgeErrorText(payload));
        m_statusLabel->setText(tr("导入失败"));
        return;
    }
    // B2：换视频后旧工程状态要清干净——以前只更新视频信息，
    // mask/前景/alpha 还是上一个片子的，抠像页直接点“开始抠像”
    // 会拿 A 的 mask 抠 B 的片，导出页会把 A 的序列再导一遍；
    // 打点存在全局 settings 里，也会留在新片子上。
    m_project->maskPath.clear();
    m_project->fgPattern.clear();
    m_project->alphaPattern.clear();
    m_project->lastAlphaPath.clear();
    m_project->undoAlphaPath.clear();
    {
        auto settings = RuntimePaths::settings();
        settings.remove(QStringLiteral("mattebox/sam/fg_points"));
        settings.remove(QStringLiteral("mattebox/sam/bg_points"));
        settings.sync();
    }
    m_project->videoPath = payload.value(QStringLiteral("path")).toString();
    m_project->width = payload.value(QStringLiteral("width")).toInt();
    m_project->height = payload.value(QStringLiteral("height")).toInt();
    m_project->fps = payload.value(QStringLiteral("fps")).toDouble();
    m_project->frames = payload.value(QStringLiteral("frames")).toInt();
    m_project->firstFramePath = payload.value(QStringLiteral("first_frame")).toString();
    // 解出的帧文件夹：粗选跟踪要用它。以前导入不回这个字段，
    // 跟踪页只能拿 mask 目录冒充帧目录，全程是错的。
    m_project->frameDir = payload.value(QStringLiteral("frame_dir")).toString();
    if (payload.contains(QStringLiteral("frame_count"))) {
        m_project->frames = payload.value(QStringLiteral("frame_count")).toInt();
    }
    // R13-1：记下这次导入截的范围——帧文件夹里的 frame_0000.png
    // 是原片第 startFrame 帧，粗选/精修页的帧号从 0 开始数截取段。
    // setBusy 已锁住范围旋钮，这里读到的就是发请求时的值。
    m_project->startFrame = m_startFrame->value();
    m_project->endFrame = m_endFrame->value();
    m_project->outDir = QDir(QFileInfo(m_project->videoPath).absolutePath())
                            .filePath(QStringLiteral("mattebox_out"));
    // 结束帧是原片帧号：上限是截取段最后一帧的原片帧号，不是解出的帧数。
    // 以前直接用帧数-1，startFrame>0 时上限就错了（比如从 50 帧起截 101 帧，
    // 上限该是 150 不是 100）。
    m_endFrame->setMaximum(qMax(0, m_project->startFrame + m_project->frames - 1));
    if (!m_project->firstFramePath.isEmpty()) {
        const QPixmap pix(m_project->firstFramePath);
        if (!pix.isNull()) {
            m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                                   Qt::SmoothTransformation));
            m_preview->setImageSize(QSize(m_project->width, m_project->height));
        }
    }
    const double duration = payload.value(QStringLiteral("duration")).toDouble();
    const QString durationText = duration > 0
        ? QString::number(duration, 'f', 1) + QStringLiteral(" 秒")
        : QStringLiteral("未知（读不到时长）");
    QString info = QStringLiteral("已导入：%1\n\n分辨率：%2 x %3\n帧率：%4\n帧数：%5\n时长：%6\n编码：%7\n帧文件夹：%8")
                       .arg(m_project->videoPath)
                       .arg(m_project->width)
                       .arg(m_project->height)
                       .arg(m_project->fps, 0, 'f', 2)
                       .arg(m_project->frames)
                       .arg(durationText)
                       .arg(payload.value(QStringLiteral("codec")).toString())
                       .arg(m_project->frameDir);
    const QString warning = payload.value(QStringLiteral("warning")).toString();
    if (!warning.isEmpty()) {
        info += QStringLiteral("\n\n注意：%1").arg(warning);
    }
    m_infoView->setMarkdownText(info);
    m_statusLabel->setText(tr("导入完成，去粗选页打点"));
}

// ------------------------------------------------------------------ 粗选页
SelectPage::SelectPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    auto *layout = new QVBoxLayout(this);
    m_preview = new PreviewLabel(this);
    m_preview->setToolTip(tr("左键前景点（绿），右键背景点（红）。跟丢了在丢的那帧补点。"));
    m_modelCombo = new QComboBox(this);
    m_modelCombo->setToolTip(tr("模型：SAM2 各档。默认 base_plus（平衡，5060 Ti 推荐）。"));
    m_pointsList = new QListWidget(this);
    m_pointsList->setToolTip(tr("已打的点：绿=前景，红=背景。"));
    m_pointX = new QSpinBox(this);
    m_pointX->setRange(0, 100000);
    m_pointY = new QSpinBox(this);
    m_pointY->setRange(0, 100000);
    m_boxX1 = new QSpinBox(this);
    m_boxX1->setRange(0, 100000);
    m_boxY1 = new QSpinBox(this);
    m_boxY1->setRange(0, 100000);
    m_boxX2 = new QSpinBox(this);
    m_boxX2->setRange(0, 100000);
    m_boxY2 = new QSpinBox(this);
    m_boxY2->setRange(0, 100000);
    // 打点帧：跟丢了在丢的那帧补点（B18）。以前 frame_idx 写死 0，
    // 所有点都打在第 0 帧，文档却写“在丢的那帧补一个点”，做不到。
    m_frameSpin = new QSpinBox(this);
    m_frameSpin->setRange(0, 1000000);
    m_frameSpin->setToolTip(tr("打点帧：第几帧有问题就在第几帧补点。改了它预览会切到那帧。"));
    m_threshold = new QDoubleSpinBox(this);
    // 桥允许 -10 到 10（SAM2 logits 的范围）；以前界面只给 0-1，
    // 想调负阈值调不了。范围跟桥对齐。
    m_threshold->setRange(-10.0, 10.0);
    m_threshold->setSingleStep(0.05);
    m_threshold->setToolTip(tr("mask 阈值（threshold）：SAM2 logits 大于它才算前景。默认 0.0；mask 太胖调高。范围 -10 到 10。"));
    m_fillHole = new QCheckBox(tr("填洞（fill_hole）"), this);
    m_fillHole->setToolTip(tr("填洞：mask 里的小洞自动填上。默认开。"));
    m_nonOverlap = new QCheckBox(tr("多目标不重叠（non_overlap_masks）"), this);
    m_nonOverlap->setToolTip(tr("多目标不重叠：两个目标的 mask 不互相盖。Phase 2 接入，本版先置灰。"));
    m_nonOverlap->setEnabled(false);
    m_directionCombo = new QComboBox(this);
    m_directionCombo->addItems({tr("双向"), tr("向前"), tr("向后")});
    m_directionCombo->setToolTip(tr("跟踪方向：默认双向，前后都传。Phase 2 接入，本版只向前跟踪，先置灰。"));
    m_directionCombo->setEnabled(false);

    // 状态 label 要先建：任务栏（停止 + 导出日志）要往它上面写字。
    m_statusLabel = new QLabel(tr("就绪：先导入视频，再来打点"), this);
    auto *toolbar = new QHBoxLayout();
    QAction *trackAction = nullptr;
    m_trackButton = makeButton(&trackAction, tr("开始跟踪（Ctrl+R）"),
                               tr("用已打的点/框跑全片跟踪，出硬 mask。"), true, this);
    m_resetButton = makeButton(nullptr, tr("重置"),
                               tr("清空已打的点和框，恢复默认参数。"), true, this);
    toolbar->addWidget(m_trackButton);
    toolbar->addWidget(m_resetButton);
    toolbar->addWidget(new MatteTaskBar(m_bridge, QStringLiteral("select"),
                                        m_statusLabel, this));
    toolbar->addStretch();

    layout->addWidget(m_preview, 1);
    layout->addLayout(labeledRow(tr("模型"), m_modelCombo,
                                 tr("模型：SAM2 各档。默认 base_plus（平衡，5060 Ti 推荐）。")));
    layout->addLayout(labeledRow(tr("打点帧"), m_frameSpin,
                                 tr("打点帧：第几帧有问题就在第几帧补点。改了它预览会切到那帧。")));
    layout->addWidget(m_pointsList);
    auto *pointRow = new QHBoxLayout();
    pointRow->addWidget(new QLabel(tr("点坐标")));
    pointRow->addWidget(m_pointX);
    pointRow->addWidget(m_pointY);
    auto *addPointButton = makeButton(nullptr, tr("加前景点"),
                                      tr("按上面坐标加一个前景点。"), true, this);
    pointRow->addWidget(addPointButton);
    auto *clearButton = makeButton(nullptr, tr("清空点"),
                                   tr("清空已打的点和框。"), true, this);
    pointRow->addWidget(clearButton);
    pointRow->addStretch();
    layout->addLayout(pointRow);
    auto *boxRow = new QHBoxLayout();
    boxRow->addWidget(new QLabel(tr("框选（x1 y1 x2 y2）")));
    boxRow->addWidget(m_boxX1);
    boxRow->addWidget(m_boxY1);
    boxRow->addWidget(m_boxX2);
    boxRow->addWidget(m_boxY2);
    boxRow->addStretch();
    layout->addLayout(boxRow);
    layout->addLayout(labeledRow(tr("mask 阈值（threshold）"), m_threshold,
                                 tr("mask 阈值（threshold）：SAM2 logits 大于它才算前景。默认 0.0；mask 太胖调高。范围 0-1。")));
    auto *checkRow = new QHBoxLayout();
    checkRow->addWidget(m_fillHole);
    checkRow->addWidget(m_nonOverlap);
    checkRow->addStretch();
    layout->addLayout(checkRow);
    layout->addLayout(labeledRow(tr("跟踪方向"), m_directionCombo,
                                 tr("跟踪方向：默认双向，前后都传。")));
    layout->addLayout(toolbar);
    layout->addWidget(m_statusLabel);

    connect(m_frameSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SelectPage::onFrameChanged);
    connect(m_preview, &PreviewLabel::pointClicked, this,
            &SelectPage::onPointClicked);
    connect(addPointButton, &ActionButton::clicked, this,
            &SelectPage::onAddPointClicked);
    connect(clearButton, &ActionButton::clicked, this,
            &SelectPage::onClearPointsClicked);
    connect(m_trackButton, &ActionButton::clicked, this,
            &SelectPage::onTrackClicked);
    connect(m_resetButton, &ActionButton::clicked, this,
            &SelectPage::onResetClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &SelectPage::onBridgeRequestFinished);
    auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+R")), this);
    connect(shortcut, &QShortcut::activated, this, &SelectPage::onTrackClicked);
    loadParams();
    loadPoints();
    // 参数和框坐标改了就存：页面切换会销毁本页，不存就丢了。
    connect(m_frameSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SelectPage::saveParams);
    connect(m_pointX, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SelectPage::saveParams);
    connect(m_pointY, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &SelectPage::saveParams);
    connect(m_threshold, QOverload<double>::of(&QDoubleSpinBox::valueChanged),
            this, &SelectPage::saveParams);
    connect(m_fillHole, &QCheckBox::toggled, this, &SelectPage::saveParams);
    connect(m_nonOverlap, &QCheckBox::toggled, this, &SelectPage::saveParams);
    connect(m_directionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SelectPage::saveParams);
    connect(m_modelCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &SelectPage::saveParams);
    for (QSpinBox *box : {m_boxX1, m_boxY1, m_boxX2, m_boxY2}) {
        connect(box, QOverload<int>::of(&QSpinBox::valueChanged),
                this, &SelectPage::saveParams);
    }
    refreshModels();
    if (!m_project->firstFramePath.isEmpty()) {
        const QPixmap pix(m_project->firstFramePath);
        if (!pix.isNull()) {
            m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                                   Qt::SmoothTransformation));
            m_preview->setImageSize(QSize(m_project->width, m_project->height));
        }
    }
}

void SelectPage::loadParams() {
    m_frameSpin->setValue(settingsValue("mattebox/sam/frame_idx", 0).toInt());
    m_threshold->setValue(settingsValue("mattebox/sam/threshold", 0.0).toDouble());
    m_fillHole->setChecked(settingsValue("mattebox/sam/fill_hole", true).toBool());
    m_nonOverlap->setChecked(settingsValue("mattebox/sam/non_overlap", true).toBool());
    m_directionCombo->setCurrentIndex(
        settingsValue("mattebox/sam/direction", 0).toInt());
    // B22：点坐标输入框以前从不保存，切页回来就丢了。
    m_pointX->setValue(settingsValue("mattebox/sam/point_x", 0).toInt());
    m_pointY->setValue(settingsValue("mattebox/sam/point_y", 0).toInt());
    m_boxX1->setValue(settingsValue("mattebox/sam/box_x1", 0).toInt());
    m_boxY1->setValue(settingsValue("mattebox/sam/box_y1", 0).toInt());
    m_boxX2->setValue(settingsValue("mattebox/sam/box_x2", 0).toInt());
    m_boxY2->setValue(settingsValue("mattebox/sam/box_y2", 0).toInt());
}

void SelectPage::saveParams() {
    setSettingsValue("mattebox/sam/frame_idx", m_frameSpin->value());
    setSettingsValue("mattebox/sam/point_x", m_pointX->value());
    setSettingsValue("mattebox/sam/point_y", m_pointY->value());
    setSettingsValue("mattebox/sam/threshold", m_threshold->value());
    setSettingsValue("mattebox/sam/fill_hole", m_fillHole->isChecked());
    setSettingsValue("mattebox/sam/non_overlap", m_nonOverlap->isChecked());
    setSettingsValue("mattebox/sam/direction", m_directionCombo->currentIndex());
    // 模型下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的模型。
    const QString model = m_modelCombo->currentData().toString();
    if (!model.isEmpty()) {
        setSettingsValue("mattebox/sam/model", model);
    }
    setSettingsValue("mattebox/sam/box_x1", m_boxX1->value());
    setSettingsValue("mattebox/sam/box_y1", m_boxY1->value());
    setSettingsValue("mattebox/sam/box_x2", m_boxX2->value());
    setSettingsValue("mattebox/sam/box_y2", m_boxY2->value());
}

// 打点持久化：页面切换会销毁本页，点存在 settings 里，下次打开还原。
// 格式："x,y;x,y"，前景和背景各存一串。
void SelectPage::savePoints() {
    auto encode = [](const QList<QPoint> &pts) {
        QStringList parts;
        for (const QPoint &p : pts) {
            parts.append(QStringLiteral("%1,%2").arg(p.x()).arg(p.y()));
        }
        return parts.join(QStringLiteral(";"));
    };
    setSettingsValue("mattebox/sam/fg_points", encode(m_fgPoints));
    setSettingsValue("mattebox/sam/bg_points", encode(m_bgPoints));
}

void SelectPage::loadPoints() {
    auto decode = [](const QString &s, QList<QPoint> *out) {
        if (s.isEmpty()) {
            return;
        }
        for (const QString &part : s.split(QStringLiteral(";"))) {
            const QStringList xy = part.split(QStringLiteral(","));
            if (xy.size() == 2) {
                out->append(QPoint(xy[0].toInt(), xy[1].toInt()));
            }
        }
    };
    decode(settingsValue("mattebox/sam/fg_points", QString()).toString(), &m_fgPoints);
    decode(settingsValue("mattebox/sam/bg_points", QString()).toString(), &m_bgPoints);
    for (const QPoint &p : m_fgPoints) {
        m_pointsList->addItem(QStringLiteral("前景 (%1, %2)").arg(p.x()).arg(p.y()));
    }
    for (const QPoint &p : m_bgPoints) {
        m_pointsList->addItem(QStringLiteral("背景 (%1, %2)").arg(p.x()).arg(p.y()));
    }
    m_preview->setPoints(m_fgPoints, m_bgPoints);
}

void SelectPage::refreshModels() {
    if (m_pendingRequest != -1) {
        return;
    }
    sendWithRetry(this, [this] {
        if (m_pendingRequest != -1 || !m_bridge->isRunning()) {
            return 0;  // 有别的请求在跑，或桥没起来：别发也别重试
        }
        m_pendingAction = QStringLiteral("loadModels");
        m_pendingRequest = m_bridge->sendRequest(QStringLiteral("getModelStatus"), {});
        return m_pendingRequest;
    });
}

void SelectPage::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    // R13-1：打点帧是截取段里的相对帧号（0 = 截取段第一帧），上限是
    // 解出来的帧数，不是 1000000——以前旋钮能拨到不存在的帧号，
    // 点“开始跟踪”就一路发到 SAM2 里才炸，报错还是英文 traceback。
    // 截了范围时提示里写清偏移，免得用户按原片帧号找帧。
    if (m_project->frames > 0) {
        m_frameSpin->setMaximum(m_project->frames - 1);
    }
    QString tip = tr("打点帧：第几帧有问题就在第几帧补点。改了它预览会切到那帧。");
    if (m_project->startFrame > 0) {
        tip += tr("注意：这段是从原片第 %1 帧开始截的，帧号从 0 开始数——"
                  "第 0 帧就是原片第 %1 帧。")
                   .arg(m_project->startFrame);
    }
    m_frameSpin->setToolTip(tip);
}

void SelectPage::onFrameChanged(int frame) {
    // 打点帧变了，预览切到那帧（帧文件夹里 frame_%04d.png）。
    // 以前没有帧选择器，所有点都只能打在第 0 帧。
    if (m_project->frameDir.isEmpty()) {
        return;
    }
    const QString path = QDir(m_project->frameDir)
                             .filePath(QStringLiteral("frame_%04d.png").arg(frame));
    const QPixmap pix(path);
    if (!pix.isNull()) {
        m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation));
        m_preview->setImageSize(QSize(m_project->width, m_project->height));
    }
}

void SelectPage::onPointClicked(const QPoint &pos, bool foreground) {
    if (foreground) {
        m_fgPoints.append(pos);
    } else {
        m_bgPoints.append(pos);
    }
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    m_pointsList->addItem(QStringLiteral("%1 (%2, %3)")
                              .arg(foreground ? tr("前景") : tr("背景"))
                              .arg(pos.x())
                              .arg(pos.y()));
    savePoints();  // 切页会销毁本页，打了点就存
}

void SelectPage::onAddPointClicked() {
    onPointClicked(QPoint(m_pointX->value(), m_pointY->value()), true);
}

void SelectPage::onClearPointsClicked() {
    m_fgPoints.clear();
    m_bgPoints.clear();
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    m_pointsList->clear();
    savePoints();
}

void SelectPage::onTrackClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->videoPath.isEmpty()) {
        m_statusLabel->setText(tr("先去导入页导入视频"));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("NO_VIDEO"),
                                 tr("先去导入页导入视频，再来跟踪。"));
        return;
    }
    if (m_fgPoints.isEmpty() && m_boxX2->value() <= m_boxX1->value()) {
        m_statusLabel->setText(tr("先在图上点一下人（左键前景），或填一个框"));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("NO_POINTS"),
                                 tr("先在图上点一下人（左键前景），或填一个框，再点开始跟踪。"));
        return;
    }
    // R13-1：打点帧超出范围在这里拦，别发到桥里让 SAM2 炸英文错——
    // 精修页早就这么拦了，粗选页一直漏着。帧号是截取段里的相对帧号。
    const int frame = m_frameSpin->value();
    if (frame < 0 || (m_project->frames > 0 && frame >= m_project->frames)) {
        m_statusLabel->setText(tr("打点帧号超出范围：这段片子共 %1 帧（0 到 %2）")
                                   .arg(m_project->frames)
                                   .arg(m_project->frames - 1));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("FRAME_OUT_OF_RANGE"),
                                 tr("打点帧号 %1 超出范围：这段片子共 %2 帧（0 到 %3）。")
                                     .arg(frame).arg(m_project->frames)
                                     .arg(m_project->frames - 1));
        return;
    }
    saveParams();
    QJsonObject params;
    params[QStringLiteral("window")] = QStringLiteral("粗选");
    params[QStringLiteral("video")] = m_project->videoPath;
    // 帧文件夹是导入页解出来的：以前没发这个字段，runner 一定报
    // “没有帧文件夹”，导入→跟踪全程走不通。
    if (m_project->frameDir.isEmpty()) {
        m_statusLabel->setText(tr("没有帧文件夹：先去导入页重新导入一次视频（导入时会解帧）"));
        MatteBoxErrorLog::record(QStringLiteral("select"), tr("开始跟踪"),
                                 QStringLiteral("NO_FRAME_DIR"),
                                 tr("没有帧文件夹：先去导入页重新导入一次视频（导入时会解帧）。"));
        return;
    }
    params[QStringLiteral("frame_dir")] = m_project->frameDir;
    params[QStringLiteral("frame_idx")] = m_frameSpin->value();
    params[QStringLiteral("obj_id")] = 1;
    // B6：桥要拿原片尺寸把代理 mask 放大回来，没这两个数就没法放大。
    params[QStringLiteral("video_width")] = m_project->width;
    params[QStringLiteral("video_height")] = m_project->height;
    params[QStringLiteral("model")] = m_modelCombo->currentData().toString();
    params[QStringLiteral("threshold")] = m_threshold->value();
    params[QStringLiteral("fill_hole")] = m_fillHole->isChecked();
    params[QStringLiteral("out_dir")] =
        QDir(m_project->outDir).filePath(QStringLiteral("masks"));
    QJsonArray points;
    QJsonArray labels;
    for (const QPoint &p : m_fgPoints) {
        QJsonArray pair;
        pair.append(p.x());
        pair.append(p.y());
        points.append(pair);
        labels.append(1);
    }
    for (const QPoint &p : m_bgPoints) {
        QJsonArray pair;
        pair.append(p.x());
        pair.append(p.y());
        points.append(pair);
        labels.append(0);
    }
    if (!points.isEmpty()) {
        params[QStringLiteral("points")] = points;
        params[QStringLiteral("labels")] = labels;
    }
    if (m_boxX2->value() > m_boxX1->value() && m_boxY2->value() > m_boxY1->value()) {
        QJsonArray box;
        box.append(m_boxX1->value());
        box.append(m_boxY1->value());
        box.append(m_boxX2->value());
        box.append(m_boxY2->value());
        params[QStringLiteral("box")] = box;
    }
    m_pendingAction = QStringLiteral("track");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("sam2Track"), params,
                                             3600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void SelectPage::onResetClicked() {
    // B22：以前只重置阈值/填洞/不重叠/方向，模型下拉和框坐标都不动，
    // 却提示“已重置为默认值”，是假话。
    onClearPointsClicked();
    m_frameSpin->setValue(0);
    m_pointX->setValue(0);
    m_pointY->setValue(0);
    m_boxX1->setValue(0);
    m_boxY1->setValue(0);
    m_boxX2->setValue(0);
    m_boxY2->setValue(0);
    m_threshold->setValue(0.0);
    m_fillHole->setChecked(true);
    m_nonOverlap->setChecked(true);
    m_directionCombo->setCurrentIndex(0);
    const int idx = m_modelCombo->findData(QStringLiteral("sam2.1_hiera_base_plus"));
    if (idx >= 0) {
        m_modelCombo->setCurrentIndex(idx);
    }
    saveParams();
    m_statusLabel->setText(tr("已重置为默认值"));
}

void SelectPage::setBusy(bool busy) {
    m_trackButton->setEnabled(!busy);
    m_statusLabel->setText(busy ? tr("正在跟踪全片…") : tr("就绪"));
}

void SelectPage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (m_pendingAction == QStringLiteral("loadModels")) {
        if (!ok) {
            MatteBoxErrorLog::recordError(QStringLiteral("select"),
                                         tr("读模型列表"), payload);
        }
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = settingsValue("mattebox/sam/model",
                                                "sam2.1_hiera_base_plus").toString();
            for (const QJsonValue &v : models) {
                const QJsonObject m = v.toObject();
                if (m.value(QStringLiteral("module")).toString() != QStringLiteral("sam2")) {
                    continue;
                }
                // B19：EfficientTAM / SAM3 在 Phase 1 的 SAM2 runner 里
                // 跑不了，别放进下拉让用户下完才报错。
                if (!m.value(QStringLiteral("supported")).toBool(true)) {
                    continue;
                }
                const QString label = QStringLiteral("%1（%2）%3")
                                          .arg(m.value(QStringLiteral("name")).toString(),
                                               m.value(QStringLiteral("remark")).toString(),
                                               m.value(QStringLiteral("installed")).toBool()
                                                   ? QString()
                                                   : tr("（未下载）"));
                m_modelCombo->addItem(label, m.value(QStringLiteral("id")).toString());
                if (m.value(QStringLiteral("id")).toString() == saved) {
                    m_modelCombo->setCurrentIndex(m_modelCombo->count() - 1);
                }
            }
            if (m_modelCombo->count() == 0) {
                m_modelCombo->addItem(tr("没有可用模型（桥没回模型列表）"), QString());
            }
        }
        return;
    }
    if (!ok) {
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            // 用户点的停止：不算失败，半成品信息在桥回的消息里。
            m_statusLabel->setText(tr("已停止：跟踪没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("select"),
                                      tr("开始跟踪"), payload);
        // 以前只写“跟踪失败”，桥给的原因全吞了，用户不知道缺什么。
        m_statusLabel->setText(tr("跟踪失败：%1").arg(bridgeErrorText(payload)));
        return;
    }
    const QJsonArray masks = payload.value(QStringLiteral("masks")).toArray();
    if (!masks.isEmpty()) {
        m_project->maskPath = masks.first().toString();
        // 注意：frameDir 是导入页解出的帧文件夹，不要改成 mask 目录。
    }
    m_statusLabel->setText(tr("跟踪完成：%1 帧，第一帧 mask 已交给抠像页")
                               .arg(payload.value(QStringLiteral("frames")).toInt()));
}
