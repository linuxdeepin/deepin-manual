// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// wpewebview.cpp — WPE WebKit 网页视图实现（Qt WebEngine 的平替）
//
// 结构：QWidget + QQuickView（Qt Quick 窗口）+ WPEQtView（libqtwpe 的
// QQuickItem，内嵌 WebKitWebView）+ createWindowContainer。
//
// 重要：WPEQtView.h 内部会展开 glib/gio 头，其结构体字段名 signals 与
// Qt 的 #define signals 宏冲突 —— 本文件必须把 WPE 头放在所有 Qt 头之前
// include（glib 先完整展开，Qt 宏不再作用于已完成的 C 头文件）。

#include <gio/gio.h>
#include <wpe/WPEQtView.h>
#include <wpe/WPEQtViewLoadRequest.h>
#include <wpe/WPEView.h>
#include <wpe/WPEToplevel.h>

#include "wpewebchanneltransport.h"
#include "wpewebview.h"

#include <QCoreApplication>
#include <QEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QMouseEvent>
#include <QQuickView>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebChannel>

Q_LOGGING_CATEGORY(wpeViewLog, "wpe.view")

namespace {

// 页面选中文本探测脚本（WPE 无选中变化信号，容器鼠标释放后轮询）
const char *const kSelectionProbe =
        "JSON.stringify({s:(window.getSelection ? window.getSelection().toString() : '')})";

QString selectedTextFromVariant(const QVariant &v)
{
    const QString json = v.toString();
    if (json.isEmpty() || json == QLatin1String("null")) {
        return QString();
    }
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isObject()) {
        return QString();
    }
    return doc.object().value(QStringLiteral("s")).toString();
}

}  // namespace

//////////////////////////////////////////////////////////////////////////////
// WpeWebPage
//////////////////////////////////////////////////////////////////////////////

WpeWebPage::WpeWebPage(QObject *parent)
    : QObject(parent)
{
    setObjectName("WpeWebPage");
}

void WpeWebPage::runJavaScript(const QString &script,
                               const std::function<void(const QVariant &)> &callback)
{
    if (m_transport) {
        m_transport->evaluateScriptWithCallback(script, callback);
        return;
    }
    // 传输层未就绪：交由 WpeWebView 兜底转发（引擎未挂载则丢弃）
    Q_UNUSED(callback)
    Q_EMIT runJsRequested(script);
}

void WpeWebPage::setWebChannel(QWebChannel *channel)
{
    // QWebChannel 的 connectTo 由 WpeWebView 在传输层就绪后统一执行
    m_channel = channel;
}

void WpeWebPage::setBackgroundColor(const QColor &color)
{
    m_background = color;
    if (m_transport && color.isValid()) {
        m_transport->setBackgroundColor(color);
    }
}

void WpeWebPage::setTransport(WpeWebChannelTransport *transport)
{
    m_transport = transport;
}

//////////////////////////////////////////////////////////////////////////////
// WpeWebView
//////////////////////////////////////////////////////////////////////////////

WpeWebView::WpeWebView(QWidget *parent)
    : QWidget(parent)
{
    // 仅创建逻辑页面；QQuickView/WPE 引擎惰性创建于首次 load()/setHtml()，
    // 保证测试环境（无显示/无 WPE）可安全实例化
    m_page = new WpeWebPage(this);
    connect(m_page, &WpeWebPage::runJsRequested, this, [this](const QString &script) {
        // 兜底转发：引擎已挂载但传输层未就绪时走 WPEQtView 直发。
        // webView 尚未创建时直接丢弃，避免 WPEQtView 把空指针传给 WebKit
        // 触发 WEBKIT_IS_WEB_VIEW 断言。
        if (m_wpeView && m_wpeView->webView()) {
            m_wpeView->runJavaScript(script);
        }
    });
}

WpeWebView::~WpeWebView()
{
    m_transport = nullptr;
    if (m_quick) {
        // 窗口容器（子 widget）销毁时负责释放 QQuickView
        m_quick->close();
        m_quick = nullptr;
    }
}

void WpeWebView::load(const QUrl &url)
{
    m_url = url;
    m_pendingHtml.clear();
    ensureWpeReady();
    if (m_transportReady) {
        m_wpeView->setUrl(url);
    }
    // 引擎/传输层未就绪：m_url 即挂起请求，onWebViewCreated 后统一派发
}

void WpeWebView::setHtml(const QString &html, const QUrl &baseUrl)
{
    m_pendingHtml = html;
    m_pendingHtmlBase = baseUrl;
    ensureWpeReady();
    if (m_transportReady) {
        m_wpeView->loadHtml(html, baseUrl);
        m_pendingHtml.clear();
    }
}

void WpeWebView::setWebChannel(QWebChannel *channel)
{
    m_channel = channel;
    if (m_transport && channel && !m_channelConnected) {
        channel->connectTo(m_transport);
        m_channelConnected = true;
    }
}

void WpeWebView::stop()
{
    if (m_wpeView) {
        m_wpeView->stop();
    }
}

void WpeWebView::reload()
{
    if (m_wpeView) {
        m_wpeView->reload();
    }
}

void WpeWebView::keyPressEvent(QKeyEvent *event)
{
    // 键盘事件转发给 Quick 场景内的 WPEQtView 项（页面滚动/焦点导航）
    if (m_wpeView) {
        QCoreApplication::sendEvent(m_wpeView, event);
        if (event->isAccepted()) {
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

void WpeWebView::keyReleaseEvent(QKeyEvent *event)
{
    if (m_wpeView) {
        QCoreApplication::sendEvent(m_wpeView, event);
        if (event->isAccepted()) {
            return;
        }
    }
    QWidget::keyReleaseEvent(event);
}

bool WpeWebView::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_container && event) {
        switch (event->type()) {
        case QEvent::MouseButtonRelease:
            // WPE 无选中变化信号：鼠标释放后延迟探测页面选中文本
            QTimer::singleShot(50, this, &WpeWebView::probeSelectedText);
            break;
        case QEvent::FocusIn:
            // 宿主 widget 焦点同步给 Quick 场景内的 WPEQtView 项
            if (m_wpeView) {
                m_wpeView->forceActiveFocus();
            }
            break;
        case QEvent::Resize:
            // 布局完成/窗口缩放后同步 Quick 项尺寸（初始几何可能为 0 高）
            if (m_wpeView) {
                const QSize sz = m_container->size();
                m_wpeView->setSize(QSizeF(qMax(1, sz.width()), qMax(1, sz.height())));
            }
            break;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void WpeWebView::ensureWpeReady()
{
    if (m_ok) {
        return;
    }
    m_ok = true;

    qCDebug(wpeViewLog) << "creating WPE quick view";

    // 无源 QQuickView：仅作 WPEQtView 的 Quick 场景宿主（不加载任何 .qml）。
    // 顺序与 mail 已验证实现一致：先建 Quick 窗口与容器，再实例化 WPEQtView，
    // 否则 WPEQtView 在容器接管前拿到的几何是无效值，updatePaintNode 不触发，
    // WebKitWebView 永不创建（webViewCreated 不发射 → 传输层不 attach → 死锁）。
    m_quick = new QQuickView;
    m_quick->setResizeMode(QQuickView::SizeRootObjectToView);

    m_container = QWidget::createWindowContainer(m_quick, this);
    m_container->setFocusPolicy(Qt::StrongFocus);
    m_container->setMinimumSize(1, 1);
    m_container->installEventFilter(this);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_container);
    setLayout(layout);

    m_wpeView = new WPEQtView(m_quick->contentItem());
    m_wpeView->setX(0);
    m_wpeView->setY(0);
    // 宿主此刻可能尚未完成布局（高度可能为 0），WPEQtView 会拒绝无效尺寸；
    // 后续由容器 Resize 事件与 width/heightChanged 同步真实尺寸。
    m_wpeView->setSize(QSizeF(qMax(1, m_quick->width()), qMax(1, m_quick->height())));

    // WPEQtView 仅在 windowChanged 时自行调用 configureWindow()（该函数负责设置
    // 窗口 surface 类型并挂接 sceneGraphInitialized → createWebView）。本项创建时
    // 父 contentItem 已位于窗口内，不会再收到 windowChanged，须显式触发一次，
    // 否则 WebKitWebView 永远不会创建（webViewCreated 不发射 → 传输层不 attach）。
    QMetaObject::invokeMethod(m_wpeView, "configureWindow", Qt::DirectConnection);

    // 兜底：sceneGraphInitialized 可能早于上述挂接，或排队的 createWebView 未派发
    // （实测发生过）。场景图就绪后若 WebKitWebView 仍为空，主动按名字投递私有槽。
    connect(m_quick, &QQuickWindow::sceneGraphInitialized, this, [this]() {
        QMetaObject::invokeMethod(this, [this]() {
            if (m_wpeView && !m_wpeView->webView()) {
                QMetaObject::invokeMethod(m_wpeView, "createWebView", Qt::QueuedConnection);
            }
        }, Qt::QueuedConnection);
    });
    // 宿主窗口尺寸同步给 WPEQtView 项
    connect(m_quick, &QQuickView::widthChanged, this, [this](int w) {
        if (m_wpeView) {
            m_wpeView->setWidth(w);
        }
    });
    connect(m_quick, &QQuickView::heightChanged, this, [this](int h) {
        if (m_wpeView) {
            m_wpeView->setHeight(h);
        }
    });

    connect(m_wpeView, &WPEQtView::urlChanged, this, [this]() {
        m_url = m_wpeView->url();
        Q_EMIT urlChanged(m_url);
    });
    connect(m_wpeView, &WPEQtView::titleChanged, this, [this]() {
        Q_EMIT titleChanged(m_wpeView->title());
    });
    connect(m_wpeView, &WPEQtView::loadProgressChanged, this, [this]() {
        Q_EMIT loadProgress(m_wpeView->loadProgress());
    });
    connect(m_wpeView, &WPEQtView::loadingChanged, this, [this](WPEQtViewLoadRequest *request) {
        if (!request) {
            return;
        }
        const WPEQtView::LoadStatus status = request->status();
        if (status == WPEQtView::LoadSucceededStatus || status == WPEQtView::LoadFailedStatus) {
            const bool ok = status == WPEQtView::LoadSucceededStatus;
            qCDebug(wpeViewLog) << "load finished:" << ok << request->errorString();
            Q_EMIT loadFinished(ok);
            if (ok) {
                QTimer::singleShot(80, this, &WpeWebView::probeSelectedText);
            }
        }
    });

    // WebKitWebView 创建完成（可能晚于本函数返回）：attach 传输层
    connect(m_wpeView, &WPEQtView::webViewCreated, this, &WpeWebView::onWebViewCreated,
            Qt::QueuedConnection);

    qCDebug(wpeViewLog) << "WPE quick view ready";
}

void WpeWebView::onWebViewCreated()
{
    if (!m_wpeView || m_transport) {
        return;
    }

    qCDebug(wpeViewLog) << "webview created, attaching transport";

    m_transport = new WpeWebChannelTransport(this);
    m_transport->attach(reinterpret_cast<qulonglong>(m_wpeView->webView()));
    m_page->setTransport(m_transport);

    // 垫片选区上报 → 缓存 + selectionChanged（web_window 右键复制依赖）
    connect(m_transport, &WpeWebChannelTransport::selectionTextReceived,
            this, &WpeWebView::onSelectionTextReceived);

    // 业务侧通过 page()->setWebChannel() 下发通道，视图侧需回取
    QWebChannel *channel = m_channel ? m_channel : m_page->webChannel();
    if (channel && !m_channelConnected) {
        channel->connectTo(m_transport);
        m_channel = channel;
        m_channelConnected = true;
    }

    // attach 前已缓存的主题背景色此时下发
    if (m_page->backgroundColor().isValid()) {
        m_transport->setBackgroundColor(m_page->backgroundColor());
    }

    m_transportReady = true;
    // 下一拍派发挂起加载（保证垫片与通道注册在本拍内全部完成）
    QTimer::singleShot(0, this, &WpeWebView::dispatchPendingLoad);
}

void WpeWebView::dispatchPendingLoad()
{
    if (!m_transport || !m_transport->isAttached()) {
        return;
    }
    if (!m_pendingHtml.isEmpty()) {
        m_wpeView->loadHtml(m_pendingHtml, m_pendingHtmlBase);
        m_pendingHtml.clear();
        return;
    }
    if (m_url.isValid()) {
        m_wpeView->setUrl(m_url);
    }
}

void WpeWebView::onSelectionTextReceived(const QString &text)
{
    if (text != m_selectedText) {
        m_selectedText = text;
        Q_EMIT selectionChanged();
    }
}

void WpeWebView::probeSelectedText()
{
    if (!m_transport || !m_transport->isAttached()) {
        return;
    }
    m_transport->evaluateScriptWithCallback(QString::fromLatin1(kSelectionProbe),
                                            [this](const QVariant &v) {
        const QString text = selectedTextFromVariant(v);
        if (text != m_selectedText) {
            m_selectedText = text;
            Q_EMIT selectionChanged();
        }
    });
}
