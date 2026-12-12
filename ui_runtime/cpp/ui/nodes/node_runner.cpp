// 节点执行器实现。见 node_runner.h。

#include "node_runner.h"

#include "../pages/mattebox_page_utils.h"
#include "../../runtime/mattebox_bridge_client.h"
#include "../../runtime/mattebox_error_log.h"

#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QStandardPaths>

namespace mattebox::nodes {
namespace {

// 不发给桥的参数：界面/预设类，或桥 runner 还没接通的（参数面板里
// 已置灰说明；发过去被忽略等于假装生效，所以不发）。
const QStringList &bridgeParamBlocklist()
{
    static const QStringList keys = {
        QStringLiteral("preset"), // 预设在参数面板套成具体值
        QStringLiteral("non_overlap_masks"),
        QStringLiteral("track_direction"),
        QStringLiteral("memory_frames"),
        QStringLiteral("long_term_memory"),
        QStringLiteral("anchor_every_n_frames"),
        QStringLiteral("deflicker_radius"),
    };
    return keys;
}

QString stateText(NodeState state)
{
    switch (state) {
    case NodeState::Idle: return QStringLiteral("还没跑过");
    case NodeState::Dirty: return QStringLiteral("参数/接线改过，需要重跑");
    case NodeState::Running: return QStringLiteral("正在跑");
    case NodeState::Paused: return QStringLiteral("暂停中");
    case NodeState::Done: return QStringLiteral("已算完");
    case NodeState::Failed: return QStringLiteral("上次跑失败了");
    }
    return QString();
}

// outputs 的一路 → {dir, pattern, files, frame_count}（和桥
// node_outputs.sequence_entry 同形状，精修两步合并时本地拼）。
QJsonObject sequenceEntry(const QStringList &files)
{
    QJsonObject entry;
    if (files.isEmpty())
        return entry;
    const QFileInfo first(files.first());
    QString stem = first.completeBaseName();
    QString digits;
    while (!stem.isEmpty() && stem.back().isDigit()) {
        digits.prepend(stem.back());
        stem.chop(1);
    }
    entry[QStringLiteral("dir")] = first.absolutePath();
    entry[QStringLiteral("pattern")] =
        digits.isEmpty() ? first.fileName()
                         : stem + QStringLiteral("%04d.") + first.suffix();
    QJsonArray array;
    for (const QString &file : files)
        array.append(file);
    entry[QStringLiteral("files")] = array;
    entry[QStringLiteral("frame_count")] = files.size();
    return entry;
}

// 结果完整性校验：每一路 files 的帧数记录、首尾帧、每个文件都在
// 才算完整。桥说成功但缺帧时返回中文原因，调用方标脏不标 Done。
// fg/alpha 两路都在时帧数还得一致（精修单帧 alpha 除外：它只有
// 1 帧、fg 是整段，那是正常形状，靠 stage 判断不在这里拦）。
// 序列帧号连续性真查：文件名尾部数字应严格逐帧 +1
// （自然序首尾对得上）。缺号/重号/乱序返回中文原因。
QString sequenceGapProblem(const QStringList &files)
{
    QVector<qint64> numbers;
    for (const QString &file : files) {
        const QString stem = QFileInfo(file).completeBaseName();
        int start = stem.size();
        while (start > 0 && stem.at(start - 1).isDigit())
            --start;
        if (start == stem.size())
            return QString(); // 没帧号的命名不判缺帧
        bool ok = false;
        const qint64 number = stem.mid(start).toLongLong(&ok);
        if (!ok)
            return QString();
        numbers.append(number);
    }
    for (int i = 1; i < numbers.size(); ++i) {
        if (numbers.at(i) == numbers.at(i - 1))
            return QStringLiteral("第 %1 帧号重复了（%2）")
                .arg(i).arg(numbers.at(i));
        if (numbers.at(i) < numbers.at(i - 1))
            return QStringLiteral(
                       "帧号顺序乱了：第 %1 个是 %2，前一个是 %3")
                .arg(i).arg(numbers.at(i)).arg(numbers.at(i - 1));
        if (numbers.at(i) > numbers.at(i - 1) + 1)
            return QStringLiteral("缺帧：%1 后面直接跳到 %2，"
                                  "中间缺 %3 帧")
                .arg(numbers.at(i - 1)).arg(numbers.at(i))
                .arg(numbers.at(i) - numbers.at(i - 1) - 1);
    }
    return QString();
}

QString outputsProblem(const QJsonObject &outputs)
{
    QHash<QString, int> routeCounts;
    for (auto it = outputs.begin(); it != outputs.end(); ++it) {
        if (!it.value().isObject())
            continue;
        const QJsonObject entry = it.value().toObject();
        if (!entry.contains(QStringLiteral("files")))
            continue;
        QStringList files;
        for (const QJsonValue &value :
             entry.value(QStringLiteral("files")).toArray())
            files.append(value.toString());
        if (files.isEmpty())
            return QStringLiteral("「%1」这一路没有文件").arg(it.key());
        const int declared =
            entry.value(QStringLiteral("frame_count")).toInt(-1);
        if (declared >= 0 && declared != files.size())
            return QStringLiteral("「%1」记录 %2 帧，实际只有 %3 个文件")
                .arg(it.key())
                .arg(declared)
                .arg(files.size());
        for (int i = 0; i < files.size(); ++i)
            if (!QFileInfo::exists(files.at(i)))
                return QStringLiteral("「%1」第 %2 个文件不在了：%3")
                    .arg(it.key())
                    .arg(i)
                    .arg(files.at(i));
        const QString gap = sequenceGapProblem(files);
        if (!gap.isEmpty())
            return QStringLiteral("「%1」这一路%2").arg(it.key(), gap);
        routeCounts.insert(it.key(), files.size());
    }
    const int fg = routeCounts.value(QStringLiteral("fg"), -1);
    const int alpha = routeCounts.value(QStringLiteral("alpha"), -1);
    if (fg > 1 && alpha > 1 && fg != alpha)
        return QStringLiteral("前景 %1 帧、Alpha %2 帧，对不上")
            .arg(fg)
            .arg(alpha);
    return QString();
}

QStringList expandPattern(const QString &pattern)
{
    // pattern 形如 /dir/alpha_%04d.png：按帧号从 0 往上数到断号为止
    // （和桥 _expand_pattern 同口径，不用裸 glob 数备份文件）。
    QStringList files;
    for (int i = 0;; ++i) {
        const QString path = PageShared::frameFileName(pattern, i);
        if (!QFileInfo::exists(path))
            break;
        files.append(path);
    }
    return files;
}

} // namespace

NodeRunner::NodeRunner(GraphModel *model, MatteboxBridgeClient *bridge,
                       QObject *parent)
    : QObject(parent), m_model(model), m_bridge(bridge)
{
    const QString docs =
        QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    m_baseDir = QDir(docs.isEmpty() ? QDir::homePath() : docs)
                    .filePath(QStringLiteral("MatteBox"));
    connect(m_bridge, &MatteboxBridgeClient::requestFinished, this,
            &NodeRunner::onRequestFinished);
    connect(m_bridge, &MatteboxBridgeClient::bridgeEvent, this,
            &NodeRunner::onBridgeEvent);
    connect(m_bridge, &MatteboxBridgeClient::pauseFinished, this,
            &NodeRunner::onPauseFinished);
    connect(m_bridge, &MatteboxBridgeClient::stopFinished, this,
            &NodeRunner::onStopFinished);
}

void NodeRunner::setProjectBaseDir(const QString &dir)
{
    if (!dir.isEmpty())
        m_baseDir = dir;
}

QString NodeRunner::nodeOutDir(const QString &nodeId) const
{
    const NodeInstance *node = m_model ? m_model->node(nodeId) : nullptr;
    const QString type = node ? node->typeId : QStringLiteral("node");
    return QDir(m_baseDir)
        .filePath(QStringLiteral("mattebox_out/%1_%2").arg(nodeId, type));
}

NodeRunner::Upstream NodeRunner::upstreamFor(const NodeInstance &node,
                                             const QString &portId) const
{
    Upstream up;
    for (const Connection &conn : m_model->connections()) {
        if (conn.toNode != node.id || conn.toPort != portId)
            continue;
        up.connected = true;
        up.nodeId = conn.fromNode;
        up.fromPort = conn.fromPort;
        const NodeInstance *from = m_model->node(conn.fromNode);
        if (!from)
            return up;
        up.nodeName = from->name;
        up.entry = from->outputs.value(conn.fromPort).toObject();
        const QString dir =
            up.entry.value(QStringLiteral("dir")).toString();
        const QString pattern =
            up.entry.value(QStringLiteral("pattern")).toString();
        up.pattern = dir.isEmpty() || pattern.contains(QLatin1Char('/'))
                         ? pattern
                         : QDir(dir).filePath(pattern);
        for (const QJsonValue &value :
             up.entry.value(QStringLiteral("files")).toArray())
            up.files.append(value.toString());
        return up;
    }
    return up;
}

void NodeRunner::setTimelineRange(int inFrame, int outFrame,
                                  bool hasRange)
{
    m_timelineIn = qMax(0, inFrame);
    m_timelineOut = outFrame;
    m_timelineHasRange = hasRange;
}

NodeRunner::Upstream NodeRunner::resolveUpstream(
    const NodeInstance &node, const QString &portId,
    QStringList *visited) const
{
    Upstream up = upstreamFor(node, portId);
    if (!up.connected)
        return up;
    const NodeInstance *from = m_model->node(up.nodeId);
    if (!from || !from->passThrough || !from->type())
        return up;
    // 真直通：被直通节点的输出口对应哪个输入口，按端口
    // 语义打分挑（主图→主图、蒙版→蒙版），递归解析到
    // 真正算出结果的那个上游。防环：访问过的直通节点
    // 不再进。
    if (visited->contains(from->id))
        return up;
    visited->append(from->id);
    const PortDef *outPort = from->type()->outputPort(up.fromPort);
    const NodeInstance *target = &node;
    const PortDef *downIn = target->type()
        ? target->type()->inputPort(portId) : nullptr;
    if (!outPort || !downIn)
        return up;
    QString bestInput;
    int bestScore = -1000;
    for (const Connection &conn : m_model->connections()) {
        if (conn.toNode != from->id)
            continue;
        const NodeInstance *src = m_model->node(conn.fromNode);
        const PortDef *srcOut = src && src->type()
            ? src->type()->outputPort(conn.fromPort) : nullptr;
        const PortDef *delIn = from->type()->inputPort(conn.toPort);
        if (!srcOut || !delIn)
            continue;
        const int score =
            bridgePairScore(*srcOut, *delIn, *outPort, *downIn);
        if (score > bestScore) {
            bestScore = score;
            bestInput = conn.toPort;
        }
    }
    if (bestInput.isEmpty() || bestScore <= -1000)
        return up; // 直通但没接输入：validateInputs 会报清
    return resolveUpstream(*from, bestInput, visited);
}

QString NodeRunner::validateInputs(
    const NodeInstance &node, QHash<QString, Upstream> *inputs)
{
    const NodeTypeDef *type = node.type();
    if (!type)
        return QStringLiteral("不认识这个节点类型：%1。").arg(node.typeId);
    for (const PortDef &port : type->inputs) {
        QStringList visited;
        const Upstream up = resolveUpstream(node, port.id, &visited);
        inputs->insert(port.id, up);
        if (!up.connected) {
            if (!port.optional)
                return QStringLiteral(
                           "「%1」的「%2」口还没连线：先把上游节点的输出"
                           "接到这个口，再点开始。")
                    .arg(node.name, port.name);
            continue;
        }
        const NodeInstance *from = m_model->node(up.nodeId);
        if (!from)
            return QStringLiteral("「%1」的「%2」口连的上游节点不见了，"
                                  "重新连一次线。")
                .arg(node.name, port.name);
        if (from->passThrough)
            return QStringLiteral(
                       "上游「%1」是直通（Pass Through），但它对应"
                       "的输入口没接上游结果，直通不过来。给「%1」"
                       "接好输入，或选中它按直通快捷键恢复计算"
                       "并跑完，再跑「%2」。")
                .arg(from->name, node.name);
        if (from->state != NodeState::Done || up.files.isEmpty())
            return QStringLiteral(
                       "上游「%1」%2：「%3」的「%4」口要它的结果，"
                       "先点「%1」上的开始跑完它，再跑这个节点。")
                .arg(from->name, stateText(from->state), node.name,
                     port.name);
        // 首帧/尾帧/帧数都查：只查首帧会把截断的序列当完整结果
        // 喂下去，下游算到一半才崩。缺帧把上游标脏，提示重跑。
        const int declared =
            up.entry.value(QStringLiteral("frame_count")).toInt(-1);
        QString missing;
        if (declared >= 0 && declared != up.files.size())
            missing = QStringLiteral("记录里 %1 帧，文件列表只有 %2 个")
                          .arg(declared)
                          .arg(up.files.size());
        else if (!QFileInfo::exists(up.files.first()))
            missing = QStringLiteral("首帧文件不在了：%1")
                          .arg(up.files.first());
        else if (!QFileInfo::exists(up.files.last()))
            missing = QStringLiteral("尾帧文件不在了：%1")
                          .arg(up.files.last());
        else
            missing = sequenceGapProblem(up.files);
        if (!missing.isEmpty()) {
            m_model->markDirtyFrom(from->id);
            return QStringLiteral(
                       "上游「%1」的结果缺帧（%2），已把它标脏。"
                       "先重跑「%1」补全，再跑「%3」。")
                .arg(from->name, missing, node.name);
        }
    }
    return QString();
}

bool NodeRunner::buildParams(const NodeInstance &node,
                             const QHash<QString, Upstream> &inputs,
                             QString *method, QJsonObject *params,
                             QString *error)
{
    const NodeTypeDef *type = node.type();
    *method = type->bridgeMethod;
    QJsonObject p = node.params;
    for (const QString &key : bridgeParamBlocklist())
        p.remove(key);
    p[QStringLiteral("node_id")] = node.id;
    // 日志键统一：桥按 window 写 logs/<window>.log，导出按 typeId
    // 经映射找同一文件，所以发中文类型名，不发节点名（抠像1）。
    p[QStringLiteral("window")] = MatteBoxErrorLog::windowName(node.typeId);
    const QString outDir = nodeOutDir(node.id);
    p[QStringLiteral("out_dir")] = outDir;

    const auto input = [&inputs](const char *port) {
        return inputs.value(QString::fromLatin1(port));
    };
    const auto unsupported = [&node, error](const QString &what) {
        *error = QStringLiteral(
                     "「%1」的%2连了，但这个节点暂时不支持它（色彩/合成"
                     "节点支持效果蒙版）。先断开这条线再跑，免得以为"
                     "生效了其实没生效。")
                     .arg(node.name, what);
        return false;
    };

    if (node.typeId == QStringLiteral("loader")) {
        if (input("effect_mask").connected)
            return unsupported(QStringLiteral("效果蒙版口"));
        if (p.value(QStringLiteral("path")).toString().isEmpty()) {
            *error = QStringLiteral(
                         "「%1」还没选素材：选中它，在右边参数里选视频"
                         "文件或图片序列文件夹，再点开始。")
                         .arg(node.name);
            return false;
        }
    } else if (node.typeId == QStringLiteral("select")) {
        if (input("effect_mask").connected)
            return unsupported(QStringLiteral("效果蒙版口"));
        if (input("mask").connected)
            return unsupported(QStringLiteral("初始蒙版口"));
        const Upstream image = input("image");
        const QJsonArray points =
            p.value(QStringLiteral("points")).toArray();
        const QJsonArray box = p.value(QStringLiteral("box")).toArray();
        if (points.isEmpty() && box.size() != 4) {
            *error = QStringLiteral(
                         "「%1」还没打点/框选：选中它，在查看器上点一下"
                         "要抠的人（或拖一个框），再点开始。")
                         .arg(node.name);
            return false;
        }
        const int frameIdx =
            p.value(QStringLiteral("frame_idx")).toInt(0);
        if (frameIdx < 0 || frameIdx >= image.files.size()) {
            *error = QStringLiteral(
                         "打点帧 %1 超出范围：上游素材共 %2 帧（0 到 %3）。"
                         "在右边参数里改打点帧。")
                         .arg(frameIdx)
                         .arg(image.files.size())
                         .arg(image.files.size() - 1);
            return false;
        }
        // sam2Track 要帧文件夹（frame_%04d.png）：上游图像路就是这个
        // 命名（导入/色彩/合成节点都这么写）。
        p[QStringLiteral("frame_dir")] =
            QFileInfo(image.files.first()).absolutePath();
        p[QStringLiteral("obj_id")] = 1;
        const QImage first(image.files.first());
        if (!first.isNull()) {
            p[QStringLiteral("video_width")] = first.width();
            p[QStringLiteral("video_height")] = first.height();
        }
        if (box.size() != 4)
            p.remove(QStringLiteral("box"));
    } else if (node.typeId == QStringLiteral("matte")) {
        if (input("effect_mask").connected)
            return unsupported(QStringLiteral("效果蒙版口"));
        const Upstream image = input("image");
        const Upstream mask = input("mask");
        if (!QFileInfo(image.pattern).fileName().startsWith(
                QStringLiteral("frame_"))) {
            *error = QStringLiteral(
                         "「%1」的素材口接的不是帧序列（%2）：抠像要 "
                         "frame_ 帧序列。中间加一个导入/色彩节点转一下，"
                         "再连过来。")
                         .arg(node.name, image.pattern);
            return false;
        }
        // 序列输入：frame_dir + 整段范围，桥会把帧拼成临时视频喂
        // MatAnyone2（和老抠像页截取段同一条路）。
        p[QStringLiteral("video")] = QString();
        p[QStringLiteral("frame_dir")] =
            QFileInfo(image.files.first()).absolutePath();
        // 时间线入/出点生效于抠像：只算范围内那段，mask
        // 用入点那帧的（段首帧 mask）。
        int startFrame = 0;
        int endFrame = image.files.size() - 1;
        if (m_timelineHasRange) {
            startFrame = qBound(0, m_timelineIn, endFrame);
            endFrame = qBound(startFrame, m_timelineOut, endFrame);
            if (m_timelineIn > image.files.size() - 1) {
                *error = QStringLiteral(
                             "时间线入点 %1 超出素材范围：上游共 "
                             "%2 帧。把入点往前挪再跑抠像。")
                             .arg(m_timelineIn)
                             .arg(image.files.size());
                return false;
            }
        }
        p[QStringLiteral("mask")] = mask.files.at(
            qBound(0, startFrame, int(mask.files.size()) - 1));
        p[QStringLiteral("start_frame")] = startFrame;
        p[QStringLiteral("end_frame")] = endFrame;
        if (!p.contains(QStringLiteral("fps")))
            p[QStringLiteral("fps")] = 25.0;
    } else if (node.typeId == QStringLiteral("corridorkey")) {
        if (input("effect_mask").connected)
            return unsupported(QStringLiteral("效果蒙版口"));
        const Upstream image = input("image");
        const Upstream mask = input("mask");
        p[QStringLiteral("image_pattern")] = image.pattern;
        p[QStringLiteral("mask_pattern")] = mask.pattern;
        // 时间线入/出点和抠像节点一致生效：桥按 start/end 切
        // 两路序列再逐帧配对，输出从 0000 重新编号，帧号对齐。
        int startFrame = 0;
        int endFrame = image.files.size() - 1;
        if (m_timelineHasRange) {
            if (m_timelineIn > image.files.size() - 1) {
                *error = QStringLiteral(
                             "时间线入点 %1 超出素材范围：上游共 "
                             "%2 帧。把入点往前挪再跑抠像。")
                             .arg(m_timelineIn)
                             .arg(image.files.size());
                return false;
            }
            startFrame = qBound(0, m_timelineIn, endFrame);
            endFrame = qBound(startFrame, m_timelineOut, endFrame);
        }
        p[QStringLiteral("start_frame")] = startFrame;
        p[QStringLiteral("end_frame")] = endFrame;
    } else if (node.typeId == QStringLiteral("refine")) {
        if (input("effect_mask").connected)
            return unsupported(QStringLiteral("效果蒙版口"));
        const Upstream image = input("image");
        const Upstream mask = input("mask");
        const int frame = p.value(QStringLiteral("frame")).toInt(0);
        if (frame < 0 || frame >= image.files.size()
            || frame >= mask.files.size()) {
            *error = QStringLiteral(
                         "关键帧 %1 超出范围：素材 %2 帧、蒙版 %3 帧。"
                         "在右边参数里改关键帧。")
                         .arg(frame)
                         .arg(image.files.size())
                         .arg(mask.files.size());
            return false;
        }
        const QString refinedDir =
            QDir(outDir).filePath(QStringLiteral("refined"));
        QDir().mkpath(refinedDir);
        p[QStringLiteral("image")] = image.files.at(frame);
        p[QStringLiteral("mask")] = mask.files.at(frame);
        const QString outPath =
            QDir(refinedDir)
                .filePath(PageShared::frameFileName(
                    QStringLiteral("alpha_%04d.png"), frame));
        p[QStringLiteral("out")] = outPath;
        // 撤销备份在精修之前做（老精修页同一规矩）。
        if (QFileInfo::exists(outPath)) {
            QFile::remove(outPath + QStringLiteral(".bak"));
            QFile::copy(outPath, outPath + QStringLiteral(".bak"));
        }
        // 画笔 trimap 覆盖层：查看器画笔存在节点输出目录下，有就发。
        const QString overlay =
            QDir(outDir).filePath(QStringLiteral("trimap/%1").arg(
                PageShared::frameFileName(
                    QStringLiteral("trimap_overlay_%04d.png"), frame)));
        if (QFileInfo::exists(overlay))
            p[QStringLiteral("trimap_overlay")] = overlay;
        // 第二步合并要用的上下文。
        m_refineContext = QJsonObject{
            {QStringLiteral("alpha_pattern"), mask.pattern},
            {QStringLiteral("fg_pattern"), image.pattern},
            {QStringLiteral("refined_dir"), refinedDir},
            {QStringLiteral("out_dir"), outDir},
            {QStringLiteral("apply"),
             p.value(QStringLiteral("apply_to_sequence")).toBool(true)
                 && mask.files.size() > 1},
            {QStringLiteral("frame"), frame},
            {QStringLiteral("image_file"), image.files.at(frame)},
        };
        p.remove(QStringLiteral("frame"));
        p.remove(QStringLiteral("apply_to_sequence"));
    } else if (node.typeId == QStringLiteral("export")) {
        // 时间线入/出点生效于导出（和导出节点 in/out 参数
        // 同步，见工作区 rangeChanged；这里再注入一遍兜底，
        // 两边永远一致）。
        if (m_timelineHasRange) {
            p[QStringLiteral("in_frame")] = m_timelineIn;
            p[QStringLiteral("out_frame")] = m_timelineOut;
        }
        p[QStringLiteral("fg_pattern")] = input("fg").pattern;
        p[QStringLiteral("alpha_pattern")] = input("alpha").pattern;
        // 导出目录：参数里填了就用填的，没填用节点自己的输出目录，
        // 不偷偷写到素材旁边。
        const QString userDir =
            node.params.value(QStringLiteral("out_dir")).toString();
        p[QStringLiteral("out_dir")] = userDir.isEmpty() ? outDir : userDir;
    } else if (node.typeId == QStringLiteral("merge")) {
        p[QStringLiteral("background_pattern")] =
            input("background").pattern;
        p[QStringLiteral("foreground_pattern")] =
            input("foreground").pattern;
        if (input("effect_mask").connected)
            p[QStringLiteral("effect_mask_pattern")] =
                input("effect_mask").pattern;
    } else {
        // 四个色彩节点：image + 可选 effect_mask（+ 调色的 Match 参考）。
        p[QStringLiteral("input_pattern")] = input("image").pattern;
        if (input("effect_mask").connected)
            p[QStringLiteral("effect_mask_pattern")] =
                input("effect_mask").pattern;
        if (node.typeId == QStringLiteral("colorCorrector")) {
            if (input("match_mask").connected)
                return unsupported(QStringLiteral("Match 蒙版口"));
            if (input("match_reference").connected)
                p[QStringLiteral("reference_pattern")] =
                    input("match_reference").pattern;
        }
    }
    *params = p;
    return true;
}

void NodeRunner::setRunning(const QString &nodeId)
{
    const bool was = isRunning();
    m_runningNodeId = nodeId;
    // 任务结束（跑完/失败/取消）必须清暂停标志：连点暂停时
    // 任务可能在暂停确认回来前就跑完，标志残留会让界面以为
    // 还暂停着（Round3 探针实测 paused=1 running=0）。
    if (nodeId.isEmpty())
        m_paused = false;
    if (was != isRunning())
        emit runningChanged(isRunning());
}

void NodeRunner::runNode(const QString &nodeId)
{
    const NodeInstance *node = m_model ? m_model->node(nodeId) : nullptr;
    if (!node)
        return;
    if (isRunning()) {
        if (m_runningNodeId == nodeId && m_paused) {
            // 暂停中的同一节点点开始 = 继续。
            if (!m_bridge->resumeCurrentTask())
                emit statusMessage(
                    QStringLiteral("没有暂停的任务，不用继续。"), false);
            return;
        }
        const NodeInstance *running = m_model->node(m_runningNodeId);
        emit statusMessage(
            QStringLiteral("「%1」正在跑：同一时间只能跑一个节点，"
                           "等它跑完或点它的取消，再跑「%2」。")
                .arg(running ? running->name : m_runningNodeId, node->name),
            true);
        return;
    }
    if (m_bridge->isTaskRunning()) {
        emit statusMessage(
            QStringLiteral("桥上还有任务在跑（%1）：等它结束再点开始。")
                .arg(m_bridge->currentTaskDescription()),
            true);
        return;
    }
    if (node->passThrough) {
        emit statusMessage(
            QStringLiteral("「%1」是直通（Pass Through），不用跑："
                           "下游直接用它的上游结果。想让它真算，"
                           "选中它按直通快捷键恢复计算。")
                .arg(node->name),
            false);
        return;
    }
    QHash<QString, Upstream> inputs;
    const QString invalid = validateInputs(*node, &inputs);
    if (!invalid.isEmpty()) {
        emit statusMessage(invalid, true);
        return;
    }
    QString method;
    QJsonObject params;
    QString error;
    if (!buildParams(*node, inputs, &method, &params, &error)) {
        emit statusMessage(error, true);
        return;
    }
    QDir().mkpath(nodeOutDir(nodeId));
    m_stage = 1;
    m_paused = false;
    m_cancelRequested = false;
    setRunning(nodeId);
    m_model->setNodeState(nodeId, NodeState::Running);
    m_model->setNodeProgress(nodeId, 0);
    emit statusMessage(
        QStringLiteral("正在跑「%1」…").arg(node->name), false);
    sendStage(method, params, 3600000);
}

void NodeRunner::sendStage(const QString &method,
                           const QJsonObject &params, int timeoutMs)
{
    m_pendingRequest = m_bridge->sendRequest(method, params, timeoutMs);
    if (m_pendingRequest == -1) {
        // 桥没起来/正忙：节点标失败并说清，不假装在跑。
        const QString nodeId = m_runningNodeId;
        const NodeInstance *node = m_model->node(nodeId);
        const QString message =
            QStringLiteral("「%1」没发出去：桥没起来或正忙，"
                           "等一下再点开始。")
                .arg(node ? node->name : nodeId);
        m_model->setNodeState(nodeId, NodeState::Failed, message);
        setRunning(QString());
        emit statusMessage(message, true);
        emit nodeRunFinished(nodeId, false);
    }
}

void NodeRunner::pauseNode(const QString &nodeId)
{
    if (!isRunning() || m_runningNodeId != nodeId) {
        emit statusMessage(
            QStringLiteral("这个节点没在跑，不用暂停。"), false);
        return;
    }
    if (m_paused) {
        if (!m_bridge->resumeCurrentTask())
            emit statusMessage(
                QStringLiteral("没有暂停的任务，不用继续。"), false);
        return;
    }
    if (!m_bridge->pauseCurrentTask())
        emit statusMessage(
            QStringLiteral("没有正在跑的任务，不用暂停。"), false);
}

void NodeRunner::cancelNode(const QString &nodeId)
{
    if (!isRunning() || m_runningNodeId != nodeId) {
        emit statusMessage(
            QStringLiteral("这个节点没在跑，不用取消。"), false);
        return;
    }
    m_cancelRequested = true;
    if (!m_bridge->stopCurrentTask()) {
        m_cancelRequested = false;
        emit statusMessage(
            QStringLiteral("停止没发出去：可能已经在停了，等一下。"),
            true);
    }
}

void NodeRunner::onBridgeEvent(const QString &name,
                               const QJsonObject &data)
{
    if (name != QStringLiteral("taskProgress") || !isRunning())
        return;
    const QString nodeId =
        data.value(QStringLiteral("node_id")).toString();
    if (!nodeId.isEmpty() && nodeId != m_runningNodeId)
        return;
    const double percent =
        data.value(QStringLiteral("percent")).toDouble(-1);
    if (percent >= 0)
        m_model->setNodeProgress(m_runningNodeId, percent);
    const int frame = data.value(QStringLiteral("frame")).toInt(0);
    const int total = data.value(QStringLiteral("total")).toInt(0);
    const NodeInstance *node = m_model->node(m_runningNodeId);
    if (node && total > 1)
        emit statusMessage(
            QStringLiteral("正在跑「%1」…第 %2 / %3 帧（%4%）")
                .arg(node->name)
                .arg(frame)
                .arg(total)
                .arg(qRound(qBound(0.0, percent, 100.0))),
            false);
}

void NodeRunner::onPauseFinished(bool ok, const QJsonObject &payload)
{
    if (!isRunning())
        return;
    const QString state =
        payload.value(QStringLiteral("state")).toString();
    const QString message = PageShared::displayText(
        payload.value(QStringLiteral("message")).toString());
    if (ok && state == QStringLiteral("paused")) {
        m_paused = true;
        m_model->setNodeState(m_runningNodeId, NodeState::Paused);
    } else if (ok && state == QStringLiteral("running")) {
        m_paused = false;
        m_model->setNodeState(m_runningNodeId, NodeState::Running);
    }
    if (!message.isEmpty())
        emit statusMessage(message, !ok);
    else if (!ok)
        emit statusMessage(
            QStringLiteral("暂停/继续没确认，再点一次试试。"), true);
}

void NodeRunner::onStopFinished(bool ok, const QJsonObject &payload)
{
    Q_UNUSED(ok)
    Q_UNUSED(payload)
    // 停止的收尾在任务自己的回包里（TASK_STOPPED），这里只兜底：
    // 任务回包已经先到了的话 isRunning() 为假，什么都不做。
}

void NodeRunner::onRequestFinished(int id, bool ok,
                                   const QJsonObject &payload)
{
    if (id != m_pendingRequest || !isRunning())
        return;
    m_pendingRequest = -1;
    const QString nodeId = m_runningNodeId;
    const NodeInstance *node = m_model->node(nodeId);
    if (!node) {
        setRunning(QString());
        return;
    }
    if (!ok) {
        const QString code =
            payload.value(QStringLiteral("code")).toString();
        if (code == QStringLiteral("TASK_STOPPED")
            || m_cancelRequested) {
            const QString message =
                QStringLiteral("已取消「%1」：没跑完，半成品不完整，"
                               "别当正式结果用。")
                    .arg(node->name);
            m_model->setNodeState(nodeId, NodeState::Dirty, message);
            setRunning(QString());
            emit statusMessage(message, false);
            emit nodeRunFinished(nodeId, false);
            return;
        }
        const QString message = PageShared::bridgeErrorText(payload);
        MatteBoxErrorLog::recordError(
            node->typeId, QStringLiteral("运行节点「%1」").arg(node->name),
            payload);
        m_model->setNodeState(nodeId, NodeState::Failed, message);
        setRunning(QString());
        emit statusMessage(
            QStringLiteral("「%1」跑失败：%2").arg(node->name, message),
            true);
        emit nodeRunFinished(nodeId, false);
        return;
    }
    // 精修第一步完成：要应用到全序列就发第二步合并。
    if (node->typeId == QStringLiteral("refine") && m_stage == 1
        && m_refineContext.value(QStringLiteral("apply")).toBool()) {
        m_stage = 2;
        QJsonObject params{
            {QStringLiteral("node_id"), nodeId},
            {QStringLiteral("window"),
             MatteBoxErrorLog::windowName(node->typeId)},
            {QStringLiteral("alpha_pattern"),
             m_refineContext.value(QStringLiteral("alpha_pattern"))},
            {QStringLiteral("fg_pattern"),
             m_refineContext.value(QStringLiteral("fg_pattern"))},
            {QStringLiteral("refined_dir"),
             m_refineContext.value(QStringLiteral("refined_dir"))},
            {QStringLiteral("out_dir"),
             m_refineContext.value(QStringLiteral("out_dir"))},
        };
        emit statusMessage(
            QStringLiteral("「%1」关键帧修完，正在合并到全序列…")
                .arg(node->name),
            false);
        sendStage(QStringLiteral("applyRefined"), params, 600000);
        return;
    }
    finishRun(true, payload);
}

void NodeRunner::finishRun(bool ok, const QJsonObject &payload)
{
    Q_UNUSED(ok)
    const QString nodeId = m_runningNodeId;
    const NodeInstance *node = m_model->node(nodeId);
    QJsonObject outputs =
        payload.value(QStringLiteral("outputs")).toObject();
    if (node && node->typeId == QStringLiteral("refine")) {
        // 精修 outputs 本地拼：alpha 是合并后序列（或单帧），
        // fg 是合并后的前景（没去溢色时就是素材序列本身）。
        QJsonObject built;
        built[QStringLiteral("node_id")] = nodeId;
        built[QStringLiteral("out_dir")] = nodeOutDir(nodeId);
        QStringList alphaFiles;
        QStringList fgFiles;
        if (m_stage == 2) {
            alphaFiles = expandPattern(
                payload.value(QStringLiteral("alpha_pattern")).toString());
            const QString fgPattern =
                payload.value(QStringLiteral("fg_pattern")).toString();
            fgFiles = fgPattern.isEmpty()
                          ? expandPattern(m_refineContext
                                              .value(QStringLiteral(
                                                  "fg_pattern"))
                                              .toString())
                          : expandPattern(fgPattern);
        } else {
            const int frame =
                m_refineContext.value(QStringLiteral("frame")).toInt(0);
            const QString alpha =
                QDir(m_refineContext
                         .value(QStringLiteral("refined_dir"))
                         .toString())
                    .filePath(PageShared::frameFileName(
                        QStringLiteral("alpha_%04d.png"), frame));
            if (QFileInfo::exists(alpha))
                alphaFiles = {alpha};
            fgFiles = {m_refineContext
                           .value(QStringLiteral("image_file"))
                           .toString()};
        }
        if (!alphaFiles.isEmpty())
            built[QStringLiteral("alpha")] = sequenceEntry(alphaFiles);
        if (!fgFiles.isEmpty())
            built[QStringLiteral("fg")] = sequenceEntry(fgFiles);
        built[QStringLiteral("frame_count")] =
            qMax(alphaFiles.size(), fgFiles.size());
        outputs = built;
    }
    if (outputs.isEmpty()) {
        // 桥说成功却没给 outputs：不假装有结果，标失败说清。
        const QString message =
            QStringLiteral("「%1」桥回了成功但没给结果文件，"
                           "结果不可用。再点一次开始，还这样就看桥日志。")
                .arg(node ? node->name : nodeId);
        m_model->setNodeState(nodeId, NodeState::Failed, message);
        setRunning(QString());
        emit statusMessage(message, true);
        emit nodeRunFinished(nodeId, false);
        return;
    }
    m_model->setNodeOutputs(nodeId, outputs);
    // 下游已有结果和新结果对不上：标脏提醒重跑（不自动跑）。
    for (const QString &down : m_model->allDownstream(nodeId)) {
        const NodeInstance *downNode = m_model->node(down);
        if (downNode && downNode->state == NodeState::Done)
            m_model->markDirtyFrom(down);
    }
    // 缺帧/帧数对不上：结果保留可看，但标脏不标 Done，别当完整
    // 结果喂下游（下游校验也会拦，这里先说清）。
    const QString problem = outputsProblem(outputs);
    // 运行中被改参/改线波及（守卫漏网的保险）：这份结果是旧参数
    // 算的，标脏不标 Done。
    const bool changedWhileRunning =
        m_model->consumeDirtyWhileRunning(nodeId);
    if (!problem.isEmpty() || changedWhileRunning) {
        const QString message =
            !problem.isEmpty()
                ? QStringLiteral("「%1」跑完了但结果缺帧：%2。"
                                 "已标脏，重跑这个节点补全，"
                                 "别拿这份结果跑下游。")
                      .arg(node ? node->name : nodeId, problem)
                : QStringLiteral("「%1」跑完了，但运行中参数/接线"
                                 "被改过，这份结果是旧参数算的，"
                                 "已标脏。再点一次开始按新参数重跑。")
                      .arg(node ? node->name : nodeId);
        m_model->setNodeState(nodeId, NodeState::Dirty, message);
        setRunning(QString());
        emit statusMessage(message, true);
        emit nodeRunFinished(nodeId, false);
        return;
    }
    m_model->setNodeState(nodeId, NodeState::Done);
    const QString warning = PageShared::displayText(
        payload.value(QStringLiteral("warning")).toString());
    setRunning(QString());
    emit statusMessage(
        warning.isEmpty()
            ? QStringLiteral("「%1」跑完了（%2 帧）。点节点能在查看器"
                             "里看结果，下游节点点开始接着跑。")
                  .arg(node ? node->name : nodeId)
                  .arg(outputs.value(QStringLiteral("frame_count"))
                           .toInt())
            : QStringLiteral("「%1」跑完了。注意：%2")
                  .arg(node ? node->name : nodeId, warning),
        false);
    emit nodeRunFinished(nodeId, true);
}

} // namespace mattebox::nodes
