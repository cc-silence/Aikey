// MatteBox：桥客户端实现。协议见 mattebox_bridge_client.h。

#include "mattebox_bridge_client.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonParseError>

MatteboxBridgeClient::MatteboxBridgeClient(const QString &appDir,
                                           const QString &pythonExecutable,
                                           QObject *parent)
    : QObject(parent), m_appDir(appDir), m_pythonExecutable(pythonExecutable) {
    m_process = new QProcess(this);
    connect(m_process, &QProcess::readyReadStandardOutput, this,
            &MatteboxBridgeClient::onReadyReadStdout);
    connect(m_process, &QProcess::readyReadStandardError, this,
            &MatteboxBridgeClient::onReadyReadStderr);
    connect(m_process, &QProcess::finished, this,
            &MatteboxBridgeClient::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this,
            &MatteboxBridgeClient::onProcessError);
    m_timeoutTimer.setSingleShot(true);
    connect(&m_timeoutTimer, &QTimer::timeout, this,
            &MatteboxBridgeClient::onRequestTimeout);
}

MatteboxBridgeClient::~MatteboxBridgeClient() { stop(); }

QString MatteboxBridgeClient::bridgeScriptPath() const {
    return QDir(m_appDir).filePath(QStringLiteral("bridge/mattebox_bridge.py"));
}

bool MatteboxBridgeClient::start() {
    if (m_process->state() != QProcess::NotRunning) {
        return true;
    }
    if (m_pythonExecutable.isEmpty()) {
        emit bridgeError(QStringLiteral("找不到 Python：MatteBox.exe 旁边没有 "
                                        "runtime/common 里的 Python，系统里也找不"
                                        "到 python3。AI 功能用不了，导入/导出/模"
                                        "板演示照常用。"));
        return false;
    }
    const QString script = bridgeScriptPath();
    if (!QFileInfo::exists(script)) {
        emit bridgeError(QStringLiteral("找不到桥脚本：%1 不存在，安装包可能不完整。")
                             .arg(script));
        return false;
    }
    m_process->start(m_pythonExecutable, QStringList{script});
    if (!m_process->waitForStarted(5000)) {
        emit bridgeError(QStringLiteral("Python 桥启动失败：%1")
                             .arg(m_process->errorString()));
        return false;
    }
    emit bridgeStarted();
    return true;
}

void MatteboxBridgeClient::stop() {
    if (m_process->state() == QProcess::NotRunning) {
        return;
    }
    m_stopping = true;
    m_timeoutTimer.stop();
    failPending(QStringLiteral("正在退出"));
    m_timedOutId = -1;  // 桥都要停了，没有“还在跑的旧任务”了
    // 先关 stdin，让桥自己收尾退出；等 2 秒，超时 terminate，再超时 kill。
    m_process->closeWriteChannel();
    if (!m_process->waitForFinished(2000)) {
        m_process->terminate();
        if (!m_process->waitForFinished(2000)) {
            m_process->kill();
            m_process->waitForFinished(1000);
        }
    }
    m_stopping = false;
}

bool MatteboxBridgeClient::isRunning() const {
    return m_process->state() != QProcess::NotRunning;
}

int MatteboxBridgeClient::sendRequest(const QString &method,
                                      const QJsonObject &params, int timeoutMs) {
    if (!isRunning() && !start()) {
        return -1;
    }
    if (m_timedOutId != -1) {
        // B15：上一个请求超时了，但桥还在跑它——现在重发等于排队再跑
        // 一遍（跟踪/抠像最长 60 分钟），第一遍的结果还会被丢弃。
        // 等旧任务的回包到了（handleLine 里清掉 m_timedOutId）再发。
        emit bridgeError(QStringLiteral("上一个任务超时了，但桥还在跑它，"
                                        "等它跑完再点，别现在重发。"));
        return -1;
    }
    if (m_pendingId != -1) {
        // 同一时间只发一个需要等结果的请求：以前直接返回 -1，
        // 调用方基本都不检查，按钮点了没反应、用户不知道为什么。
        // 现在明确报错，界面会弹提示。
        emit bridgeError(QStringLiteral("上一个请求还没回，先等它跑完再点。"));
        return -1;
    }
    const int id = m_nextId++;
    QJsonObject request;
    request[QStringLiteral("id")] = id;
    request[QStringLiteral("method")] = method;
    request[QStringLiteral("params")] = params;
    const QByteArray line =
        QJsonDocument(request).toJson(QJsonDocument::Compact) + "\n";
    m_pendingId = id;
    m_pendingTimeoutMs = timeoutMs;
    m_process->write(line);
    m_timeoutTimer.start(timeoutMs);
    // 长任务开始：主窗口据此锁住左导航（CC 2026-12-10 决定）。
    // 只有写出去成功了才算开始；上面任何一步返回 -1 都不会到这里。
    setTaskRunning(isLongTaskMethod(method));
    return id;
}

bool MatteboxBridgeClient::isLongTaskMethod(const QString &method) {
    static const QStringList kLongTasks = {
        QStringLiteral("importVideo"), QStringLiteral("sam2Track"),
        QStringLiteral("matanyone2Matte"), QStringLiteral("vitmatteRefine"),
        QStringLiteral("applyRefined"), QStringLiteral("export")};
    return kLongTasks.contains(method);
}

void MatteboxBridgeClient::setTaskRunning(bool running) {
    if (m_taskRunning == running) {
        return;
    }
    m_taskRunning = running;
    emit taskRunningChanged(running);
}

void MatteboxBridgeClient::clearTaskRunning() {
    setTaskRunning(false);
}

void MatteboxBridgeClient::onReadyReadStdout() {
    m_stdoutBuffer += m_process->readAllStandardOutput();
    int newline = -1;
    while ((newline = m_stdoutBuffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_stdoutBuffer.left(newline);
        m_stdoutBuffer.remove(0, newline + 1);
        if (!line.trimmed().isEmpty()) {
            handleLine(line);
        }
    }
}

void MatteboxBridgeClient::onReadyReadStderr() {
    // 桥的日志走 stderr：只记下来，不当协议解析。
    const QByteArray log = m_process->readAllStandardError();
    if (!log.trimmed().isEmpty()) {
        qWarning("[mattebox-bridge] %s", log.constData());
    }
}

void MatteboxBridgeClient::handleLine(const QByteArray &line) {
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        emit bridgeError(QStringLiteral("桥回了一行看不懂的数据，已忽略（看桥日志）。"));
        return;
    }
    const QJsonObject obj = doc.object();
    if (obj.contains(QStringLiteral("event"))) {
        emit bridgeEvent(obj.value(QStringLiteral("event")).toString(),
                         obj.value(QStringLiteral("data")).toObject());
        return;
    }
    const int id = obj.value(QStringLiteral("id")).toInt(-1);
    if (id == m_timedOutId) {
        // B15：超时那个旧任务终于跑完了——放行重发，并告诉用户一声，
        // 它跑完的结果已经被丢了（界面当时已经算它失败了），要重跑。
        m_timedOutId = -1;
        emit bridgeError(QStringLiteral("上一个超时的任务在桥里跑完了，"
                                        "结果已丢弃，现在可以重新点了。"));
        return;
    }
    if (id != m_pendingId) {
        return;  // 不是当前等的那条回包，忽略。
    }
    m_pendingId = -1;
    m_timeoutTimer.stop();
    // 长任务的回包到了：先解开导航锁，再把结果发给等它的页面。
    // 顺序别反——页面 setBusy(false) 之后用户立刻就能点别的页，
    // 锁必须已经解开了。
    clearTaskRunning();
    const bool ok = obj.value(QStringLiteral("ok")).toBool(false);
    emit requestFinished(id, ok,
                         ok ? obj.value(QStringLiteral("result")).toObject()
                            : obj.value(QStringLiteral("error")).toObject());
}

void MatteboxBridgeClient::failPending(const QString &message) {
    // 超时 / 桥退出 / stop() 都走这里：等的那次请求算失败了，
    // 长任务状态必须一起清掉，不然导航锁永远解不开。
    // （短请求本来就没置过任务状态，清掉是空操作。）
    clearTaskRunning();
    if (m_pendingId == -1) {
        return;
    }
    const int id = m_pendingId;
    m_pendingId = -1;
    m_timeoutTimer.stop();
    QJsonObject error;
    error[QStringLiteral("code")] = QStringLiteral("BRIDGE_GONE");
    error[QStringLiteral("message")] = message;
    emit requestFinished(id, false, error);
}

void MatteboxBridgeClient::onRequestTimeout() {
    // 超时只算这一次请求失败，不杀桥进程。
    // 以前报错里写死“30 秒”，但跟踪/抠像的超时是 10 分钟/60 分钟，
    // 写错秒数会误导用户。按这次实际的 timeoutMs 写。
    // B15：记下这个超时的 id——桥还在跑它，见头文件 m_timedOutId 的说明。
    m_timedOutId = m_pendingId;
    failPending(QStringLiteral("这次请求 %1 秒没回，算失败了（桥还在跑）。")
                    .arg(m_pendingTimeoutMs / 1000));
}

void MatteboxBridgeClient::onProcessFinished(int exitCode,
                                             QProcess::ExitStatus status) {
    Q_UNUSED(exitCode)
    Q_UNUSED(status)
    failPending(QStringLiteral("Python 桥退出了"));
    if (m_stopping) {
        return;
    }
    if (m_restarts < 1) {
        ++m_restarts;
        if (start()) {
            emit bridgeError(QStringLiteral("Python 桥刚才意外退出了，已经重起了一次。"));
            return;
        }
    }
    emit bridgeError(QStringLiteral("Python 桥退出了，而且重起也没起来。AI 功能暂"
                                    "时用不了，导入/导出/模板演示照常用。"));
}

void MatteboxBridgeClient::onProcessError(QProcess::ProcessError error) {
    if (m_stopping) {
        return;
    }
    if (error == QProcess::FailedToStart) {
        emit bridgeError(QStringLiteral("Python 桥起不来：找不到 Python 启动程序。"));
    }
}
