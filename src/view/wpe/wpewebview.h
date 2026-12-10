// SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

// wpewebview.h — WPE WebKit 网页视图（Qt WebEngine 的平替，完全移除 WebEngine）。
//
// 架构（参照 voice-note / mail 迁移经验，docs/wpe-migration/PLAN.md §二）：
//   WpeWebView(QWidget 独立类) ←→ 无源 QQuickView 场景
//   ←→ WPEQtView(libqtwpe，QQuickItem) ←→ WebKitWebView(2.54 系统库)
//   JS 通道：真 QWebChannel + WpeWebChannelTransport(dlopen 桥，不链接引擎库)，
//   页面侧打包的 qwebchannel.js 零改动（webchannel-shim.js 于 document start
//   注入，资源 :/view/wpe/webchannel-shim.js）。
//
// 【编译顺序约定】本头文件刻意不包含任何 WPE/gio 头：WPEQtView.h 内部的
// gio 头把 signals 用作结构体字段名，与 Qt 的 #define signals 宏冲突，gio
// 头必须在任何 Qt 头之前完整展开。全部 WPE 头只出现在 wpewebview.cpp 文件
// 首部；其余 TU 一律经由本头文件（纯 Qt）感知 WpeWebView / WpeWebPage。

#ifndef DEEPIN_MANUAL_VIEW_WPE_WPEWEBVIEW_H
#define DEEPIN_MANUAL_VIEW_WPE_WPEWEBVIEW_H

#include <QWidget>
#include <QWebChannel>
#include <QUrl>
#include <QColor>
#include <QString>
#include <functional>

class QQuickView;
class QKeyEvent;
class WPEQtView;
class WpeWebChannelTransport;

// WPE 侧页面门面（QObject 独立类，不依赖 QWebEnginePage）：
// - runJavaScript 带回调经 WpeWebChannelTransport 的 evaluate 下发；传输桥
//   未就绪时经 runJsRequested 信号交由视图兜底转发（引擎未挂载则丢弃）。
// - setBackgroundColor 暂存，attach 后经 webkit_web_view_set_background_color
//   应用（dlopen 解析，见 transport）。
class WpeWebPage : public QObject {
    Q_OBJECT
public:
    explicit WpeWebPage(QObject *parent = nullptr);

    void runJavaScript(const QString &script,
                       const std::function<void(const QVariant &)> &callback = {});

    void setWebChannel(QWebChannel *channel);
    QWebChannel *webChannel() const { return m_channel; }

    void setBackgroundColor(const QColor &color);
    QColor backgroundColor() const { return m_background; }

    // WpeWebView 于 webViewCreated 后组装传输桥时调用
    void setTransport(WpeWebChannelTransport *transport);

Q_SIGNALS:
    // 传输层未就绪时兜底转发（WpeWebView 接管，引擎已挂载则直发）
    void runJsRequested(const QString &script);

private:
    WpeWebChannelTransport *m_transport = nullptr;
    QWebChannel *m_channel = nullptr;
    QColor m_background;
};

// WPE 侧网页视图（QWidget 独立类，不依赖 QWebEngineView）：
// 无源 QQuickView 场景 → QWidget::createWindowContainer → WPEQtView(libqtwpe)
// → WebKitWebView(2.54)。业务侧（web_window / helpermanager）用法对基线
// 保持同名同义：load / page()->runJavaScript / page()->setBackgroundColor /
// page()->setWebChannel / selectedText / selectionChanged / loadProgress /
// loadFinished。
class WpeWebView : public QWidget {
    Q_OBJECT
public:
    explicit WpeWebView(QWidget *parent = nullptr);
    ~WpeWebView() override;

    void load(const QUrl &url);
    void setHtml(const QString &html, const QUrl &baseUrl = QUrl());
    WpeWebPage *page() const { return m_page; }
    QUrl url() const { return m_url; }
    QString selectedText() const { return m_selectedText; }
    void stop();
    void reload();

    // QWebChannel 接入传输桥（引擎未就绪时缓存，webViewCreated 后统一 connectTo）
    void setWebChannel(QWebChannel *channel);

Q_SIGNALS:
    void urlChanged(const QUrl &url);
    void titleChanged(const QString &title);
    void loadProgress(int progress);
    void loadFinished(bool ok);
    // 选区变化（垫片 selectionchange / 鼠标释放探测上报）
    void selectionChanged();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onWebViewCreated();
    void onSelectionTextReceived(const QString &text);

private:
    void ensureWpeReady();
    void dispatchPendingLoad();
    void probeSelectedText();

    bool m_ok = false;               // WPE 场景已创建
    bool m_transportReady = false;
    bool m_channelConnected = false;
    QUrl m_url;                      // WebKitWebView 创建前缓存的待加载地址
    QString m_pendingHtml;           // setHtml 挂起内容
    QUrl m_pendingHtmlBase;
    QString m_selectedText;          // 垫片/探测上报缓存
    WpeWebPage *m_page = nullptr;
    WpeWebChannelTransport *m_transport = nullptr;
    QWebChannel *m_channel = nullptr;
    QQuickView *m_quick = nullptr;
    QWidget *m_container = nullptr;
    WPEQtView *m_wpeView = nullptr;  // 前置声明，仅指针
};

#endif   // DEEPIN_MANUAL_VIEW_WPE_WPEWEBVIEW_H
