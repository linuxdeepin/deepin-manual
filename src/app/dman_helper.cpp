// SPDX-FileCopyrightText: 2022-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "controller/helpermanager.h"
#include "dbus/dbus_consts.h"
#include "dbus/manual_search_adapter.h"
#include "dbus/manual_search_proxy.h"
#include "dbus/dmanwatcher.h"

#include <DLog>
#include "base/utils.h"
#include "base/logger.h"
#include <QLoggingCategory>
#include <QApplication>
#include <QDebug>
#include <QOpenGLContext>
#include <QSurfaceFormat>

// main() 内有局部对象 app（QApplication），与 ddlog.h 的分类变量 app 同名冲突，
// 此处单独声明同分类名（org.deepin.manual）的分类变量
Q_LOGGING_CATEGORY(dmanApp, "org.deepin.manual")

int main(int argc, char **argv)
{
    // 日志处理要放在app之前，否则QApplication内部可能进行了日志打印，导致环境变量设置不生效
    // 注意：MLogger 实例必须常驻（static），若用临时对象，析构时会断开 DConfig valueChanged
    // 连接，导致调试模式运行中动态切换日志级别不生效
    static MLogger logger;

    // WPE WebKit：X11 会话下 WPEQtView 需要 EGL 平台集成，
    // 必须在 QApplication 构造前设置（尊重用户已设值；Wayland 跳过）
    if (!qEnvironmentVariableIsSet("QT_XCB_GL_INTEGRATION")
        && qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY")) {
        qputenv("QT_XCB_GL_INTEGRATION", "xcb_egl");
    }

    QApplication app(argc, argv);

    qputenv("DXCB_FAKE_PLATFORM_NAME_XCB", "true");
    qCDebug(dmanApp) << "Set DXCB_FAKE_PLATFORM_NAME_XCB=true";

    // 增加路径以搜索主机应用和玲珑应用中的帮助手册
    if (qEnvironmentVariableIsSet("LINGLONG_APPID")) {
        qCDebug(dmanApp) << "Running in Linglong container environment";
        QByteArray paths = qgetenv("XDG_DATA_DIRS");
        qCDebug(dmanApp) << "Original XDG_DATA_DIRS:" << paths;
        paths.append(":/run/host/rootfs/usr/share:/run/host/rootfs/var/lib/linglong/entries/share");
        qputenv("XDG_DATA_DIRS", paths);
    }
    qCDebug(dmanApp) << "XDG_DATA_DIRS set to:" << qgetenv("XDG_DATA_DIRS");

    // 后端服务dmanHelper自检，若前端dman应用不存在，则后端dmanHelper退出
    DManWatcher watcher;
    ManualSearchProxy search_obj;
    ManualSearchAdapter adapter(&search_obj);

    QString logPath = Dtk::Core::DLogManager::getlogFilePath();
    qCDebug(dmanApp) << "Log file path:" << logPath;

    qCDebug(dmanApp) << "Initializing OpenGL context";
    QOpenGLContext ctx;
    QSurfaceFormat fmt;
    fmt.setRenderableType(QSurfaceFormat::OpenGL);
    qCDebug(dmanApp) << "Setting OpenGL renderable type";
    ctx.setFormat(fmt);
    qCDebug(dmanApp) << "Creating OpenGL context";
    ctx.create();
    if (!ctx.isValid()) {
        qCWarning(dmanApp) << "OpenGL context invalid, fallback to OpenGLES";
        fmt.setRenderableType(QSurfaceFormat::OpenGLES);
        qCDebug(dmanApp) << "OpenGLES format set, profile:" << fmt.profile();
    } else {
        qCDebug(dmanApp) << "OpenGL context created successfully";
    }
    fmt.setDefaultFormat(fmt);
    fmt.setProfile(QSurfaceFormat::CoreProfile);

    Dtk::Core::DLogManager::registerFileAppender();
    Dtk::Core::DLogManager::registerConsoleAppender();

    qCInfo(dmanApp) << "Starting DBus service registration";
    QDBusConnection conn = QDBusConnection::sessionBus();
    if (!conn.registerService(kManualSearchService)
            || !conn.registerObject(kManualSearchIface, &search_obj)) {
        qCCritical(dmanApp) << "dmanHelper failed to register dbus service";
        return -1;
    } else {
        qCDebug(dmanApp) << "dmanHelper register dbus service success!";
    }
    qCInfo(dmanApp) << "Successfully registered DBus service:" << kManualSearchService
           << "and object path:" << kManualSearchIface;

    helperManager obj;

    int ret = app.exec();
    qCInfo(dmanApp) << "dmanHelper exiting with code:" << ret;
    return ret;
}
