// SPDX-FileCopyrightText: 2022 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "base/consts.h"
#include "controller/argument_parser.h"
#include "controller/window_manager.h"
#include "environments.h"
#include "resources/themes/images.h"
#include "controller/shellobj.h"
#include "base/utils.h"
#include "base/eventlogutils.h"
#include "base/logger.h"

#include <DApplication>
#include <DPlatformWindowHandle>
#include <DLog>
#include <QLoggingCategory>

#include <QDBusConnection>
#include <QIcon>
#include <QSurfaceFormat>

DWIDGET_USE_NAMESPACE

// main() 内有局部对象 app（DApplication），与 ddlog.h 的分类变量 app 同名冲突，
// 此处单独声明同分类名（org.deepin.manual）的分类变量
Q_LOGGING_CATEGORY(dmanApp, "org.deepin.manual")

// Environment variable names
static const char ENV_LINGLONG_APPID[] = "LINGLONG_APPID";
static const char ENV_XDG_DATA_DIRS[] = "XDG_DATA_DIRS";

// Linglong extra paths for XDG_DATA_DIRS
// Use QStringLiteral to avoid runtime UTF-8 conversion for better startup performance
static const QStringList LINGLONG_EXTRA_PATHS = {
    QStringLiteral("/run/host/rootfs/usr/share"),
    QStringLiteral("/run/host/rootfs/var/lib/linglong/entries/share"),
    QStringLiteral("/run/host/rootfs/var/lib/linglong/entries/apps/share")
};

int main(int argc, char **argv)
{
    // WPE 迁移注记：MLogger（内含 DConfig::create）必须在 QApplication/DApplication
    // 之后创建。此前放在 app 之前（QtWebEngine 时代为使环境变量规则先于引擎生效），
    // 实测会导致 app 构造后创建对象的 queued 事件/QTimer 全部不派发（DIAG 验证），
    // 主窗口 initWeb 的 singleShot(0) 回调永远不执行，程序假死。

    QDateTime time;

    QString currentDesktop = qgetenv("XDG_CURRENT_DESKTOP");
    if (!currentDesktop.toLower().startsWith("deepin")) {
        qCDebug(dmanApp) << "Setting XDG_CURRENT_DESKTOP to Deepin (was:" << currentDesktop << ")";
        setenv("XDG_CURRENT_DESKTOP", "Deepin", 1);
    }
    // 实验二分：DXCB_FAKE 移到 app 之后（dmanHelper 成功形态）

    qputenv("DTK_USE_SEMAPHORE_SINGLEINSTANCE", "1");
    qCDebug(dmanApp) << "Set DTK_USE_SEMAPHORE_SINGLEINSTANCE=1";

    // WPE WebKit：X11 会话下 WPEQtView 需要 EGL 平台集成，
    // 必须在 QGuiApplication 构造前设置（尊重用户已设值；Wayland 跳过）
    if (!qEnvironmentVariableIsSet("QT_XCB_GL_INTEGRATION")
        && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        qputenv("QT_XCB_GL_INTEGRATION", "xcb_egl");
        qCDebug(dmanApp) << "Set QT_XCB_GL_INTEGRATION=xcb_egl for WPE";
    }

    qputenv("DTK_FORCE_RASTER_WIDGETS", "FALSE");
    //    Dtk::Widget::DApplication::loadDXcbPlugin();

    bool isWayland = Utils::judgeWayLand();
    if (isWayland) {
        qCDebug(dmanApp) << "Wayland environment detected";
        qputenv("_d_disableDBusFileDialog", "true");
        setenv("PULSE_PROP_media.role", "video", 1);
        QSurfaceFormat format;
        format.setRenderableType(QSurfaceFormat::OpenGLES);
        format.setDefaultFormat(format);
    }

    // 增加路径以搜索主机应用和玲珑应用中的帮助手册
    bool isLinglong = qEnvironmentVariableIsSet(ENV_LINGLONG_APPID);
    if (isLinglong) {
        qCInfo(dmanApp) << "Linglong environment detected";

        QByteArray rawEnv = qgetenv(ENV_XDG_DATA_DIRS);
        QStringList pathList;

        if (!rawEnv.isEmpty()) {
            QString paths = QString::fromUtf8(rawEnv);
            // Discard original value if invalid UTF-8 detected to prevent parsing errors
            if (paths.toUtf8() != rawEnv) {
                qCWarning(dmanApp) << "XDG_DATA_DIRS contains invalid UTF-8 characters, using default paths.";
            } else {
                pathList = paths.split(':', Qt::SkipEmptyParts);
            }
        }

        // Avoid duplicate paths
        for (const QString &extraPath : LINGLONG_EXTRA_PATHS) {
            if (!pathList.contains(extraPath)) {
                pathList.append(extraPath);
            }
        }

        if (!pathList.isEmpty()) {
            qputenv(ENV_XDG_DATA_DIRS, pathList.join(':').toUtf8());
        }
    }

    qCInfo(dmanApp) << "Creating DApplication instance";
    Dtk::Widget::DApplication app(argc, argv);
    // WPE 迁移注记：MLogger（内含 DConfig::create）与 DXCB_FAKE_PLATFORM_NAME_XCB
    // 均须在 DApplication 构造之后创建/设置。旧代码（QtWebEngine 时代为使日志规则
    // 先于引擎生效）放在 app 之前，实测会令 app 构造后创建对象的 queued 事件/
    // QTimer 全部不派发，主窗口 initWebWindow 的 singleShot(0) 回调永不执行，
    // 程序假死（dmanHelper 对照验证）。
    static MLogger logger;
    qputenv("DXCB_FAKE_PLATFORM_NAME_XCB", "true");
    qCDebug(dmanApp) << "MLogger initialized";
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const QString platform = QGuiApplication::platformName();
    Q_UNUSED(platform)
#endif
    if (!DPlatformWindowHandle::pluginVersion().isEmpty()) {
        app.setAttribute(Qt::AA_DontCreateNativeWidgetSiblings, true);
    }

    //设置窗口属性
    app.setAttribute(Qt::AA_UseHighDpiPixmaps, true);
    app.setWindowIcon(QIcon::fromTheme("deepin-manual"));
    app.setProductIcon(QIcon::fromTheme("deepin-manual"));
    app.setOrganizationName("deepin");
    app.setOrganizationDomain("deepin.org");
    app.setApplicationVersion(VERSION);
    app.setApplicationName(kAppName);
    app.setDesktopFileName("deepin-manual.desktop");
    app.loadTranslator();
    app.setApplicationDisplayName(QObject::tr("Manual"));
    app.setApplicationDescription(QObject::tr(
                                      "Manual is designed to help users learn the operating system and its applications,"
                                      " providing specific instructions and function descriptions."));
    app.setApplicationAcknowledgementPage("https://www.deepin.org/acknowledgments/deepin-manual/");

    ArgumentParser argument_parser(&app);
    WindowManager window_manager;
    //绑定参数解析 信号与槽
    QObject::connect(&argument_parser, &ArgumentParser::openManualWithSearchRequested,
                     &window_manager, &WindowManager::openManualWithSearch);
    QObject::connect(&argument_parser, &ArgumentParser::openManualRequested,
                     &window_manager, &WindowManager::openManual);

    //解析启动参数
    if (!argument_parser.parseArguments()) {
        qCWarning(dmanApp) << "Failed to parse command line arguments";
        //解析参数失败，１００ｍｓ退出进程
        QTimer::singleShot(100, [&]() { app.quit(); });
        return app.exec();
    }
    argument_parser.openManualsDelay();
    // init logger format
    MLogger::initLogger();

    //埋点记录启动数据
    QJsonObject objStartEvent{
        {"tid", Eventlogutils::StartUp},
        {"version", VERSION},
        {"mode", 1},
    };
    Eventlogutils::GetInstance()->writeLogs(objStartEvent);
    // fix error for cutelogger
    // No appenders associated with category js
    // 日志相关
    auto category = "js";
    auto fileAppender =
        new Dtk::Core::RollingFileAppender(Dtk::Core::DLogManager::getlogFilePath());
    qCInfo(dmanApp) << Dtk::Core::DLogManager::getlogFilePath() << fileAppender->datePatternString();
    static Dtk::Core::Logger customLoggerInstance(category);
    customLoggerInstance.logToGlobalInstance(category, true);
    customLoggerInstance.registerAppender(fileAppender);

    return app.exec();
}
