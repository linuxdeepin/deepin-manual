/*
 * SPDX-FileCopyrightText: 2025 - 2026 UnionTech Software Technology Co., Ltd.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * webchannel-shim.js — deepin-manual WPE WebChannel 垫片（document start 注入）
 *
 * 页面 web_dist 打包内含完整 qwebchannel.js，只依赖标准
 * window.qt.webChannelTransport（send(message) + onmessage 回调）：
 *   上行：transport.send(message) → window.webkit.messageHandlers.dmanChannel
 *         .postMessage("<json>") → C++ script-message-received::dmanChannel
 *   下行：宿主 evaluate __wpeMsgIn("<json>") → transport.onmessage
 * 附加能力：
 *   selectionchange 上报 {type:"dmanSelection",text} —— 对位 WebEngine 的
 *   selectionChanged 信号（右键复制/Ctrl+C 的选区缓存依赖它）。
 */
(function () {
    'use strict';

    if (window.qt && window.qt.webChannelTransport) {
        return;   // 防重复注入（多 frame/热加载）
    }

    var pendingUplink = [];

    function tryUplink(message) {
        var handler = window.webkit && window.webkit.messageHandlers
            && window.webkit.messageHandlers.dmanChannel;
        if (handler && typeof handler.postMessage === 'function') {
            try {
                handler.postMessage(String(message));
                return true;
            } catch (e) {
                console.error('[wpe-shim] uplink postMessage failed:', e);
            }
        }
        pendingUplink.push(String(message));
        return false;
    }

    // 上行通道晚于垫片创建时缓存消息，定时重试
    setInterval(function () {
        if (!pendingUplink.length) {
            return;
        }
        var handler = window.webkit && window.webkit.messageHandlers
            && window.webkit.messageHandlers.dmanChannel;
        if (!handler) {
            return;
        }
        var queued = pendingUplink.splice(0, pendingUplink.length);
        for (var i = 0; i < queued.length; ++i) {
            tryUplink(queued[i]);
        }
    }, 200);

    var transport = {
        send: function (message) {
            if (!tryUplink(message)) {
                console.warn('[wpe-shim] uplink channel not ready, message queued');
            }
        },
        onmessage: null,
        _dispatch: function (data) {
            if (transport.onmessage) {
                try {
                    transport.onmessage({ data: String(data) });
                } catch (e) {
                    console.error('[wpe-shim] dispatch downlink failed:', e);
                }
            }
        }
    };

    // 选区上报：拖选/右键复制依赖的 selectionChanged 对位。
    // document 在 document start 阶段已存在，addEventListener 安全。
    document.addEventListener('selectionchange', function () {
        var text = '';
        try {
            var sel = window.getSelection();
            if (sel) {
                text = String(sel.toString());
            }
        } catch (e) {
            /* ignore */
        }
        try {
            tryUplink(JSON.stringify({ type: 'dmanSelection', text: text }));
        } catch (e) {
            /* ignore */
        }
    });

    // 横向滚动条兼容修复：toManual 的 scrollbar.jsx 用 renderTrackHorizontal
    // 返回裸 <span/>（未透传 props），react-custom-scrollbars 仍会在其中渲染
    // 横向滑块，其默认样式为 height:100% 的整块半透明黑色 div，实际覆盖整个
    // 页面（WPE 下命中测试可见），造成"灰色蒙层 + 点击/滚轮被吞"。应用本身
    // 已禁用横向滚动（view overflowX:hidden），故直接隐藏该轨道。
    function installHorizontalTrackFix() {
        try {
            var style = document.createElement('style');
            style.setAttribute('data-wpe-fix', 'horizontal-track');
            style.textContent =
                '.scrollbar > span, .scrollbar > span > div { display: none !important; }';
            (document.head || document.documentElement).appendChild(style);
        } catch (e) {
            console.error('[wpe-shim] install horizontal track fix failed:', e);
        }
    }
    if (document.readyState === 'loading') {
        document.addEventListener('DOMContentLoaded', installHorizontalTrackFix);
    } else {
        installHorizontalTrackFix();
    }

    window.qt = window.qt || {};
    window.qt.webChannelTransport = transport;
    window.__wpeMsgIn = transport._dispatch;
})();
