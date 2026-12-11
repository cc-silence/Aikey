// 导出页实现：PNG/EXR 序列、ProRes、MP4 预览。

#include "mattebox_page_export.h"
#include "mattebox_page_utils.h"
#include "mattebox_param_card.h"
#include "mattebox_page_shell.h"
#include "mattebox_task_bar.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"
#include "../controls/check_box.h"
#include <QSignalBlocker>
#include "../controls/number_input.h"
#include "../controls/option_select.h"
#include "../controls/scale_slider.h"
#include "../controls/task_progress.h"
#include "../controls/text_input.h"
#include <QDesktopServices>
#include <QDoubleValidator>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QtMath>
#include <QUrl>
#include <QVBoxLayout>

// ------------------------------------------------------------------ 导出页
ExportPage::ExportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    // 控件先建好，布局在文件后面（mainLayout 那块）再排。
    m_formatCombo = new OptionSelect(this);
    // 第 4 轮：框里只写短名。以前写全称（比如“PNG 序列（前景 + alpha，
    // Nuke / AE 通用）”），280px 的卡里框不下，尾巴被截断，看着像没
    // 写完。完整说明放每项的悬浮提示里（和模型下拉同一个做法）。
    m_formatCombo->addItem(tr("PNG 序列"),
                           QStringLiteral("png_sequence"));
    m_formatCombo->setItemData(0, tr("PNG 序列（前景 + alpha，Nuke / AE 通用）"),
                               Qt::ToolTipRole);
    m_formatCombo->addItem(tr("EXR 序列"), QStringLiteral("exr_sequence"));
    m_formatCombo->setItemData(1, tr("EXR 序列（Nuke 推荐）"), Qt::ToolTipRole);
    m_formatCombo->addItem(tr("ProRes 4444 MOV"), QStringLiteral("prores4444"));
    m_formatCombo->setItemData(2, tr("ProRes 4444 MOV（带 alpha，Resolve / AE 直接拖）"),
                               Qt::ToolTipRole);
    m_formatCombo->addItem(tr("MP4 预览"), QStringLiteral("mp4_preview"));
    m_formatCombo->setItemData(3, tr("MP4 预览（黑底合成，只看效果，不当正式输出）"),
                               Qt::ToolTipRole);
    m_formatCombo->setToolTip(tr("导出格式：PNG 序列最通用，EXR 给 Nuke，ProRes 4444 给 Resolve / AE，MP4 预览只看效果。"));
    m_bitDepthCombo = new OptionSelect(this);
    m_bitDepthCombo->addItem(tr("16f（半浮点）"), QStringLiteral("16f"));
    m_bitDepthCombo->setItemData(0, tr("16f（半浮点，生产主力，文件小一半）"),
                                 Qt::ToolTipRole);
    m_bitDepthCombo->addItem(tr("32f（全浮点）"), QStringLiteral("32f"));
    m_bitDepthCombo->setItemData(1, tr("32f（全浮点，真需要全精度才用）"),
                                 Qt::ToolTipRole);
    m_bitDepthCombo->setToolTip(tr("位深（只有 EXR 序列才用）：16f 半浮点是生产主力，文件只有 32f 的一半大，精度对抠像足够；32f 全浮点文件大一倍，只有真需要全精度时才用。"));
    m_compressionCombo = new OptionSelect(this);
    m_compressionCombo->setToolTip(tr("EXR 压缩：默认 ZIP（无损，最常用）。有颗粒用 PIZ；要小文件看效果用 DWAA。"));
    // DWA 质量滑条是公用滑条行（DWAA/DWAB 共用，标签别只写 DWAA）（makeSliderRow）：上面一行标签 + 当前值，
    // 下面是细滑条，没有最小/最大值小字（v5 样子）；以前是手写 QLabel +
    // ScaleSlider 拼的，两处各写一份。
    m_outDirEdit = new TextInput(this);
    m_outDirEdit->setToolTip(tr("输出目录：不填就按镜头名自动建子文件夹（<输出目录>/<视频文件名>/）。"));
    m_prefixEdit = new TextInput(this);
    m_prefixEdit->setText(QStringLiteral("clip"));
    m_prefixEdit->setToolTip(tr("文件名前缀：如 clip_fg_0000.png。"));
    m_fpsEdit = new TextInput(this);
    // 帧率可输小数：23.976/29.97 这种广播帧率以前整数框直接取整，
    // 导出的 ProRes/MP4 时长就对不上。范围 1~240（240 慢动作），
    // 最多 3 位小数；桥侧按小数收。
    auto *fpsValidator = new QDoubleValidator(1.0, 240.0, 3, m_fpsEdit);
    fpsValidator->setNotation(QDoubleValidator::StandardNotation);
    m_fpsEdit->setValidator(fpsValidator);
    setFpsValue(25);
    m_fpsEdit->setToolTip(tr("帧率：跟原片走，可输小数（如 23.976、29.97）；没读到原片帧率时默认 25。"));
    m_fgCheck = new CheckBox(tr("前景序列"), this);
    m_fgCheck->setChecked(true);
    m_alphaCheck = new CheckBox(tr("alpha 序列"), this);
    m_alphaCheck->setChecked(true);
    // 标签只留中文：长标签在 280 像素卡片里会被裁掉，说明放 tooltip。
    m_previewCheck = new CheckBox(tr("合成预览视频"), this);
    m_previewCheck->setToolTip(tr("合成预览视频：只看效果，不当正式输出。"));
    m_outputView = new MarkdownView(this);
    m_outputView->setMarkdownText(tr("还没导出。先跑完抠像，再选格式导出。\n\nNuke 建议用 PNG / EXR 序列，别用 MOV；Resolve / AE 可以直接拖 ProRes 4444。"));
    // 导出结果说明平时隐藏：以前一直显示在时间轴下面挤查看器；
    // 导出完（成功/失败）才显示，开始新导出时再藏起来。
    m_outputView->setVisible(false);
    m_statusLabel = new QLabel(tr("就绪"), this);

    // 第 3 轮：左上那行横向工具栏（开始导出 / 打开输出文件夹 / 停止 /
    // 导出日志）整个拿掉，抠像页 v5 也是这么做的。开始按钮在时间轴行
    // 最右（绿色“▶ 开始导出”），停止是它旁边的“取消”，导出日志在
    // 查看器顶栏最右；MatteTaskBar 只留逻辑（不占布局、不显示），
    // “取消”调它的 requestStop() 走同一条停止协议。打开输出文件夹
    // 在右边“输出”卡里。导出页没有画笔工具，不挂竖工具栏。
    m_taskBar = new MatteTaskBar(m_bridge, QStringLiteral("export"),
                                 m_statusLabel, this);
    m_taskBar->setVisible(false);
    m_progress = new TaskProgress(this);
    m_progress->setProgress(0, 100);

    // 界面重设计：中间大画面（默认 A/B 擦除，A 原片、B 前景/Alpha）+ 底部时间轴，右边卡片。
    // 骨架是公用的 makePageShell（中间 + 右边 280px 参数区），别各写一份。
    PageShared::PageShell shell = PageShared::makePageShell(this);
    auto *centre = new QVBoxLayout();
    centre->setSpacing(8);
    m_viewer = new PageShared::CompareViewer(this);
    m_viewer->setToolTip(tr("大画面：左边 A 原片，右边 B 结果。上面切单窗口 / 双窗口 / A/B对比 / 擦除；"
                            "B 显示什么在顶栏的预览切换里切（原片/前景/Alpha/合成）。"));
    m_viewer->setPreviewSwitchVisible(true);  // 预览切换：原片 / 前景 / Alpha / 合成，看 B
    m_viewer->setExportLogVisible(true);      // 导出日志在顶栏最右
    connect(m_viewer, &PageShared::CompareViewer::exportLogClicked, this,
            &ExportPage::onExportLogClicked);
    connect(m_viewer, &PageShared::CompareViewer::fileDropped, this,
            [this](const QStringList &paths) { emit importFileRequested(paths); });
    centre->addWidget(m_viewer, 1);
    m_timeline = new PageShared::TimelineBar(this);
    m_timeline->setPrimaryLabels(tr("▶ 开始导出"),
        tr("按上面选的格式导出前景 + alpha（只导时间轴入/出点那段）。"),
        tr("❚❚ 暂停"), tr("暂停导出：写出进程先停住，点“继续”接着导，不用重头来。"),
        tr("▶ 继续"), tr("继续导出：从暂停的地方接着导。"),
        tr("✕ 取消"), tr("取消导出：停掉当前任务，导航解开，能切页。半截文件不完整，别当正式结果用。"));
    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryIdle);
    connect(m_timeline, &PageShared::TimelineBar::primaryStartClicked, this,
            &ExportPage::onExportClicked);
    // 暂停/继续真接桥（以前只设了标签没 connect，点了没反应）。
    connect(m_timeline, &PageShared::TimelineBar::primaryPauseClicked, this,
            [this] {
                if (!m_bridge->pauseCurrentTask()) {
                    m_statusLabel->setText(tr("没有正在跑的任务，不用暂停。"));
                }
            });
    connect(m_timeline, &PageShared::TimelineBar::primaryResumeClicked, this,
            [this] {
                if (!m_bridge->resumeCurrentTask()) {
                    m_statusLabel->setText(tr("没有暂停的任务，不用继续。"));
                }
            });
    connect(m_bridge, &MatteboxBridgeClient::pauseFinished, this,
            [this](bool ok, const QJsonObject &payload) {
                const QString state = payload.value(QStringLiteral("state")).toString();
                const QString message = PageShared::displayText(
                    payload.value(QStringLiteral("message")).toString());
                if (ok && state == QStringLiteral("paused")) {
                    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryPaused);
                } else if (ok && state == QStringLiteral("running")) {
                    m_timeline->setPrimaryState(PageShared::TimelineBar::PrimaryRunning);
                }
                if (!message.isEmpty()) {
                    m_statusLabel->setText(message);
                } else if (!ok) {
                    m_statusLabel->setText(tr("暂停/继续没确认，再点一次试试。"));
                }
            });
    connect(m_timeline, &PageShared::TimelineBar::primaryCancelClicked, this,
            [this] { if (m_taskBar) { m_taskBar->requestStop(); } });
    connect(m_timeline, &PageShared::TimelineBar::rangeChanged, this,
            &ExportPage::onTimelineRangeChanged);
    centre->addWidget(m_timeline);
    centre->addWidget(m_progress);
    centre->addWidget(m_outputView);
    centre->addWidget(m_statusLabel);
    // 骨架的中间区域是 shell.centre 这个 widget：布局要挂到它上面，
    // 不能只 new 一个没爹的 QVBoxLayout——那样查看器/时间轴都浮在
    // 左上角一个小角落里（导出页截图里整个中间是黑的，就是这个错；
    // 导入/粗选/精修三页都有这一行，只有导出页漏了）。
    shell.centre->setLayout(centre);

    QVBoxLayout *formatCard = nullptr;
    auto *formatCardBox = PageShared::makeParamCard(tr("格式"), this, &formatCard);
    // 下拉占整行宽（标签在上面、框在下面），别和标签挤一行——
    // 以前“导出格式”那行框只有 150 像素，长名字被截断。
    PageShared::makeFullWidthRow(formatCard, tr("导出格式"), m_formatCombo,
        tr("导出格式：PNG 序列最通用，EXR 给 Nuke，ProRes 4444 给 Resolve / AE，MP4 预览只看效果。"));
    PageShared::makeFullWidthRow(formatCard, tr("EXR 位深"), m_bitDepthCombo,
        tr("位深（只有 EXR 序列才用）：16f 半浮点是生产主力，文件只有 32f 的一半大，精度对抠像足够；32f 全浮点文件大一倍，只有真需要全精度时才用。"));
    PageShared::makeFullWidthRow(formatCard, tr("EXR 压缩"), m_compressionCombo,
        tr("EXR 压缩：默认 ZIP（无损，最常用）。有颗粒用 PIZ；要小文件看效果用 DWAA。"));
    auto *dwaRow = PageShared::makeSliderRow(
        tr("DWA 质量（DWAA/DWAB）"), 0, 100, 5, 45, QString(),
        tr("DWAA/DWAB 质量：0-100，默认 45；数字越小画质越好、文件越大（只压 RGB，alpha 不损）。只在 DWAA/DWAB 压缩时有用。"),
        &m_dwaQuality, &m_dwaValueLabel);
    formatCard->addLayout(dwaRow);
    shell.rightContent->addWidget(formatCardBox);

    QVBoxLayout *outCard = nullptr;
    auto *outCardBox = PageShared::makeParamCard(tr("输出"), this, &outCard);
    // 输出目录占整行宽（标签在上面、框在下面），“选择…”和“打开输出文件夹”
    // 各放一行按钮：原来一行里标签 + 目录框 + 按钮的最小宽度加起来
    // 超了 280 像素卡片，按钮被挤到卡片外面看不见。
    PageShared::makeFullWidthRow(outCard, tr("输出目录"), m_outDirEdit,
        tr("输出目录：不填就按镜头名自动建子文件夹（<输出目录>/<视频文件名>/）。"));
    auto *chooseDirButton = PageShared::makeButton(nullptr, tr("选择…"), tr("选输出目录。"), true, this);
    auto *dirBtnRow = new QHBoxLayout();
    dirBtnRow->addWidget(chooseDirButton);
    auto *openFolderButton = PageShared::makeButton(nullptr, tr("打开输出文件夹"),
                                     tr("在文件管理器里打开输出目录。"), true, this);
    dirBtnRow->addWidget(openFolderButton);
    dirBtnRow->addStretch();
    outCard->addLayout(dirBtnRow);
    outCard->addLayout(PageShared::labeledRow(tr("文件名前缀"), m_prefixEdit,
                                  tr("文件名前缀：如 clip_fg_0000.png。")));
    outCard->addLayout(PageShared::labeledRow(tr("帧率"), m_fpsEdit,
                                  tr("帧率：跟原片走，可输小数（如 23.976、29.97）；没读到原片帧率时默认 25。")));
    shell.rightContent->addWidget(outCardBox);

    QVBoxLayout *contentCard = nullptr;
    auto *contentCardBox = PageShared::makeParamCard(tr("导出内容"), this, &contentCard);
    // 三个复选框各占一行：“合成预览视频（只看效果，不当正式输出）”
    // 一个就占大半行，并排会被卡片裁掉。
    contentCard->addWidget(m_fgCheck);
    contentCard->addWidget(m_alphaCheck);
    contentCard->addWidget(m_previewCheck);
    shell.rightContent->addWidget(contentCardBox);
    shell.rightContent->addStretch();

    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::onFormatChanged);
    connect(m_compressionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::onCompressionChanged);
    connect(m_dwaQuality, &QSlider::valueChanged, this, [this](int v) {
        // 滑条行右上角的当前值是公用行自己画的，这里只存设置。
        PageShared::setSettingsValue("mattebox/export/dwa_quality", v);
    });
    connect(chooseDirButton, &ActionButton::clicked, this,
            &ExportPage::onChooseDirClicked);
    connect(openFolderButton, &ActionButton::clicked, this,
            &ExportPage::onOpenFolderClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &ExportPage::onBridgeRequestFinished);
    connect(m_bridge, &MatteboxBridgeClient::bridgeEvent, this,
            &ExportPage::onBridgeEvent);
    connect(m_viewer, &PageShared::CompareViewer::viewChanged, this,
            &ExportPage::onViewChanged);
    connect(m_timeline, &PageShared::TimelineBar::frameChanged, this,
            &ExportPage::onTimelineFrameChanged);
    loadParams();
    // 参数改了就存：页面切换会销毁本页。
    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    connect(m_bitDepthCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    connect(m_compressionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    // C-M5：用户在帧率框里改完（失焦/回车）才算“改过”并存——
    // loadParams 按原片帧率设值不触发 editingFinished，不算改过。
    connect(m_fpsEdit, &QLineEdit::editingFinished, this, [this] {
        bool ok = false;
        const double fps = fpsValue(&ok);
        if (!ok) {
            m_statusLabel->setText(tr("帧率不对：填 1 到 240 之间的数，可带小数（如 23.976）。"));
            return;
        }
        setFpsValue(fps);  // 规范显示（29.970 → 29.97）
        m_fpsUserEdited = true;
        saveParams();
    });
    connect(m_prefixEdit, &QLineEdit::textChanged, this, &ExportPage::saveParams);
    connect(m_outDirEdit, &QLineEdit::textChanged, this, &ExportPage::saveParams);
    connect(m_fgCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    connect(m_alphaCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    connect(m_previewCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    refreshCompressions();
    onFormatChanged(m_formatCombo->currentIndex());
    m_timeline->setFrames(m_project->frames, m_project->frameDir, m_project->fps);
    m_timeline->setRange(m_project->rangeIn,
                         m_project->rangeOut < 0 ? qMax(0, m_project->frames - 1)
                                                 : m_project->rangeOut);
    updateResultPreview();
}

void ExportPage::onBridgeEvent(const QString &name, const QJsonObject &data) {
    // 导出跑起来时桥发的 taskProgress 事件：百分比来了进度条就从
    // 不定进度切到百分比；没来就一直不定进度，别干等。
    if (name != QStringLiteral("taskProgress")) {
        return;
    }
    if (m_pendingRequest == -1 || m_pendingAction != QStringLiteral("export")) {
        return;
    }
    const double percent = data.value(QStringLiteral("percent")).toDouble(-1);
    if (percent >= 0) {
        m_progress->setProgress(qBound(0, static_cast<int>(percent), 100), 100);
    }
}

void ExportPage::onExportLogClicked() {
    PageShared::exportLogFor(QStringLiteral("export"), this, m_statusLabel);
}

void ExportPage::onTimelineRangeChanged(int inFrame, int outFrame) {
    // 时间轴入/出点 = 处理范围（截取段里的帧号），记进工程各页共用；
    // 导出只导这段。
    if (m_project) {
        m_project->rangeIn = inFrame;
        m_project->rangeOut = outFrame;
    }
}

void ExportPage::onViewChanged(int index) {
    Q_UNUSED(index)
    updateResultPreview();
}

void ExportPage::onTimelineFrameChanged(int frame) {
    Q_UNUSED(frame)
    updateResultPreview();
}

void ExportPage::updateResultPreview() {
    const int frame = m_timeline ? m_timeline->frame() : 0;
    auto source = QPixmap();
    if (!m_project->frameDir.isEmpty()) {
        QString name = QStringLiteral("frame_%04d.png");
        name.replace(QStringLiteral("%04d"),
                     QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
        source = QPixmap(QDir(m_project->frameDir).filePath(name));
    }
    if (source.isNull() && !m_project->firstFramePath.isEmpty()) {
        source = QPixmap(m_project->firstFramePath);
    }
    if (!source.isNull()) {
        m_viewer->setSourceImage(source.scaled(960, 540, Qt::KeepAspectRatio,
                                               Qt::SmoothTransformation));
        m_viewer->setImageSize(source.size());
    }
    auto patternPixmap = [frame](const QString &pattern) {
        if (pattern.isEmpty() || !pattern.contains(QStringLiteral("%04d"))) {
            return QPixmap();
        }
        QString path = pattern;
        path.replace(QStringLiteral("%04d"),
                     QStringLiteral("%1").arg(frame, 4, 10, QLatin1Char('0')));
        return QPixmap(path);
    };
    const int view = m_viewer->viewMode();
    if (view == 0) {
        m_viewer->setResultImage(source, tr("原片"));
    } else if (view == 1) {
        m_viewer->setResultImage(patternPixmap(m_project->fgPattern), tr("前景"));
    } else if (view == 2) {
        m_viewer->setResultImage(patternPixmap(m_project->alphaPattern), tr("Alpha"));
    } else {
        m_viewer->setResultImage(patternPixmap(m_project->fgPattern), tr("合成"));
    }
}

double ExportPage::fpsValue(bool *ok) const {
    bool parsed = false;
    const double fps = m_fpsEdit->text().trimmed().toDouble(&parsed);
    const bool valid = parsed && fps >= 1.0 && fps <= 240.0;
    if (ok) {
        *ok = valid;
    }
    return valid ? fps : 25.0;
}

void ExportPage::setFpsValue(double fps) {
    // 去掉尾零：25 显示“25”，23.976 显示“23.976”，29.97 显示“29.97”。
    QString text = QString::number(qBound(1.0, fps, 240.0), 'f', 3);
    while (text.contains(QLatin1Char('.')) && text.endsWith(QLatin1Char('0'))) {
        text.chop(1);
    }
    if (text.endsWith(QLatin1Char('.'))) {
        text.chop(1);
    }
    m_fpsEdit->setText(text);
}

void ExportPage::loadParams() {
    const QString format = PageShared::settingsValue("mattebox/export/format", "png_sequence").toString();
    const int idx = m_formatCombo->findData(format);
    m_formatCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    const QString depth = PageShared::settingsValue("mattebox/export/exr_bit_depth", "16f").toString();
    m_bitDepthCombo->setCurrentIndex(depth == QStringLiteral("32f") ? 1 : 0);
    m_dwaQuality->setValue(PageShared::settingsValue("mattebox/export/dwa_quality", 45).toInt());
    // B5：帧率跟原片走——以前写死默认 25，30/60fps 的片子导出会变慢速。
    // 用户自己改过就用改过的值；没改过就跟导入时读到的原片帧率。
    if (RuntimePaths::settings().contains(QStringLiteral("mattebox/export/fps"))) {
        setFpsValue(PageShared::settingsValue("mattebox/export/fps", 25).toDouble());
    } else if (m_project->fps > 0) {
        setFpsValue(qBound(1.0, m_project->fps, 240.0));
    } else {
        setFpsValue(25);
    }
    m_prefixEdit->setText(PageShared::settingsValue("mattebox/export/prefix", "clip").toString());
    m_outDirEdit->setText(PageShared::settingsValue("mattebox/export/out_dir", "").toString());
    m_fgCheck->setChecked(PageShared::settingsValue("mattebox/export/export_fg", true).toBool());
    m_alphaCheck->setChecked(PageShared::settingsValue("mattebox/export/export_alpha", true).toBool());
    m_previewCheck->setChecked(PageShared::settingsValue("mattebox/export/preview_mp4", false).toBool());
}

void ExportPage::saveParams() {
    PageShared::setSettingsValue("mattebox/export/format", m_formatCombo->currentData().toString());
    PageShared::setSettingsValue("mattebox/export/exr_bit_depth", m_bitDepthCombo->currentData().toString());
    // 压缩下拉是异步从桥里读的：没读回来之前 currentData 是空的，
    // 别把空字符串存进去盖掉上次选的 ZIP。
    const QString compression = m_compressionCombo->currentData().toString();
    if (!compression.isEmpty()) {
        PageShared::setSettingsValue("mattebox/export/exr_compression", compression);
    }
    PageShared::setSettingsValue("mattebox/export/dwa_quality", m_dwaQuality->value());
    // C-M5：只有用户改过帧率才存——以前第一次导出（onExportClicked 调
    // saveParams）就把当前值存下来，换个帧率不同的片子再导出还沿用旧值。
    if (m_fpsUserEdited) {
        PageShared::setSettingsValue("mattebox/export/fps", fpsValue());
    }
    PageShared::setSettingsValue("mattebox/export/prefix", m_prefixEdit->text());
    PageShared::setSettingsValue("mattebox/export/out_dir", m_outDirEdit->text());
    // C-M6：格式不是 PNG 时不存 fg/alpha 勾选——EXR/ProRes 必须两路都导，
    // 存了“两路都导”会把用户 PNG 下的“只导前景”盖掉。
    if (m_formatCombo->currentData().toString() == QStringLiteral("png_sequence")) {
        PageShared::setSettingsValue("mattebox/export/export_fg", m_fgCheck->isChecked());
        PageShared::setSettingsValue("mattebox/export/export_alpha", m_alphaCheck->isChecked());
    }
    PageShared::setSettingsValue("mattebox/export/preview_mp4", m_previewCheck->isChecked());
}

void ExportPage::refreshCompressions() {
    if (m_pendingRequest != -1) {
        return;
    }
    PageShared::sendWithRetry(this, [this] {
        if (m_pendingRequest != -1 || !m_bridge->isRunning()) {
            return 0;  // 有别的请求在跑，或桥没起来：别发也别重试
        }
        m_pendingAction = QStringLiteral("loadCompressions");
        m_pendingRequest = m_bridge->sendRequest(QStringLiteral("listExrCompressions"), {});
        return m_pendingRequest;
    });
}

void ExportPage::onFormatChanged(int index) {
    Q_UNUSED(index)
    const QString format = m_formatCombo->currentData().toString();
    const bool isExr = format == QStringLiteral("exr_sequence");
    m_bitDepthCombo->setEnabled(isExr);
    m_compressionCombo->setEnabled(isExr);
    m_dwaQuality->setEnabled(isExr);
    // EXR 是前景+alpha 合成的一个文件、ProRes 必须两路都有：缺一边写不出来，
    // 以前勾选框照常能取消，桥却永远两路都导。现在直接锁死两路都勾。
    // 注意：只有这两种格式才强制勾上；PNG 序列可以单导一边，别动用户
    // 存好的勾选——以前这里不管什么格式都 setChecked(true)，每次打开
    // 导出页（构造函数里也会调一次）都把“只导前景”的设置盖掉了。
    const bool needsBoth = format != QStringLiteral("png_sequence");
    if (needsBoth) {
        // C-M6：强制勾选时用 QSignalBlocker 挡住 toggled，别触发
        // saveParams 把“两路都导”存进 settings——切回 PNG 时用户的
        // “只导前景”就被吃掉了。
        const QSignalBlocker blockFg(m_fgCheck);
        const QSignalBlocker blockAlpha(m_alphaCheck);
        m_fgCheck->setChecked(true);
        m_alphaCheck->setChecked(true);
    } else {
        // 切回 PNG 时从 settings 恢复用户存的勾选。
        const QSignalBlocker blockFg(m_fgCheck);
        const QSignalBlocker blockAlpha(m_alphaCheck);
        m_fgCheck->setChecked(PageShared::settingsValue(
            "mattebox/export/export_fg", true).toBool());
        m_alphaCheck->setChecked(PageShared::settingsValue(
            "mattebox/export/export_alpha", true).toBool());
    }
    m_fgCheck->setEnabled(!needsBoth);
    m_alphaCheck->setEnabled(!needsBoth);
    const QString bothTip = tr("这个格式必须同时有前景和 alpha 才能导，改不了。只想导一边请换 PNG 序列。");
    m_fgCheck->setToolTip(needsBoth ? bothTip : tr("导出前景序列。"));
    m_alphaCheck->setToolTip(needsBoth ? bothTip : tr("导出 alpha 序列。"));
    onCompressionChanged(m_compressionCombo->currentIndex());
}

void ExportPage::onCompressionChanged(int index) {
    Q_UNUSED(index)
    const QString compression = m_compressionCombo->currentData().toString();
    const bool isDwa = compression == QStringLiteral("DWAA") ||
                       compression == QStringLiteral("DWAB");
    // DWAA/DWAB 才用质量滑条；别的压缩滑条置灰，值留着不动。
    // “有损”写在滑条的 tooltip 里，不改行标签（行标签是公用滑条行的）。
    const bool enabled = isDwa && m_formatCombo->currentData().toString() ==
                                      QStringLiteral("exr_sequence");
    m_dwaQuality->setEnabled(enabled);
    if (m_dwaValueLabel) {
        m_dwaValueLabel->setEnabled(enabled);
    }
}

void ExportPage::onChooseDirClicked() {
    const QString dir = QFileDialog::getExistingDirectory(this, tr("选择输出目录"),
                                                          m_outDirEdit->text());
    if (!dir.isEmpty()) {
        m_outDirEdit->setText(dir);
    }
}

void ExportPage::onExportClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->fgPattern.isEmpty() || m_project->alphaPattern.isEmpty()) {
        m_statusLabel->setText(tr("先跑完抠像，再来导出"));
        MatteBoxErrorLog::record(QStringLiteral("export"), tr("开始导出"),
                                 QStringLiteral("NO_INPUT"),
                                 tr("先跑完抠像，再来导出。"));
        return;
    }
    bool fpsOk = false;
    const double fps = fpsValue(&fpsOk);
    if (!fpsOk) {
        m_statusLabel->setText(tr("帧率不对：填 1 到 240 之间的数，可带小数（如 23.976），改好再导出。"));
        m_fpsEdit->setFocus();
        m_fpsEdit->selectAll();
        return;
    }
    saveParams();
    QJsonObject params;
    params[QStringLiteral("window")] = QStringLiteral("导出");
    params[QStringLiteral("format")] = m_formatCombo->currentData().toString();
    params[QStringLiteral("fg_pattern")] = m_project->fgPattern;
    params[QStringLiteral("alpha_pattern")] = m_project->alphaPattern;
    // B18：以前没选目录就直接写进 outDir，多个镜头会混在一起。
    // 现在默认按镜头名建子文件夹：<outDir>/<视频文件名>/。
    QString outDir = m_outDirEdit->text();
    if (outDir.isEmpty()) {
        outDir = QDir(m_project->outDir)
                     .filePath(QFileInfo(m_project->videoPath).baseName());
    }
    params[QStringLiteral("out_dir")] = outDir;
    // C-M7：记住这次导出实际用的子文件夹，成功提示和“打开文件夹”用它。
    m_lastOutDir = outDir;
    params[QStringLiteral("prefix")] = m_prefixEdit->text().isEmpty()
                                           ? m_project->prefix
                                           : m_prefixEdit->text();
    params[QStringLiteral("fps")] = fps;  // 小数原样传给桥（23.976 不取整）
    params[QStringLiteral("exr_bit_depth")] = m_bitDepthCombo->currentData().toString();
    params[QStringLiteral("exr_compression")] = m_compressionCombo->currentData().toString();
    params[QStringLiteral("dwa_quality")] = m_dwaQuality->value();
    // 前景/alpha 勾选和 MP4 预览以前收了但没发给桥，桥永远两路都导、
    // 预览永远不出。现在一起发过去。
    params[QStringLiteral("export_fg")] = m_fgCheck->isChecked();
    params[QStringLiteral("export_alpha")] = m_alphaCheck->isChecked();
    params[QStringLiteral("preview_mp4")] = m_previewCheck->isChecked();
    // 只导时间轴入/出点那段（段内帧号，工程 rangeIn/rangeOut 各页共用）；
    // 默认整段时 in=0、out=段尾，桥按整段导。
    params[QStringLiteral("in_frame")] = m_project->rangeIn;
    params[QStringLiteral("out_frame")] = m_project->rangeOut;
    m_pendingAction = QStringLiteral("export");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("export"), params, 600000);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void ExportPage::onOpenFolderClicked() {
    // C-M7：打开实际子文件夹，不是父目录。
    const QString dir = !m_lastOutDir.isEmpty()
                            ? m_lastOutDir
                            : (m_outDirEdit->text().isEmpty() ? m_project->outDir
                                                              : m_outDirEdit->text());
    if (!QDir(dir).exists()) {
        m_statusLabel->setText(tr("输出目录还不存在：%1，先导出一次").arg(dir));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void ExportPage::setBusy(bool busy) {
    // 开始导出在时间轴行最右（绿色主按钮），跑起来禁用它；停止是它
    // 旁边的“取消”，走 MatteTaskBar 的停止协议。跑起来进度条置不定进度。
    m_timeline->setPrimaryEnabled(!busy);
    m_timeline->setPrimaryState(busy ? PageShared::TimelineBar::PrimaryRunning
                                     : PageShared::TimelineBar::PrimaryIdle);
    if (busy) {
        m_progress->setPendingText(tr("处理中…"));
        m_progress->setProgress(0, 0);
        m_outputView->setVisible(false);  // 开始新导出，旧结果先藏起来
        m_statusLabel->setText(tr("正在导出…"));
    } else {
        m_progress->setPendingText(QString());
        m_progress->setProgress(0, 100);
        m_statusLabel->setText(tr("就绪"));
    }
}

void ExportPage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (m_pendingAction == QStringLiteral("loadCompressions")) {
        if (!ok) {
            MatteBoxErrorLog::recordError(QStringLiteral("export"),
                                         tr("读 EXR 压缩列表"), payload);
        }
        const QString saved = PageShared::settingsValue("mattebox/export/exr_compression",
                                             "ZIP").toString();
        if (ok) {
            const QJsonArray list = payload.value(QStringLiteral("compressions")).toArray();
            for (const QJsonValue &v : list) {
                const QJsonObject c = v.toObject();
                // 第 4 轮：框里只写压缩名（ZIP / PIZ / DWAA……），完整
                // “名（说明）”放悬浮提示——和模型下拉同一个做法，窄卡
                // 里长说明会被截断。
                const QString id = c.value(QStringLiteral("id")).toString();
                const QString remark = c.value(QStringLiteral("remark")).toString();
                const int index = m_compressionCombo->count();
                m_compressionCombo->addItem(id, id);
                if (!remark.isEmpty()) {
                    m_compressionCombo->setItemData(
                        index, QStringLiteral("%1（%2）").arg(id, remark),
                        Qt::ToolTipRole);
                }
                if (id == saved) {
                    m_compressionCombo->setCurrentIndex(m_compressionCombo->count() - 1);
                }
            }
            onCompressionChanged(m_compressionCombo->currentIndex());
        } else {
            // 桥没回压缩列表（桥没起来/超时）：以前只剩一个 ZIP，
            // 别的压缩全没了。现在按 SPEC 里的 10 种全列出来（和桥的
            // EXR_COMPRESSIONS 一致），导出时桥再校验一次。
            static const char *kFallback[] = {"ZIP", "ZIPS", "PIZ", "RLE",
                "PXR24", "DWAA", "DWAB", "B44", "B44A", "None"};
            for (const char *id : kFallback) {
                const QString qid = QString::fromLatin1(id);
                const int index = m_compressionCombo->count();
                m_compressionCombo->addItem(qid, qid);
                if (qid == saved) {
                    m_compressionCombo->setCurrentIndex(index);
                }
            }
            onCompressionChanged(m_compressionCombo->currentIndex());
        }
        return;
    }
    if (!ok) {
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            // 用户点的停止：不算失败。ProRes/MP4 的半截文件已删，
            // PNG/EXR 的半截序列留在输出目录，消息里写清了“不完整”。
            m_outputView->setMarkdownText(PageShared::bridgeErrorText(payload));
            m_outputView->setVisible(true);
            m_statusLabel->setText(tr("已停止：导出没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("export"),
                                      tr("开始导出"), payload);
        m_outputView->setMarkdownText(PageShared::bridgeErrorText(payload));
        m_outputView->setVisible(true);
        m_statusLabel->setText(tr("导出失败"));
        return;
    }
    const QJsonArray files = payload.value(QStringLiteral("files")).toArray();
    // C-M7：成功提示给实际子文件夹（<输出目录>/<视频文件名>/），
    // 以前给的是父目录，用户按提示打开找不到导出的文件。
    const QString outDir = m_lastOutDir.isEmpty() ? m_project->outDir : m_lastOutDir;
    QString out = tr("导出完成：%1 帧。\n\n").arg(payload.value(QStringLiteral("frames")).toInt());
    if (!files.isEmpty()) {
        out += tr("第一个文件：%1\n").arg(files.first().toString());
        out += tr("输出目录：%1\n\n").arg(outDir);
    }
    const QString preview = payload.value(QStringLiteral("preview_mp4")).toString();
    if (!preview.isEmpty()) {
        out += tr("合成预览视频：%1（只看效果，不当正式输出）\n\n").arg(preview);
    }
    out += tr("Resolve 里：把 MOV/序列放到 V2，背景放 V1。\nNuke 里：Read 前景序列 + Read alpha 序列 → Shuffle → Merge over 背景。");
    m_outputView->setMarkdownText(out);
    m_outputView->setVisible(true);
    m_progress->setProgress(100, 100);
    m_statusLabel->setText(tr("导出完成"));
}
