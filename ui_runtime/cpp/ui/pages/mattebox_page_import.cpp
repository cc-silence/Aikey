// 导入页实现：选视频、抽帧。

#include "mattebox_page_import.h"
#include "mattebox_page_utils.h"
#include "mattebox_param_card.h"
#include "mattebox_page_shell.h"
#include "mattebox_task_bar.h"
#include "mattebox_tool_bar.h"
#include <QJsonArray>

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../windows/mattebox_shortcuts.h"
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPixmap>
#include <QKeySequence>
#include <QMimeData>
#include <QList>
#include <QRegularExpression>
#include <QShortcut>
#include <QUrl>
#include <QVBoxLayout>

// ------------------------------------------------------------------ 导入页
ImportPage::ImportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    setAcceptDrops(true);
    // 状态 label 要先建：任务栏（停止 + 导出日志）要往它上面写字。
    m_statusLabel = new QLabel(tr("就绪"), this);
    // 第 3 轮：左上那行横向工具栏（选择视频 / 导入图片序列 / 停止 /
    // 导出日志）整个拿掉，抠像页 v5 也是这么做的。开始按钮在时间轴行
    // 最右（绿色“▶ 选择视频”），停止是它旁边的“取消”，导出日志在
    // 查看器顶栏最右；MatteTaskBar 只留逻辑（不占布局、不显示），
    // “取消”调它的 requestStop() 走同一条停止协议。
    m_taskBar = new MatteTaskBar(m_bridge, QStringLiteral("import"),
                                 m_statusLabel, this);
    m_taskBar->setVisible(false);

    m_preview = new PageShared::CompareViewer(this);
    m_preview->setToolTip(tr("第一帧预览：确认导入的视频没错，再去粗选页打点。"));
    // 导入页只看原片：单窗口，B 永远是空的，A/B 擦除的竖线没意义。
    m_preview->setMode(PageShared::CompareViewer::Single);
    m_preview->setExportLogVisible(true);  // 导出日志在顶栏最右
    // 竖工具栏（悬浮在查看器画面右侧）：导入页的 5 个动作，
    // 都是点一下就做的动作，不保持选中。
    m_preview->setTools({
        {QStringLiteral("import-video"), QStringLiteral("import"),
         tr("选择视频"), tr("打开文件对话框选 MP4 / MOV / AVI / MKV。"),
         QStringLiteral("Ctrl+O"), true, false},
        {QStringLiteral("import-sequence"), QStringLiteral("frames"),
         tr("导入图片序列"), tr("选一个图片序列文件夹（PNG / JPG / EXR 帧，按文件名排序）。"
                                "也可以直接把文件夹拖进来。"),
         QString(), true, false},
        {QStringLiteral("detect-sequence"), QStringLiteral("file"),
         tr("序列识别"), tr("检查已选文件夹里的序列帧：共几帧、首尾帧号、有没有缺帧。"),
         QString(), true, false},
        {QStringLiteral("open-folder"), QStringLiteral("folder"),
         tr("打开素材文件夹"), tr("在文件管理器里打开当前素材所在的文件夹。"),
         QString(), true, false},
        {QStringLiteral("clear-material"), QStringLiteral("trash"),
         tr("清除已导入素材"), tr("清掉当前导入的视频，回到没导入的状态；"
                                  "磁盘上的视频文件不动。"),
         QString(), true, false},
    });
    connect(m_preview, &PageShared::CompareViewer::toolActivated, this,
            [this](const QString &id) {
                if (id == QStringLiteral("import-video")) {
                    onChooseClicked();
                } else if (id == QStringLiteral("import-sequence")) {
                    onChooseSequenceClicked();
                } else if (id == QStringLiteral("detect-sequence")) {
                    onDetectSequenceClicked();
                } else if (id == QStringLiteral("open-folder")) {
                    onOpenMaterialFolderClicked();
                } else if (id == QStringLiteral("clear-material")) {
                    onClearMaterialClicked();
                }
            });
    connect(m_preview, &PageShared::CompareViewer::exportLogClicked, this,
            &ImportPage::onExportLogClicked);
    // 导入信息只占一行小字 + 一个按钮：以前的大信息框（MarkdownView）
    // 大半是空白，浪费画面，拿掉了。失败原因也写进这一行，不另开框。
    // 和“视频”卡里的提示一样走公用 makeHintLabel（12px、行距 160%）。
    m_importLine = PageShared::makeHintLabel(
        tr("还没有导入视频：把视频拖进来，或点时间轴最右“▶ 选择视频”。"), this);
    m_goSelectButton = PageShared::makeButton(
        nullptr, tr("去粗选页打点"),
        tr("视频已导入，去粗选页给第一帧打点、跟踪出 mask。"), false, this);
    m_proxyCombo = new OptionSelect(this);
    m_proxyCombo->addItems({tr("原片"), tr("1/2 分辨率"), tr("1/4 分辨率")});
    m_proxyCombo->setToolTip(tr("代理模式：4K 先用 1/2 或 1/4 预览，导出再用原片。"));
    m_startFrame = new NumberInput(this);
    m_startFrame->setRange(0, 1000000);
    m_startFrame->setToolTip(tr("开始帧：导入时只截从这帧开始的原片范围。导入后锁住，改了请重新导入。"));
    m_endFrame = new NumberInput(this);
    m_endFrame->setRange(-1, 1000000);
    m_endFrame->setSpecialValueText(tr("到结尾"));
    m_endFrame->setValue(-1);
    m_endFrame->setToolTip(tr("结束帧：导入时只截到这帧为止的原片范围。-1（到结尾）= 整段都处理。超过 10 秒先切段。导入后锁住，改了请重新导入。"));
    // 界面重设计：中间大画面 + 底部时间轴，右边卡片放导入参数，信息行在画面下面。
    // 骨架是公用的 makePageShell（中间 + 右边 280px 参数区），别各写一份。
    PageShared::PageShell shell = PageShared::makePageShell(this);
    auto *centre = new QVBoxLayout();
    centre->setSpacing(8);
    centre->addWidget(m_preview, 1);
    m_timeline = new PageShared::TimelineBar(this);
    // 导入页的主按钮是绿色“▶ 选择视频”（打开文件对话框）；
    // 跑起来没有“暂停/继续”，只有导入进行中能点的“✕ 取消”。
    m_timeline->setPrimaryLabels(tr("▶ 选择视频"),
        tr("选择视频文件导入。也可以直接把视频拖到大画面上。"),
        QString(), QString(), QString(), QString(),
        tr("✕ 取消"), tr("取消导入：停掉正在解帧的任务。"));
    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryIdle);
    connect(m_timeline, &PageShared::TimelineBar::primaryStartClicked, this,
            &ImportPage::onChooseClicked);
    connect(m_timeline, &PageShared::TimelineBar::primaryCancelClicked, this,
            [this] { if (m_taskBar) { m_taskBar->requestStop(); } });
    connect(m_timeline, &PageShared::TimelineBar::rangeChanged, this,
            &ImportPage::onTimelineRangeChanged);
    centre->addWidget(m_timeline);
    auto *importRow = new QHBoxLayout();
    importRow->addWidget(m_importLine, 1);
    importRow->addWidget(m_goSelectButton);
    centre->addLayout(importRow);
    centre->addWidget(m_statusLabel);
    shell.centre->setLayout(centre);

    QVBoxLayout *videoCard = nullptr;
    auto *videoCardBox = PageShared::makeParamCard(tr("视频"), this, &videoCard);
    // 提示文字统一走公用 makeHintLabel：12px、次要色、行距 160%，
    // 别再各处自己 new QLabel 写说明（CC 2026-12-11 14:05：
    // 以前 14px、行距紧，看着拥挤不舒适）。
    auto *videoTip = PageShared::makeHintLabel(
        tr("把视频拖进来，或点时间轴最右“▶ 选择视频”。\n"
           "支持 MP4 / MOV / AVI / MKV 视频，"
           "也支持 PNG / JPG / EXR 图片序列。"),
        this);
    videoCard->addWidget(videoTip);
    m_videoInfo = new QLabel(this);
    PageShared::styleHintLabel(m_videoInfo);
    videoCard->addWidget(m_videoInfo);
    m_sequenceInfo = new QLabel(this);
    PageShared::styleHintLabel(m_sequenceInfo);
    videoCard->addWidget(m_sequenceInfo);
    shell.rightContent->addWidget(videoCardBox);
    QVBoxLayout *proxyCard = nullptr;
    auto *proxyCardBox = PageShared::makeParamCard(tr("代理与截取范围"), this, &proxyCard);
    proxyCard->addLayout(PageShared::labeledRow(tr("代理模式"), m_proxyCombo,
                                 tr("代理模式：4K 先用 1/2 或 1/4 预览，导出再用原片。")));
    // 帧范围拆成两行（开始帧 / 结束帧），一行放两个大数字框在 280
    // 像素卡片里会溢出到卡片外面（截图里“到结尾”被窗口边裁掉）。
    // 注意：这里是导入时截的原片范围，不是时间轴的处理范围——
    // 时间轴入/出点是截取段里的处理范围，记在工程 rangeIn/rangeOut，
    // 两处是不同坐标系，别混成一个。
    proxyCard->addLayout(PageShared::labeledRow(tr("开始帧"), m_startFrame,
                                 tr("开始帧：导入时只截从这帧开始的原片范围。导入后锁住，改了请重新导入。")));
    proxyCard->addLayout(PageShared::labeledRow(tr("结束帧"), m_endFrame,
                                 tr("结束帧：导入时只截到这帧为止的原片范围。-1（到结尾）= 整段都处理。超过 10 秒先切段。导入后锁住，改了请重新导入。")));
    shell.rightContent->addWidget(proxyCardBox);
    shell.rightContent->addStretch();
    // 别的页的大画面上拖进来的文件：主窗口先收下、切到导入页，
    // 这里取走就导，别留着下次重进又导一遍。
    if (m_project && !m_project->pendingDropPaths.isEmpty()) {
        const QStringList dropped = m_project->pendingDropPaths;
        m_project->pendingDropPaths.clear();
        if (dropped.size() == 1) {
            // 一张图片单独拖进来：当 1 帧的序列导，别当视频去解（会报没有视频流）。
            const QString suffix = QFileInfo(dropped.first()).suffix().toLower();
            if (suffix == QStringLiteral("png") || suffix == QStringLiteral("jpg") ||
                suffix == QStringLiteral("jpeg") || suffix == QStringLiteral("exr")) {
                importVideo(QFileInfo(dropped.first()).absolutePath(), dropped);
            } else {
                importVideo(dropped.first());
            }
        } else {
            importVideo(QFileInfo(dropped.first()).absolutePath(), dropped);
        }
    }
    connect(m_goSelectButton, &ActionButton::clicked, this,
            [this] { emit goSelectPageRequested(); });
    connect(m_timeline, &PageShared::TimelineBar::frameChanged, this,
            &ImportPage::onTimelineFrameChanged);
    // 大画面（CompareViewer 的画布）自己接拖放：拖到画面上会发
    // fileDropped，不经过页面的 dropEvent——这里接上，走同一套处理。
    // 不接的话，拖到画面上就静默丢了（第 3 轮新加画布拖放时的回归）。
    connect(m_preview, &PageShared::CompareViewer::fileDropped, this,
            &ImportPage::handleDroppedPaths);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &ImportPage::onBridgeRequestFinished);
    // Ctrl+O 只在主窗口注册一份（这里再注册会 ambiguous 两边都不触发）。
    // 页面切换会销毁本页：代理和帧范围改了就存，下次打开还是上次的值。
    loadParams();
    // 切页重建：如果工程里已经有导入的视频，把它显示出来，别只剩
    // “还没有导入视频”（第 27 轮截图复查发现：切走再切回就丢了显示，
    // 粗选页却还能看到首帧，工程本身没丢）。
    if (!m_project->videoPath.isEmpty()) {
        showImportedVideo();
    }
    connect(m_proxyCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ImportPage::saveParams);
    connect(m_startFrame, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &ImportPage::saveParams);
    connect(m_endFrame, QOverload<int>::of(&QSpinBox::valueChanged),
            this, &ImportPage::saveParams);
}

void ImportPage::onTimelineFrameChanged(int frame) {
    if (m_project->frameDir.isEmpty()) {
        return;
    }
    QString name = QStringLiteral("frame_%04d.png");
    name.replace(QStringLiteral("%04d"),
                 QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
    const QPixmap pix(QDir(m_project->frameDir).filePath(name));
    if (!pix.isNull()) {
        m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation));
        m_preview->setImageSize(pix.size());
    }
}

void ImportPage::loadParams() {
    m_proxyCombo->setCurrentIndex(
        PageShared::settingsValue("mattebox/import/proxy", 0).toInt());
    m_startFrame->setValue(PageShared::settingsValue("mattebox/import/start_frame", 0).toInt());
    m_endFrame->setValue(PageShared::settingsValue("mattebox/import/end_frame", -1).toInt());
}

void ImportPage::saveParams() {
    PageShared::setSettingsValue("mattebox/import/proxy", m_proxyCombo->currentIndex());
    PageShared::setSettingsValue("mattebox/import/start_frame", m_startFrame->value());
    PageShared::setSettingsValue("mattebox/import/end_frame", m_endFrame->value());
}

void ImportPage::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void ImportPage::dropEvent(QDropEvent *event) {
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile()) {
            paths.append(url.toLocalFile());
        } else if (!url.isEmpty()) {
            paths.append(url.toString());
        }
    }
    handleDroppedPaths(paths);
}

void ImportPage::handleDroppedPaths(const QStringList &paths) {
    // 浏览器里拖下来的在线视频只有网址、没有本地文件：导不了，
    // 明说先下载到本地再拖，别等桥去读一个网址。
    QStringList localPaths;
    for (const QString &path : paths) {
        if (!path.startsWith(QStringLiteral("http://")) &&
            !path.startsWith(QStringLiteral("https://"))) {
            localPaths.append(path);
        }
    }
    if (localPaths.isEmpty()) {
        m_statusLabel->setText(tr("浏览器里的在线视频要先下载到本地再拖进来，"
                                  "直接拖网址导不了。"));
        return;
    }
    static const QStringList kVideoSuffixes = {QStringLiteral("mp4"),
        QStringLiteral("mov"), QStringLiteral("avi"), QStringLiteral("mkv")};
    static const QStringList kImageSuffixes = {QStringLiteral("png"),
        QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("exr")};
    const QString first = localPaths.first();
    // 文件夹 = 图片序列（按里面的帧排序导）。
    if (QFileInfo(first).isDir()) {
        importVideo(first);
        return;
    }
    const QString suffix = QFileInfo(first).suffix().toLower();
    if (kVideoSuffixes.contains(suffix)) {
        // A-L5：一次拖多个视频，以前一声不吭只导第一个——现在状态栏明说。
        if (localPaths.size() > 1) {
            m_statusLabel->setText(tr("一次拖了 %1 个视频，只导入第一个：%2；"
                                      "想导别的，一个一个拖。")
                                       .arg(localPaths.size())
                                       .arg(QFileInfo(first).fileName()));
        }
        importVideo(first);
        return;
    }
    if (kImageSuffixes.contains(suffix)) {
        // 多张图片 = 图片序列；一张图片 = 只有 1 帧的序列，也能导。
        if (localPaths.size() == 1) {
            importVideo(QFileInfo(first).absolutePath(), localPaths);
        } else {
            importVideo(QFileInfo(first).absolutePath(), localPaths);
        }
        return;
    }
    // B23：以前拖什么都接，拖个音频进来也要等桥走完 ffprobe 才报错。
    // 文件对话框有扩展过滤，拖放也要有。
    m_statusLabel->setText(tr("拖进来的不是视频也不是图片序列：只支持 MP4 / MOV / AVI / MKV，"
                              "或 PNG / JPG / EXR 序列帧。"));
    MatteBoxErrorLog::record(
        QStringLiteral("import"), tr("拖入视频"), QStringLiteral("NOT_A_VIDEO"),
        tr("拖进来的不是视频：只支持 MP4 / MOV / AVI / MKV：%1").arg(first));
}

void ImportPage::onChooseClicked() {
    // Ctrl+O / 文件菜单在导入跑着时也会走到这里：别先弹选文件框，
    // 选完才说上一个还没完。
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("上一个导入还没完，等它跑完再点"));
        return;
    }
    const QString path = QFileDialog::getOpenFileName(
        this, tr("选择视频"), QString(),
        tr("视频 (*.mp4 *.mov *.avi *.mkv);;全部文件 (*)"));
    if (!path.isEmpty()) {
        importVideo(path);
    }
}

void ImportPage::onTimelineRangeChanged(int inFrame, int outFrame) {
    // 时间轴入/出点 = 处理范围（截取段里的帧号），记进工程各页共用。
    // 卡片里的开始帧/结束帧是导入时截的原片范围，不动它。
    if (m_project) {
        m_project->rangeIn = inFrame;
        m_project->rangeOut = outFrame;
    }
}

void ImportPage::onDetectSequenceClicked() {
    // 序列识别：只检查、不导入——看文件夹里到底有几帧、首尾帧号、
    // 中间缺了哪几帧，缺帧的序列导出来会跳帧，先告诉用户。
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("选择要检查的图片序列文件夹"),
        QString(), QFileDialog::ShowDirsOnly);
    if (dir.isEmpty()) {
        return;
    }
    static const QStringList kImageSuffixes = {QStringLiteral("png"),
        QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("exr")};
    QDir folder(dir);
    QStringList files;
    for (const QString &suffix : kImageSuffixes) {
        // 大写扩展名（.PNG/.JPG）也要认，QDir 过滤在 Linux 上分大小写。
        files.append(folder.entryList(
            {QStringLiteral("*.") + suffix,
             QStringLiteral("*.") + suffix.toUpper()},
            QDir::Files, QDir::Name));
    }
    files.removeDuplicates();
    if (files.isEmpty()) {
        m_sequenceInfo->setText(tr("序列识别：这个文件夹里没有 PNG / JPG / EXR 帧。"));
        return;
    }
    QList<int> numbers;
    QRegularExpression numberRe(QStringLiteral("(\\d+)"));
    for (const QString &file : files) {
        QRegularExpressionMatch match = numberRe.match(file);
        if (match.hasMatch()) {
            numbers.append(match.captured(1).toInt());
        }
    }
    if (numbers.isEmpty()) {
        // 文件名里一个数字都没有（a.png 这种）：以前 numbers.first()
        // 直接崩。明说认不出帧号，不崩。
        m_sequenceInfo->setText(
            tr("序列识别：找到 %1 张图片，但文件名里没有帧号数字，"
               "认不出顺序。文件名要带帧号，比如 frame_0001.png。")
                .arg(files.size()));
        return;
    }
    std::sort(numbers.begin(), numbers.end());
    QStringList missing;
    for (int i = 1; i < numbers.size() && missing.size() < 50; ++i) {
        for (int n = numbers[i - 1] + 1; n < numbers[i] && missing.size() < 50; ++n) {
            missing.append(QString::number(n));
        }
    }
    QString text = tr("序列识别：共 %1 帧，帧号 %2 ~ %3")
                       .arg(files.size())
                       .arg(numbers.first())
                       .arg(numbers.last());
    if (!missing.isEmpty()) {
        text += tr("，缺帧：%1%2（导出来会跳帧）")
                    .arg(missing.join(QStringLiteral("、")),
                         missing.size() >= 50 ? tr(" 等") : QString());
    }
    m_sequenceInfo->setText(text);
}

void ImportPage::onOpenMaterialFolderClicked() {
    if (m_project && !m_project->videoPath.isEmpty()) {
        QDesktopServices::openUrl(
            QUrl::fromLocalFile(QFileInfo(m_project->videoPath).absolutePath()));
    } else {
        m_statusLabel->setText(tr("还没导入视频，没有素材文件夹可打开。"));
    }
}

void ImportPage::onClearMaterialClicked() {
    // 第三轮：导入跑着时清素材，工程先被清掉、导入回包又把新视频
    // 写回来，用户以为清了其实没清。忙时直接拦。
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("正在导入，等它跑完或点“取消”再清除素材"));
        return;
    }
    if (!m_project || m_project->videoPath.isEmpty()) {
        m_statusLabel->setText(tr("还没导入视频，不用清除。"));
        return;
    }
    m_project->videoPath.clear();
    m_project->firstFramePath.clear();
    m_project->frameDir.clear();
    m_project->maskPath.clear();
    m_project->fgPattern.clear();
    m_project->alphaPattern.clear();
    m_project->lastAlphaPath.clear();
    m_project->undoAlphaPath.clear();
    m_project->frames = 0;
    m_project->width = 0;
    m_project->height = 0;
    m_project->fps = 25.0;
    m_project->duration = 0;
    m_project->codec.clear();
    m_project->warning.clear();
    m_project->startFrame = 0;
    m_project->endFrame = -1;
    m_project->rangeIn = 0;
    m_project->rangeOut = -1;
    m_preview->setPreviewPixmap(QPixmap());
    m_preview->setImageSize(QSize());
    m_timeline->setFrames(0, QString(), m_project->fps);
    m_importLine->setText(tr("还没有导入视频：把视频拖进来，或点时间轴最右“▶ 选择视频”。"));
    m_videoInfo->clear();
    m_sequenceInfo->clear();
    m_goSelectButton->setEnabled(false);
    setImportOptionsEnabled(true);  // 代理/截取范围重新可改
    m_statusLabel->setText(tr("已清除导入的视频，可以重新导入。"));
}

void ImportPage::onExportLogClicked() {
    PageShared::exportLogFor(QStringLiteral("import"), this, m_statusLabel);
}

void ImportPage::setImportOptionsEnabled(bool enabled) {
    // 导入后锁住：代理/截取范围是导入前设置，导入完改了不会重解，
    // 只会让工程里记的值和实际解出来的帧对不上。改了请重新导入。
    const QString tip = enabled ? QString()
        : tr("导入后锁住：这是导入前设置，改了请重新导入。");
    m_proxyCombo->setEnabled(enabled);
    m_proxyCombo->setToolTip(enabled
        ? tr("代理模式：4K 先用 1/2 或 1/4 预览，导出再用原片。") : tip);
    m_startFrame->setEnabled(enabled);
    m_endFrame->setEnabled(enabled);
    if (!enabled) {
        m_startFrame->setToolTip(tip);
        m_endFrame->setToolTip(tip);
    }
}

void ImportPage::onChooseSequenceClicked() {
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("上一个导入还没完，等它跑完再点"));
        return;
    }
    const QString dir = QFileDialog::getExistingDirectory(
        this, tr("选择图片序列文件夹"),
        QString(), QFileDialog::ShowDirsOnly);
    if (!dir.isEmpty()) {
        importVideo(dir);
    }
}

void ImportPage::importVideo(const QString &path, const QStringList &sequenceFiles) {
    if (m_pendingRequest != -1) {
        m_statusLabel->setText(tr("上一个导入还没完，等它跑完再点"));
        return;
    }
    QJsonObject params;
    params[QStringLiteral("path")] = path;
    if (!sequenceFiles.isEmpty()) {
        QJsonArray files;
        for (const QString &f : sequenceFiles) {
            files.append(f);
        }
        params[QStringLiteral("sequence_files")] = files;
    }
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
    // R13-1：导入进行中把范围/代理也锁住——导入完 project 里记的
    // startFrame/endFrame 是发请求时那两个旋钮的值，导入途中改了
    // 旋钮，记下来的值就和实际解出来的帧对不上，粗选/精修页的帧号
    // 提示会错。
    m_proxyCombo->setEnabled(!busy);
    m_startFrame->setEnabled(!busy);
    m_endFrame->setEnabled(!busy);
    m_timeline->setPrimaryEnabled(!busy);
    // 导入中切 Running，取消按钮才显示（以前永远 Idle，导入中
    // 导航锁死又没取消，只能关窗）。
    m_timeline->setPrimaryState(busy ? PageShared::TimelineBar::PrimaryRunning
                                     : PageShared::TimelineBar::PrimaryIdle);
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
            // 用户点的停止：不算失败。原因写进导入信息行，状态栏只写一行短的。
            m_importLine->setText(PageShared::bridgeErrorText(payload));
            m_statusLabel->setText(tr("已停止：导入没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("import"),
                                      tr("导入视频"), payload);
        m_importLine->setText(PageShared::bridgeErrorText(payload));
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
        // A-M2：换视频后旧框选也得清——以前只清点不清框，旧框还留在
        // 新片子上，点“开始跟踪”直接拿旧框去框新片子。
        settings.remove(QStringLiteral("mattebox/sam/box_x1"));
        settings.remove(QStringLiteral("mattebox/sam/box_y1"));
        settings.remove(QStringLiteral("mattebox/sam/box_x2"));
        settings.remove(QStringLiteral("mattebox/sam/box_y2"));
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
    // 时长/编码/提示也记进工程：切页重建导入页时要靠它们恢复信息区。
    m_project->duration = payload.value(QStringLiteral("duration")).toDouble();
    m_project->codec = payload.value(QStringLiteral("codec")).toString();
    m_project->warning = payload.value(QStringLiteral("warning")).toString();
    showImportedVideo(true);
}

void ImportPage::showImportedVideo(bool resetRange) {
    // 结束帧是原片帧号：上限是截取段最后一帧的原片帧号，不是解出的帧数。
    // 以前直接用帧数-1，startFrame>0 时上限就错了（比如从 50 帧起截 101 帧，
    // 上限该是 150 不是 100）。
    m_endFrame->setMaximum(qMax(0, m_project->startFrame + m_project->frames - 1));
    // A-L12：起始帧旋钮也要按视频长度 clamp——以前上限是写死的
    // 1000000，视频只有 100 帧也能把起始帧拨到 50000，桥再报超范围。
    m_startFrame->setMaximum(qMax(0, m_project->frames - 1));
    if (!m_project->firstFramePath.isEmpty()) {
        const QPixmap pix(m_project->firstFramePath);
        if (!pix.isNull()) {
            m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                                   Qt::SmoothTransformation));
            m_preview->setImageSize(QSize(m_project->width, m_project->height));
        }
    }
    m_timeline->setFrames(m_project->frames, m_project->frameDir, m_project->fps);
    // 新导入才把处理范围重置整段；切页回来重建只恢复工程里记的
    // 范围，以前每次重建都清回全段，别页设的范围一进导入页就丢。
    if (resetRange) {
        m_project->rangeIn = 0;
        m_project->rangeOut = qMax(0, m_project->frames - 1);
    }
    m_timeline->setRange(m_project->rangeIn,
                         m_project->rangeOut < 0 ? qMax(0, m_project->frames - 1)
                                                 : m_project->rangeOut);
    // 导入后把代理/截取范围锁住：改了不会重解，只会让记的值和实际帧对不上。
    setImportOptionsEnabled(false);
    const QString durationText = m_project->duration > 0
        ? QString::number(m_project->duration, 'f', 1) + QStringLiteral("秒")
        : QStringLiteral("时长未知");
    // 视频卡：编码 / 时长 / 文件大小 / 路径（切页重建时靠这些恢复显示）。
    const QFileInfo info(m_project->videoPath);
    const double sizeMb = info.size() / 1048576.0;
    m_videoInfo->setText(tr("编码 %1 · 时长 %2 · 大小 %3 MB\n路径：%4")
                             .arg(m_project->codec.isEmpty() ? tr("未知")
                                                             : m_project->codec)
                             .arg(durationText)
                             .arg(QString::number(sizeMb, 'f', 1))
                             .arg(m_project->videoPath));
    // 导入信息只占一行：文件名 · 分辨率 · 帧率 · 帧数 · 时长；
    // 有提示（如超长建议切段）也缀在这一行后面。
    QString line = tr("已导入 %1 · %2x%3 · %4fps · %5帧 · %6")
                       .arg(QFileInfo(m_project->videoPath).fileName())
                       .arg(m_project->width)
                       .arg(m_project->height)
                       .arg(m_project->fps, 0, 'f', 0)
                       .arg(m_project->frames)
                       .arg(durationText);
    if (!m_project->warning.isEmpty()) {
        line += tr("（注意：%1）").arg(m_project->warning);
    }
    m_importLine->setText(line);
    m_goSelectButton->setEnabled(true);
    m_statusLabel->setText(tr("导入完成，去粗选页打点"));
}

