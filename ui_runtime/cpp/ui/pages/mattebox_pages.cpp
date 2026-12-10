// MatteBox Phase 1：5 个抠像页实现。规矩见 mattebox_pages.h。

#include "mattebox_pages.h"

#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/runtime_paths.h"
#include "../controls/action_button.h"
#include "../controls/markdown_view.h"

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
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

namespace {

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
    auto *toolbar = new QHBoxLayout();
    m_chooseButton = makeButton(
        nullptr, tr("选择视频（Ctrl+O）"),
        tr("打开文件对话框选 MP4 / MOV / AVI。也可以直接把视频拖进来。"),
        true, this);
    toolbar->addWidget(m_chooseButton);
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
    m_endFrame->setRange(0, 1000000);
    m_endFrame->setToolTip(tr("结束帧：只处理到这帧为止。超过 10 秒先切段。"));
    m_statusLabel = new QLabel(tr("就绪"), this);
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
}

void ImportPage::dragEnterEvent(QDragEnterEvent *event) {
    if (event->mimeData()->hasUrls()) {
        event->acceptProposedAction();
    }
}

void ImportPage::dropEvent(QDropEvent *event) {
    const QList<QUrl> urls = event->mimeData()->urls();
    if (!urls.isEmpty()) {
        importVideo(urls.first().toLocalFile());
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
        return;
    }
    QJsonObject params;
    params[QStringLiteral("path")] = path;
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("importVideo"), params);
    if (m_pendingRequest != -1) {
        setBusy(true);
    }
}

void ImportPage::setBusy(bool busy) {
    m_chooseButton->setEnabled(!busy);
    m_statusLabel->setText(busy ? tr("正在读视频信息…") : tr("就绪"));
}

void ImportPage::onBridgeRequestFinished(int id, bool ok, const QJsonObject &payload) {
    if (id != m_pendingRequest) {
        return;
    }
    m_pendingRequest = -1;
    setBusy(false);
    if (!ok) {
        m_infoView->setMarkdownText(bridgeErrorText(payload));
        m_statusLabel->setText(tr("导入失败"));
        return;
    }
    m_project->videoPath = payload.value(QStringLiteral("path")).toString();
    m_project->width = payload.value(QStringLiteral("width")).toInt();
    m_project->height = payload.value(QStringLiteral("height")).toInt();
    m_project->fps = payload.value(QStringLiteral("fps")).toDouble();
    m_project->frames = payload.value(QStringLiteral("frames")).toInt();
    m_project->firstFramePath = payload.value(QStringLiteral("first_frame")).toString();
    m_project->outDir = QDir(QFileInfo(m_project->videoPath).absolutePath())
                            .filePath(QStringLiteral("mattebox_out"));
    m_endFrame->setMaximum(qMax(0, m_project->frames - 1));
    m_endFrame->setValue(qMax(0, m_project->frames - 1));
    if (!m_project->firstFramePath.isEmpty()) {
        const QPixmap pix(m_project->firstFramePath);
        if (!pix.isNull()) {
            m_preview->setPreviewPixmap(pix.scaled(960, 540, Qt::KeepAspectRatio,
                                                   Qt::SmoothTransformation));
            m_preview->setImageSize(QSize(m_project->width, m_project->height));
        }
    }
    QString info = QStringLiteral("已导入：%1\n\n分辨率：%2 x %3\n帧率：%4\n帧数：%5\n时长：%6 秒\n编码：%7")
                       .arg(m_project->videoPath)
                       .arg(m_project->width)
                       .arg(m_project->height)
                       .arg(m_project->fps, 0, 'f', 2)
                       .arg(m_project->frames)
                       .arg(payload.value(QStringLiteral("duration")).toDouble(), 0, 'f', 1)
                       .arg(payload.value(QStringLiteral("codec")).toString());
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
    m_threshold = new QDoubleSpinBox(this);
    m_threshold->setRange(0.0, 1.0);
    m_threshold->setSingleStep(0.05);
    m_threshold->setToolTip(tr("mask 阈值（threshold）：SAM2 logits 大于它才算前景。默认 0.0；mask 太胖调高。范围 0-1。"));
    m_fillHole = new QCheckBox(tr("填洞（fill_hole）"), this);
    m_fillHole->setToolTip(tr("填洞：mask 里的小洞自动填上。默认开。"));
    m_nonOverlap = new QCheckBox(tr("多目标不重叠（non_overlap_masks）"), this);
    m_nonOverlap->setToolTip(tr("多目标不重叠：两个目标的 mask 不互相盖。默认开。"));
    m_directionCombo = new QComboBox(this);
    m_directionCombo->addItems({tr("双向"), tr("向前"), tr("向后")});
    m_directionCombo->setToolTip(tr("跟踪方向：默认双向，前后都传。"));

    auto *toolbar = new QHBoxLayout();
    QAction *trackAction = nullptr;
    m_trackButton = makeButton(&trackAction, tr("开始跟踪（Ctrl+R）"),
                               tr("用已打的点/框跑全片跟踪，出硬 mask。"), true, this);
    m_resetButton = makeButton(nullptr, tr("重置"),
                               tr("清空已打的点和框，恢复默认参数。"), true, this);
    toolbar->addWidget(m_trackButton);
    toolbar->addWidget(m_resetButton);
    toolbar->addStretch();
    m_statusLabel = new QLabel(tr("就绪：先导入视频，再来打点"), this);

    layout->addWidget(m_preview, 1);
    layout->addLayout(labeledRow(tr("模型"), m_modelCombo,
                                 tr("模型：SAM2 各档。默认 base_plus（平衡，5060 Ti 推荐）。")));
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
    m_threshold->setValue(settingsValue("mattebox/sam/threshold", 0.0).toDouble());
    m_fillHole->setChecked(settingsValue("mattebox/sam/fill_hole", true).toBool());
    m_nonOverlap->setChecked(settingsValue("mattebox/sam/non_overlap", true).toBool());
    m_directionCombo->setCurrentIndex(
        settingsValue("mattebox/sam/direction", 0).toInt());
}

void SelectPage::saveParams() {
    setSettingsValue("mattebox/sam/threshold", m_threshold->value());
    setSettingsValue("mattebox/sam/fill_hole", m_fillHole->isChecked());
    setSettingsValue("mattebox/sam/non_overlap", m_nonOverlap->isChecked());
    setSettingsValue("mattebox/sam/direction", m_directionCombo->currentIndex());
    setSettingsValue("mattebox/sam/model", m_modelCombo->currentData().toString());
}

void SelectPage::refreshModels() {
    if (m_pendingRequest != -1) {
        return;
    }
    m_pendingAction = QStringLiteral("loadModels");
    m_pendingRequest = m_bridge->sendRequest(QStringLiteral("getModelStatus"), {});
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
}

void SelectPage::onAddPointClicked() {
    onPointClicked(QPoint(m_pointX->value(), m_pointY->value()), true);
}

void SelectPage::onClearPointsClicked() {
    m_fgPoints.clear();
    m_bgPoints.clear();
    m_preview->setPoints(m_fgPoints, m_bgPoints);
    m_pointsList->clear();
}

void SelectPage::onTrackClicked() {
    if (m_pendingRequest != -1) {
        return;
    }
    if (m_project->videoPath.isEmpty()) {
        m_statusLabel->setText(tr("先去导入页导入视频"));
        return;
    }
    if (m_fgPoints.isEmpty() && m_boxX2->value() <= m_boxX1->value()) {
        m_statusLabel->setText(tr("先在图上点一下人（左键前景），或填一个框"));
        return;
    }
    saveParams();
    QJsonObject params;
    params[QStringLiteral("video")] = m_project->videoPath;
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
    onClearPointsClicked();
    m_threshold->setValue(0.0);
    m_fillHole->setChecked(true);
    m_nonOverlap->setChecked(true);
    m_directionCombo->setCurrentIndex(0);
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
        if (ok) {
            const QJsonArray models = payload.value(QStringLiteral("models")).toArray();
            const QString saved = settingsValue("mattebox/sam/model",
                                                "sam2.1_hiera_base_plus").toString();
            for (const QJsonValue &v : models) {
                const QJsonObject m = v.toObject();
                if (m.value(QStringLiteral("module")).toString() != QStringLiteral("sam2")) {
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
        m_statusLabel->setText(tr("跟踪失败"));
        return;
    }
    const QJsonArray masks = payload.value(QStringLiteral("masks")).toArray();
    if (!masks.isEmpty()) {
        m_project->maskPath = masks.first().toString();
        m_project->frameDir = QFileInfo(masks.first().toString()).absolutePath();
    }
    m_statusLabel->setText(tr("跟踪完成：%1 帧，第一帧 mask 已交给抠像页")
                               .arg(payload.value(QStringLiteral("frames")).toInt()));
}
