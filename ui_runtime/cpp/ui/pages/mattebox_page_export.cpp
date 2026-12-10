// 导出页实现：PNG/EXR 序列、ProRes、MP4 预览。

#include "mattebox_page_export.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"
#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"
#include <QCheckBox>
#include <QSignalBlocker>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QSlider>
#include <QSpinBox>
#include <QtMath>
#include <QUrl>
#include <QVBoxLayout>

// ------------------------------------------------------------------ 导出页
ExportPage::ExportPage(MatteboxBridgeClient *bridge, MatteBoxProjectPtr project,
                       QWidget *parent)
    : QWidget(parent), m_bridge(bridge), m_project(project) {
    auto *layout = new QVBoxLayout(this);
    m_formatCombo = new QComboBox(this);
    m_formatCombo->addItem(tr("PNG 序列（前景 + alpha，Nuke / AE 通用）"),
                           QStringLiteral("png_sequence"));
    m_formatCombo->addItem(tr("EXR 序列（Nuke 推荐）"), QStringLiteral("exr_sequence"));
    m_formatCombo->addItem(tr("ProRes 4444 MOV（带 alpha，Resolve / AE 直接拖）"),
                           QStringLiteral("prores4444"));
    m_formatCombo->setToolTip(tr("导出格式：PNG 序列最通用，EXR 给 Nuke，ProRes 4444 给 Resolve / AE。"));
    m_bitDepthCombo = new QComboBox(this);
    m_bitDepthCombo->addItem(tr("16f（半浮点，生产主力，文件小一半）"), QStringLiteral("16f"));
    m_bitDepthCombo->addItem(tr("32f（全浮点，真需要全精度才用）"), QStringLiteral("32f"));
    m_bitDepthCombo->setToolTip(tr("位深：16f 是生产主力；32f 只有真需要全精度时才用。"));
    m_compressionCombo = new QComboBox(this);
    m_compressionCombo->setToolTip(tr("EXR 压缩：默认 ZIP（无损，最常用）。有颗粒用 PIZ；要小文件看效果用 DWAA。"));
    m_dwaQuality = new QSlider(Qt::Horizontal, this);
    m_dwaQuality->setRange(0, 100);
    m_dwaQuality->setValue(45);
    m_dwaQuality->setToolTip(tr("DWAA/DWAB 质量：0-100，默认 45；数字越小画质越好、文件越大。"));
    m_dwaLabel = new QLabel(tr("DWAA 质量：45"), this);
    m_outDirEdit = new QLineEdit(this);
    m_outDirEdit->setToolTip(tr("输出目录：不填就按镜头名自动建子文件夹（<输出目录>/<视频文件名>/）。"));
    m_prefixEdit = new QLineEdit(QStringLiteral("clip"), this);
    m_prefixEdit->setToolTip(tr("文件名前缀：如 clip_fg_0000.png。"));
    m_fpsSpin = new QSpinBox(this);
    // C-M2：帧率上限从 120 放宽到 240——240fps 慢动作以前直接被拦，
    // 桥侧校验也同步放宽到 240。
    m_fpsSpin->setRange(1, 240);
    m_fpsSpin->setValue(25);
    m_fpsSpin->setToolTip(tr("帧率：跟原片走；没读到原片帧率时默认 25。"));
    m_fgCheck = new QCheckBox(tr("前景序列"), this);
    m_fgCheck->setChecked(true);
    m_alphaCheck = new QCheckBox(tr("alpha 序列"), this);
    m_alphaCheck->setChecked(true);
    m_previewCheck = new QCheckBox(tr("合成预览视频（只看效果，不当正式输出）"), this);
    m_outputView = new MarkdownView(this);
    m_outputView->setMarkdownText(tr("还没导出。先跑完抠像，再选格式导出。\n\nNuke 建议用 PNG / EXR 序列，别用 MOV；Resolve / AE 可以直接拖 ProRes 4444。"));
    m_statusLabel = new QLabel(tr("就绪"), this);

    auto *toolbar = new QHBoxLayout();
    m_exportButton = PageShared::makeButton(nullptr, tr("开始导出"),
                                 tr("按上面选的格式导出前景 + alpha。"), true, this);
    m_openFolderButton = PageShared::makeButton(nullptr, tr("打开输出文件夹"),
                                     tr("在文件管理器里打开输出目录。"), true, this);
    toolbar->addWidget(m_exportButton);
    toolbar->addWidget(m_openFolderButton);
    toolbar->addWidget(new MatteTaskBar(m_bridge, QStringLiteral("export"),
                                        m_statusLabel, this));
    toolbar->addStretch();

    layout->addLayout(PageShared::labeledRow(tr("导出格式"), m_formatCombo,
                                  tr("导出格式：PNG 序列最通用，EXR 给 Nuke，ProRes 4444 给 Resolve / AE。")));
    layout->addLayout(PageShared::labeledRow(tr("EXR 位深"), m_bitDepthCombo,
                                  tr("位深：16f 是生产主力；32f 只有真需要全精度时才用。")));
    layout->addLayout(PageShared::labeledRow(tr("EXR 压缩"), m_compressionCombo,
                                  tr("EXR 压缩：默认 ZIP（无损，最常用）。有颗粒用 PIZ；要小文件看效果用 DWAA。")));
    auto *dwaRow = new QHBoxLayout();
    dwaRow->addWidget(m_dwaLabel);
    dwaRow->addWidget(m_dwaQuality, 1);
    layout->addLayout(dwaRow);
    auto *dirRow = new QHBoxLayout();
    dirRow->addWidget(new QLabel(tr("输出目录")));
    dirRow->addWidget(m_outDirEdit, 1);
    auto *chooseDirButton = PageShared::makeButton(nullptr, tr("选择…"), tr("选输出目录。"), true, this);
    dirRow->addWidget(chooseDirButton);
    layout->addLayout(dirRow);
    layout->addLayout(PageShared::labeledRow(tr("文件名前缀"), m_prefixEdit,
                                  tr("文件名前缀：如 clip_fg_0000.png。")));
    layout->addLayout(PageShared::labeledRow(tr("帧率"), m_fpsSpin,
                                  tr("帧率：跟原片走；没读到原片帧率时默认 25。")));
    auto *checkRow = new QHBoxLayout();
    checkRow->addWidget(m_fgCheck);
    checkRow->addWidget(m_alphaCheck);
    checkRow->addWidget(m_previewCheck);
    checkRow->addStretch();
    layout->addLayout(checkRow);
    layout->addLayout(toolbar);
    layout->addWidget(m_outputView, 1);
    layout->addWidget(m_statusLabel);

    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::onFormatChanged);
    connect(m_compressionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::onCompressionChanged);
    connect(m_dwaQuality, &QSlider::valueChanged, this, [this](int v) {
        m_dwaLabel->setText(tr("DWAA 质量：%1").arg(v));
        PageShared::setSettingsValue("mattebox/export/dwa_quality", v);
    });
    connect(chooseDirButton, &ActionButton::clicked, this,
            &ExportPage::onChooseDirClicked);
    connect(m_exportButton, &ActionButton::clicked, this, &ExportPage::onExportClicked);
    connect(m_openFolderButton, &ActionButton::clicked, this,
            &ExportPage::onOpenFolderClicked);
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &ExportPage::onBridgeRequestFinished);
    loadParams();
    // 参数改了就存：页面切换会销毁本页。
    connect(m_formatCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    connect(m_bitDepthCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    connect(m_compressionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &ExportPage::saveParams);
    // C-M5：帧率 spinbox 的 valueChanged 先置“用户改过”再存——
    // loadParams 按原片帧率设值时也会触发 valueChanged，不能算用户改过。
    connect(m_fpsSpin, QOverload<int>::of(&QSpinBox::valueChanged),
            this, [this] { m_fpsUserEdited = true; saveParams(); });
    connect(m_prefixEdit, &QLineEdit::textChanged, this, &ExportPage::saveParams);
    connect(m_outDirEdit, &QLineEdit::textChanged, this, &ExportPage::saveParams);
    connect(m_fgCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    connect(m_alphaCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    connect(m_previewCheck, &QCheckBox::toggled, this, &ExportPage::saveParams);
    refreshCompressions();
    onFormatChanged(m_formatCombo->currentIndex());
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
        m_fpsSpin->setValue(PageShared::settingsValue("mattebox/export/fps", 25).toInt());
    } else if (m_project->fps > 0) {
        m_fpsSpin->setValue(qBound(1, static_cast<int>(qRound(m_project->fps)), 240));
    } else {
        m_fpsSpin->setValue(25);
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
        PageShared::setSettingsValue("mattebox/export/fps", m_fpsSpin->value());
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
    m_dwaQuality->setEnabled(isDwa && m_formatCombo->currentData().toString() ==
                                          QStringLiteral("exr_sequence"));
    if (isDwa) {
        m_dwaLabel->setText(tr("DWAA 质量：%1（有损，数字越小画质越好）")
                                .arg(m_dwaQuality->value()));
    } else {
        // C-m5：切到非 DWAA 压缩后标签还留着上次的“（有损，…）”后缀——
        // 现在复位回“DWAA 质量：45”。
        m_dwaLabel->setText(tr("DWAA 质量：%1").arg(m_dwaQuality->value()));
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
    params[QStringLiteral("fps")] = m_fpsSpin->value();
    params[QStringLiteral("exr_bit_depth")] = m_bitDepthCombo->currentData().toString();
    params[QStringLiteral("exr_compression")] = m_compressionCombo->currentData().toString();
    params[QStringLiteral("dwa_quality")] = m_dwaQuality->value();
    // 前景/alpha 勾选和 MP4 预览以前收了但没发给桥，桥永远两路都导、
    // 预览永远不出。现在一起发过去。
    params[QStringLiteral("export_fg")] = m_fgCheck->isChecked();
    params[QStringLiteral("export_alpha")] = m_alphaCheck->isChecked();
    params[QStringLiteral("preview_mp4")] = m_previewCheck->isChecked();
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
    m_exportButton->setEnabled(!busy);
    m_statusLabel->setText(busy ? tr("正在导出…") : tr("就绪"));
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
        if (ok) {
            const QJsonArray list = payload.value(QStringLiteral("compressions")).toArray();
            const QString saved = PageShared::settingsValue("mattebox/export/exr_compression",
                                                 "ZIP").toString();
            for (const QJsonValue &v : list) {
                const QJsonObject c = v.toObject();
                m_compressionCombo->addItem(
                    QStringLiteral("%1（%2）")
                        .arg(c.value(QStringLiteral("id")).toString(),
                             c.value(QStringLiteral("remark")).toString()),
                    c.value(QStringLiteral("id")).toString());
                if (c.value(QStringLiteral("id")).toString() == saved) {
                    m_compressionCombo->setCurrentIndex(m_compressionCombo->count() - 1);
                }
            }
            onCompressionChanged(m_compressionCombo->currentIndex());
        } else {
            m_compressionCombo->addItem(tr("ZIP（无损，最常用）"), QStringLiteral("ZIP"));
        }
        return;
    }
    if (!ok) {
        if (payload.value(QStringLiteral("code")).toString() ==
            QStringLiteral("TASK_STOPPED")) {
            // 用户点的停止：不算失败。ProRes/MP4 的半截文件已删，
            // PNG/EXR 的半截序列留在输出目录，消息里写清了“不完整”。
            m_outputView->setMarkdownText(PageShared::bridgeErrorText(payload));
            m_statusLabel->setText(tr("已停止：导出没跑完，半成品不完整"));
            return;
        }
        MatteBoxErrorLog::recordError(QStringLiteral("export"),
                                      tr("开始导出"), payload);
        m_outputView->setMarkdownText(PageShared::bridgeErrorText(payload));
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
    m_statusLabel->setText(tr("导出完成"));
}
