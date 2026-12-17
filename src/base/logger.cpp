// SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "logger.h"
// #include "dtkcore_global.h"
// #include "qglobal.h"
#include "ddlog.h"
#include <QLoggingCategory>
#include <QObject>
#include <QTimer>

#include <DConfig>
#include <QFile>

DCORE_USE_NAMESPACE

// 最近一次应用的日志规则，供 reapplyRules() 恢复使用
static QString s_lastRules;

void MLogger::reapplyRules()
{
    if (s_lastRules.isEmpty())
        return;
    QLoggingCategory::setFilterRules(s_lastRules);
}

MLogger::MLogger(QObject *parent)
    : QObject(parent), m_rules(""), m_envRules(""), m_config(nullptr)
{
    QByteArray logRules = qgetenv("QT_LOGGING_RULES");
    // qunsetenv 之前一定不要有任何日志打印，否则取消环境变量设置不会生效
    qunsetenv("QT_LOGGING_RULES");
    qCDebug(app) << "QT_LOGGING_RULES unset";

    // 记录环境变量中的规则作为基线：运行期 DConfig 切换时需重新合并，
    // 否则 setRules 用 DConfig 新值整体替换会把环境规则丢掉
    m_envRules = logRules;
    m_rules = logRules;
    qCDebug(app) << "Initial rules set from environment:" << m_rules;

    // set dconfig
    qCDebug(app) << "Creating DConfig instance";
    m_config = DConfig::create("org.deepin.manual", "org.deepin.dman");
    if (m_config) {
        logRules = m_config->value("log_rules").toByteArray();
        qCDebug(app) << "DConfig log_rules value:" << logRules;
        appendRules(logRules);
        setRules(m_rules);

        // watch dconfig
        qCDebug(app) << "Connecting DConfig valueChanged signal";
        connect(m_config, &DConfig::valueChanged, this, [this](const QString &key) {
            qCDebug(app) << "value changed:" << key;
            if (key == "log_rules") {
                // 从环境规则基线重新合并最新 DConfig 值，保证环境规则不丢失
                m_rules = m_envRules;
                appendRules(m_config->value(key).toByteArray());
                setRules(m_rules);
            }
        });
    } else {
        qCWarning(app) << "Create DConfig failed, fallback to environment rules only";
        setRules(m_rules);
    }

    // 日志规则守卫（历史遗留：QtWebEngine 时代引入，保留防御）：
    // 导致 dmanHelper 运行期的分类日志过滤失效，这里周期性恢复规则。
    // 注意：MLogger 可能在 QCoreApplication 构造之前创建（静态对象），
    // 定时器需延迟到事件循环启动后再 start，否则不会真正注册到事件调度器
    m_rulesGuard = new QTimer(this);
    m_rulesGuard->setInterval(5000);
    connect(m_rulesGuard, &QTimer::timeout, this, []() {
        MLogger::reapplyRules();
    });
    QMetaObject::invokeMethod(m_rulesGuard, QOverload<>::of(&QTimer::start), Qt::QueuedConnection);
}

MLogger::~MLogger()
{
    if (m_config)
        m_config->deleteLater();
}

void MLogger::initLogger()
{
    qCDebug(app) << "Initializing logger configuration";
    // set log format and register console and file appenders
    const QString logFormat = "%{time}{yy-MM-ddTHH:mm:ss.zzz} [%{type:-7}] [%{category}] <%{function}:%{line}> %{message}";
    qCDebug(app) << "Setting log format:" << logFormat;
    DLogManager::setLogFormat(logFormat);

    // WPE 迁移注记：journal appender 与主程序业务链组合会导致 posted events
    // （QTimer::singleShot(0)/QueuedConnection）不再派发，程序假死；dmanHelper
    // 未注册 journal 一切正常，故主程序跳过 journal appender，日志走文件+控制台。
    // DLogManager::registerJournalAppender();
    DLogManager::registerFileAppender();

#ifdef QT_DEBUG
    DLogManager::registerConsoleAppender();
#endif

    qCDebug(app) << "Logger initialization completed";
}

void MLogger::setRules(const QString &rules)
{
    qCDebug(app) << "Setting logging rules, original rules:" << rules;
    auto tmpRules = rules;
    m_rules = tmpRules.replace(";", "\n");
    qCDebug(app) << "Processed rules:" << m_rules;
    QLoggingCategory::setFilterRules(m_rules);
    s_lastRules = m_rules;
    qCDebug(app) << "Logging rules applied successfully";
}

void MLogger::appendRules(const QString &rules)
{
    qCDebug(app) << "Appending logging rules, new rules:" << rules;
    QString tmpRules = rules;
    tmpRules = tmpRules.replace(";", "\n");
    qCDebug(app) << "Processed new rules:" << tmpRules;
    
    auto tmplist = tmpRules.split('\n');
    qCDebug(app) << "Existing rules:" << m_rules;

    for (int i = 0; i < tmplist.count(); i++) {
        if (m_rules.contains(tmplist.at(i))) {
            qCDebug(app) << "Rule already exists, skipping:" << tmplist.at(i);
            tmplist.removeAt(i);
            i--;
        }
    }

    if (tmplist.isEmpty()) {
        qCDebug(app) << "No new rules to append";
        return;
    }

    qCDebug(app) << "New rules to append:" << tmplist;
    m_rules.isEmpty() ? m_rules = tmplist.join("\n")
                      : m_rules += "\n" + tmplist.join("\n");

    qCDebug(app) << "Final rules after append:" << m_rules;
}
