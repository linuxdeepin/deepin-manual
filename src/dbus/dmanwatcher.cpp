// SPDX-FileCopyrightText: 2023-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "dmanwatcher.h"
#include "base/ddlog.h"

#include <QDir>
#include <QFile>
#include <QCoreApplication>
#include <QDebug>

DManWatcher::DManWatcher():m_Timer(new QTimer (this))
{
    qCDebug(app) << "DManWatcher initialized, starting timer";
    connect(m_Timer,&QTimer::timeout,this,&DManWatcher::onTimeOut);
    m_Timer->start(5000);
    qCDebug(app) << "Timer started with interval:" << m_Timer->interval() << "ms";
}

/**
 * @brief 定时监控客户端
 */
void DManWatcher::onTimeOut()
{
    // 直接扫描 /proc/<pid>/comm 判断客户端是否存活：
    // 旧实现用 "ps aux | grep -w dman$"，当 dman 带参数启动
    // （desktop 的 Exec=dman %u）时命令行不以 dman 结尾，会误判为已退出。
    const QStringList entries = QDir(QStringLiteral("/proc"))
                                    .entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &entry : entries) {
        bool isPid = false;
        entry.toInt(&isPid);
        if (!isPid)
            continue;
        QFile comm(QStringLiteral("/proc/%1/comm").arg(entry));
        if (comm.open(QIODevice::ReadOnly)
                && comm.readAll().trimmed() == QLatin1String("dman")) {
            return;
        }
    }
    qCWarning(app) << "dman process not found, exiting application";
    QCoreApplication::exit(0);
}
