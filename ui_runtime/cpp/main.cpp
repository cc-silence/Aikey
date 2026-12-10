// MatteBox Phase 1：程序入口（C++ 界面）。
//
// 替代模板的 main.cpp（那个是文件浏览器演示的入口）。这里只做 MatteBox 需要的事：
//   1. RuntimePaths 初始化（配置/状态/日志目录归它管）；
//   2. 模板 Theme / ScrollStyle 初始化（亮/暗主题、缩放、滚动条都走模板）；
//   3. 启动 Python 业务桥（MatteboxBridgeClient，QProcess + NDJSON）；
//   4. 建 MatteBoxMainWindow（左侧导航 6 页），显示已保存的窗口状态。
// 模板的辅助子进程入口（--file-shell-host、--mime-classifier-host 等）
// 是文件浏览器演示用的，MatteBox 不用，这里不保留。
// 托盘、自身更新是 Phase 2 的事，不在这里假装接通。

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QStandardPaths>
#include <memory>

#include "generated_application_info.h"
#include "runtime/application_behavior.h"
#include "runtime/application_identity.h"
#include "runtime/performance_policy.h"
#include "runtime/runtime_log.h"
#include "runtime/runtime_paths.h"
#include "ui/theme/application_branding.h"
#include "ui/theme/localized_text.h"
#include "ui/theme/theme.h"
#include "ui/theme/theme_appearance.h"
#include "ui/controls/scroll_style.h"
#include "ui/windows/mattebox_main_window.h"
#include "runtime/mattebox_bridge_client.h"

namespace {

// 找 Python 桥的启动程序（按优先顺序）：
//   1. 环境变量 MATTEBOX_PYTHON_EXE（开发调试用，填 pythonw.exe 或 python3 的完整路径）；
//   2. 打包模式：MatteBox.exe 旁边的 runtime/common/python.exe（公用环境）；
//   3. 系统里的 python3 / python。
// 找不到时返回空字符串，main() 会弹明确提示，不静默。
QString resolveBridgeExecutable(const QString &appDir) {
    const QString override =
        qEnvironmentVariable("MATTEBOX_PYTHON_EXE", QString());
    if (!override.isEmpty()) {
        const QString found = QStandardPaths::findExecutable(override);
        if (!found.isEmpty()) {
            return found;
        }
        return override;
    }
    const QStringList candidates = {
        QDir(appDir).filePath(QStringLiteral("runtime/common/python.exe")),
        QDir(appDir).filePath(QStringLiteral("runtime/common/python/python.exe")),
        QDir(appDir).filePath(QStringLiteral("runtime/common/bin/python3")),
    };
    for (const QString &candidate : candidates) {
        if (QFileInfo::exists(candidate)) {
            return candidate;
        }
    }
    const QString systemPython = QStandardPaths::findExecutable(QStringLiteral("python3"));
    if (!systemPython.isEmpty()) {
        return systemPython;
    }
    return QStandardPaths::findExecutable(QStringLiteral("python"));
}

}  // namespace

int main(int argc, char **argv) {
    ApplicationIdentity::initializeProcess();
    QApplication app(argc, argv);

    const auto product = QString::fromLatin1(ApplicationInfo::product);
    app.setOrganizationName(product);
    app.setApplicationName(product);
    app.setApplicationVersion(QString::fromLatin1(ApplicationInfo::version));

    ApplicationBranding::initialize();
    UiText::initialize(app);

    QString pathError;
    if (!RuntimePaths::initialize(QString(), true, &pathError)) {
        QMessageBox::critical(nullptr, product, pathError);
        return 1;
    }
    if (app.arguments().contains("--initialize-user-data")) {
        return 0;
    }
    if (!RuntimeLog::initialize(RuntimePaths::logDirectory())) {
        qWarning("Cannot open runtime log in user config; continuing");
    }

    const QString appDir = QCoreApplication::applicationDirPath();
    const QString bridgeExecutable = resolveBridgeExecutable(appDir);
    auto bridge =
        std::make_unique<MatteboxBridgeClient>(appDir, bridgeExecutable);
    if (bridgeExecutable.isEmpty()) {
        QMessageBox::warning(
            nullptr, product,
            QStringLiteral("找不到 Python：程序旁边没有 runtime/common "
                           "里的 Python，系统里也找不到 Python（python3 / python）。\n"
                           "界面还能打开，但粗选、抠像、精修这些 AI 功能用不了；"
                           "导入、导出、模板演示照常用。"));
    } else if (!bridge->start()) {
        QMessageBox::warning(nullptr, product,
                            QStringLiteral("Python 业务桥没有启动，粗选、抠像、精修"
                                           "这些功能暂时用不了（见桥日志）。"));
    }

    ScrollStyle::install();
    Theme::initializePreferences();
    // 默认深色：参考图是深色界面；用户以前没选过主题才设 dark，
    // 选过浅色的就保留他的选择，不覆盖。
    {
        auto settings = RuntimePaths::settings();
        if (!settings.contains(QStringLiteral("theme/mode"))) {
            settings.setValue(QStringLiteral("theme/mode"), QStringLiteral("dark"));
            settings.sync();
        }
    }
    ThemeAppearance::instance()->initialize();
    Theme::applyApplicationDefaults();

    MatteBoxMainWindow window(bridge.get());
    window.restoreNavigation();
    window.setStateKey("main");
    window.showSavedState();
    PerformancePolicy::instance()->start();
    if (window.isVisible()) {
        PerformancePolicy::instance()->afterFrame(&window, "startup-settled");
    }
    return app.exec();
}
