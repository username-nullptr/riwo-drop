import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import "controls"
import "window"
import "sharing"
import "settings"

ApplicationWindow {
    id: root
    objectName: "mainWindow"
    visible: true
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowMinimizeButtonHint
           | Qt.WindowMaximizeButtonHint | Qt.WindowCloseButtonHint
    width: 1180; height: 800
    minimumWidth: 916; minimumHeight: 654
    title: "Riwo Drop  ·  " + qsTr("文件中转站")
    color: "transparent"
    font.family: Theme.font
    font.pixelSize: 14
    property bool settingsOpen: false
    onSettingsOpenChanged: if (settingsOpen) {
        bridge.refreshCloseAction()
        bridge.refreshAutoStart()
    }
    property real progress: settingsOpen ? 1 : 0
    Behavior on progress { NumberAnimation { duration: Theme.ms; easing.type: Easing.InOutCubic } }
    property bool quitting: false
    property bool trayAvailable: false
    readonly property real cornerRadius: visibility === Window.Maximized || visibility === Window.FullScreen
                                         ? Theme.windowRadius * resizeMotion.progress : Theme.windowRadius
    readonly property bool needsConfirmation: filePane.unsaved || session.confirmQuit || (downloads.progress.busy || downloads.progress.waiting)
    property int tab: 0
    readonly property var session: bridge.session

    // Shrink towards the taskbar or the tray without resizing the native window.
    property real exitProgress: 0
    readonly property bool transitioning: launchMotion.progress > 0 || trayMotion.running || exitMotion.running
                                          || taskbarMotion.running || taskbarMotion.waiting || resizeMotion.busy
    // Keep Windows from exposing the cached pre-minimize image on restore.
    opacity: Qt.platform.pluginName==="windows" && taskbarMotion.progress===1 ? 0 : 1
    contentItem.transformOrigin: trayMotion.progress > 0 ? Item.BottomRight :
                                 taskbarMotion.progress > 0 ? Item.Bottom : Item.Center
    contentItem.scale: (1 - .9 * trayMotion.progress) * (1 - .72 * taskbarMotion.progress)
                       * (1 - .09 * launchMotion.progress) * (1 - .07 * exitProgress)
    contentItem.opacity: (1 - trayMotion.progress * trayMotion.progress)
                         * (1 - taskbarMotion.progress) * (1 - launchMotion.progress) * (1 - exitProgress)
    // Keep the same layer when reversing direction. Qt's software renderer
    // can drop text when a live layer is created during a transition.
    contentItem.layer.enabled: contentItem.opacity > 0 && contentItem.opacity < 1
                               && contentItem.GraphicsInfo.api !== GraphicsInfo.Software
    contentItem.layer.smooth: true
    Overlay.overlay.transformOrigin: contentItem.transformOrigin
    Overlay.overlay.scale: contentItem.scale
    Overlay.overlay.opacity: contentItem.opacity
    MouseArea {
        parent: Overlay.overlay
        anchors.fill: parent
        z: 2000
        visible: root.transitioning
        acceptedButtons: Qt.AllButtons
        onWheel: event => event.accepted = true
    }
    component WindowMotion: NumberAnimation {
        id: motion
        property real progress: 0
        target: motion; property: "progress"
        duration: Theme.ms
        easing.type: Easing.InOutQuad
        function moveTo(end) {
            if (running ? to === end : progress === end) return
            stop()
            to = end
            start()
        }
        function reset() {
            stop()
            progress = 0
        }
    }
    // Start after the first transparent frame so renderer setup doesn't consume the animation.
    WindowMotion {
        id: launchMotion
        progress: 1
        easing.type: Easing.OutQuad
        onFinished: if (!screenshot.available) {
            root.showNotice(qsTranslate("SettingsPage","截图快捷键") + " " + screenshot.shortcut + " · " +
                            qsTranslate("SettingsPage","快捷键已被占用，请换一个组合。"),true)
        }
    }
    Connections {
        target: launchMotion.progress === 1 && !launchMotion.running ? root : null
        function onFrameSwapped() { launchMotion.moveTo(0) }
    }
    WindowMotion {
        id: trayMotion
        onFinished: if (to === 1) root.hide()
    }
    WindowMotion {
        id: taskbarMotion
        property bool waiting: false
        onFinished: if (to === 1) root.showMinimized()
        function reveal() {
            if (!waiting || root.visibility===Window.Minimized) return
            waiting = false
            moveTo(0)
        }
    }
    // Let the restored surface present a clear frame before raising its opacity.
    Connections {
        target: taskbarMotion.waiting ? root : null
        function onFrameSwapped() { taskbarMotion.reveal() }
    }
    Timer {
        // Occluded windows may receive no frameSwapped notification.
        interval: 120
        running: taskbarMotion.waiting
        onTriggered: taskbarMotion.reveal()
    }
    function minimizeToTaskbar() {
        if (quitting || exitMotion.running || trayMotion.running || visibility===Window.Minimized) return
        if (taskbarMotion.waiting) {
            taskbarMotion.waiting = false
            showMinimized()
            return
        }
        launchMotion.reset()
        resizeMotion.reset()
        taskbarMotion.moveTo(1)
    }
    WindowMotion {
        id: resizeMotion
        property bool restoring: false
        readonly property bool busy: running || restoring
        easing.type: Easing.InOutCubic
        onFinished: if (to === 1) {
            // Present the final inset frame before changing native bounds.
            // Keep the surface pinned in screen coordinates while the window
            // manager delivers the move and resize, which may arrive separately.
            restoring = true
            root.update()
        }
        function present() {
            if (!restoring) return
            if (root.visibility === Window.Maximized) {
                root.showNormal()
                root.update()
            } else {
                restoring = false
                progress = 0
            }
        }
        onProgressChanged: if (progress === 0) restoring = false
    }
    Connections {
        target: resizeMotion.restoring ? root : null
        function onFrameSwapped() { resizeMotion.present() }
    }
    Timer {
        // An occluded window may never swap a frame.
        interval: 120; repeat: true
        running: resizeMotion.restoring
        onTriggered: resizeMotion.present()
    }
    // Animate the live layout inside the maximized window. Only the window
    // manager changes the native bounds and remembers the restore position.
    Rectangle {
        id: surface
        objectName: "windowSurface"
        property rect normalBounds
        color: Theme.base
        radius: root.cornerRadius
        clip: resizeMotion.busy
        x: Math.round((normalBounds.x - root.x) * resizeMotion.progress)
        y: Math.round((normalBounds.y - root.y) * resizeMotion.progress)
        width: Math.round(root.width + (normalBounds.width - root.width) * resizeMotion.progress)
        height: Math.round(root.height + (normalBounds.height - root.height) * resizeMotion.progress)
    }
    function toggleMaximized() {
        if (transitioning) return
        if (visibility === Window.Maximized) {
            if (surface.normalBounds.width > 0) resizeMotion.moveTo(1)
            else showNormal()
        } else {
            surface.normalBounds = Qt.rect(x, y, width, height)
            resizeMotion.progress = 1
            showMaximized()
            resizeMotion.moveTo(0)
        }
    }
    property bool wasMaximized: false
    onVisibilityChanged: function(visibility) {
        if (visibility === Window.Minimized) {
            launchMotion.reset()
            resizeMotion.reset()
            taskbarMotion.waiting = false
            taskbarMotion.stop()
            taskbarMotion.progress = 1
        } else if (visibility === Window.Windowed || visibility === Window.Maximized) {
            wasMaximized = visibility === Window.Maximized
            if (taskbarMotion.progress === 1) {
                taskbarMotion.waiting = true
                root.update()
            }
        }
    }
    NumberAnimation {
        id: exitMotion
        target: root; property: "exitProgress"; to: 1
        duration: Theme.ms
        easing.type: Easing.InOutQuad
        onFinished: {
            root.quitting = true
            root.close()
        }
    }

    function showNotice(message, error = false) {
        toast.error = error
        toastText.text = message
        toastAnimation.restart()
    }
    function showAvailableUpdate() {
        if (updater.info.version && !updateSheet.visible) updateSheet.open()
    }
    function openUpdates() {
        if (!updater.info.version) updater.check()
        updateSheet.open()
    }
    function confirm(title, message, action, callback, options = {}) {
        prompt.showAbout = !!options.showAbout
        prompt.actionKind = options.kind || "primary"
        prompt.heading = title
        prompt.message = message
        prompt.action = action
        prompt.callback = callback
        prompt.open()
    }
    function help() {
        confirm(qsTr("使用 Riwo Drop"),
            [qsTr("拖入文件或按 Ctrl+O 选择文件，按 Ctrl+N 新建文字便签。本机分享会在重启后恢复，取消分享保留原文件。"),
             qsTr("开启局域网分享后，同网段设备可直接查看和下载。手机扫码打开网页客户端。可在网络设置中启用加密传输，请仅在可信网络使用。"),
             qsTr("双击文本、图片或视频，或选择「在线查看」即可预览。视频打开后自动播放。在「正在下载」页双击这类文件可暂停或继续下载。"),
             qsTr("在「外部分享」中点击文件右侧的 … 下载。可在「正在下载」暂停或继续，分享取消后仍可在「已下载」找到本地副本。"),
             qsTr("由 Riwo Core、System、Crypto、HTTP 和 WebSocket 驱动。")].join("\n\n"), qsTr("确定"), null, {showAbout:true})
    }
    function saveAs(file) {
        saveDialog.source = { id: file.id, sha: file.sha, note: file.note || file.imageNote, path: file.path }
        saveDialog.defaultSuffix = file.note ? "txt" : file.imageNote ? "png" : ""
        saveDialog.selectedFile = bridge.suggestedPath(file.name)
        saveDialog.open()
    }
    function minimizeToTray() {
        launchMotion.reset()
        if (visibility === Window.Minimized) {
            trayMotion.stop()
            trayMotion.progress = 1
            hide()
        } else trayMotion.moveTo(1)
    }
    function restoreFromTray() {
        if (quitting || exitMotion.running) return
        visible = true
        if (visibility === Window.Minimized) {
            if (wasMaximized) showMaximized()
            else showNormal()
        }
        if (!taskbarMotion.waiting) taskbarMotion.moveTo(0)
        trayMotion.moveTo(0)
        raise()
        requestActivate()
    }
    function exitNow() {
        launchMotion.stop()
        trayMotion.stop()
        taskbarMotion.waiting = false
        taskbarMotion.stop()
        resizeMotion.reset()
        if (!visible || visibility === Window.Minimized) {
            quitting = true
            Qt.quit()
        } else exitMotion.start()
    }
    function requestExit() {
        if (quitting || exitMotion.running) return
        if (!needsConfirmation) {
            exitNow()
            return
        }
        restoreFromTray()
        confirm(qsTr("退出 Riwo Drop"),
            (filePane.unsaved ? qsTranslate("PreviewSheet","放弃未保存的修改？")+"\n\n" : "") +
            ((downloads.progress.busy || downloads.progress.waiting) ? qsTr("未完成的下载将暂停。重新选择相同的文件和目录即可续传。")+"\n\n" : "")
            + (session.confirmQuit ? qsTr("仍有文件正在处理，退出会中断操作。确定退出吗？") : qsTr("确定退出吗？")),
            qsTr("退出"), root.exitNow, {kind:filePane.unsaved ? "danger" : "warning"})
    }
    onClosing: function(event) {
        if (quitting) return
        event.accepted = false
        if (exitMotion.running) return
        taskbarMotion.waiting = false
        taskbarMotion.reset()
        resizeMotion.reset()
        if (trayAvailable && !bridge.closeAction) bridge.refreshCloseAction()
        if (trayAvailable && bridge.closeAction !== "quit") {
            if (bridge.closeAction === "tray") minimizeToTray()
            else {
                if (visibility === Window.Minimized) showNormal()
                closeChoice.open()
            }
        } else requestExit()
    }

    // Wait for the menu and its dimmer to leave the screen before grabbing it.
    property bool capturePending: false
    function requestCapture() {
        if (settings.recordingShortcut) {
            settings.recordingShortcut = false
        } else if (top.menuOpen) {
            capturePending = true
            top.closeMenu()
        } else screenshot.capture()
    }
    Connections {
        target: root.capturePending && !top.menuOpen ? root : null
        function onFrameSwapped() {
            if (!root.capturePending) return
            root.capturePending = false
            screenshot.capture()
        }
    }
    Connections {
        target: screenshot
        function onActivated() { root.requestCapture() }
        function onCopied() { root.showNotice(qsTr("截图已复制到剪贴板")) }
        function onFailed() { root.showNotice(qsTr("无法截图，请检查屏幕录制权限。"),true) }
    }
    Shortcut {
        sequence: screenshot.global ? "" : screenshot.shortcut
        context: Qt.ApplicationShortcut
        autoRepeat: false
        enabled: !screenshot.global && !settings.recordingShortcut
        onActivated: root.requestCapture()
    }
    Shortcut {
        id: preferencesShortcut
        sequences: ["Ctrl+P", "Ctrl+,", "Ctrl+，"]
        autoRepeat: false
        // A modal menu blocks window shortcuts. Keep the same binding while
        // it owns focus, scoped to the active Riwo Drop window.
        context: top.menuOpen ? Qt.ApplicationShortcut : Qt.WindowShortcut
        enabled: root.active && !root.transitioning && !conflictDialog.visible
        onActivated: {
            root.settingsOpen = top.menuOpen || !root.settingsOpen
            top.closeMenu()
        }
    }
    Shortcut { sequence: "Escape"; enabled: !root.transitioning && !top.menuOpen && root.settingsOpen && !conflictDialog.visible && !prompt.visible && !closeChoice.visible && !about.visible && !updateSheet.visible; onActivated: root.settingsOpen = false }
    Shortcut { sequence: "Ctrl+O"; enabled: !root.transitioning && !top.menuOpen && !root.settingsOpen && !conflictDialog.visible; onActivated: chooseDialog.open() }
    Shortcut { sequence: "Ctrl+N"; enabled: !root.transitioning && !top.menuOpen && !root.settingsOpen && !conflictDialog.visible; onActivated: noteDialog.begin() }
    Connections {
        target: bridge
        function onTabRequested(index) { root.tab = index }
        function onNetworkRequested() {
            root.settingsOpen = false
            sharePanel.chooseNetwork()
        }
        function onNotice(text, error) { root.showNotice(text, error) }
        function onInstallFailed(reason, detail) {
            root.showNotice(updateSheet.installFailure(reason, detail), true)
        }
        function onUpdateAvailable(message) {
            if (root.visible && root.visibility!==Window.Minimized && !updateSheet.visible)
                root.showNotice(message)
        }
    }
    Connections {
        target: downloads
        function onCopied(path) { root.showNotice(qsTr("已另存到 %1").arg(path)) }
    }
    TopBar {
        id: top
        preferencesKey: preferencesShortcut.sequences[0]
        parent: surface
        host: root
        radius: root.cornerRadius
        width: parent.width; height: 76
        onPreferences: root.settingsOpen = true
        onHelp: root.help()
        onAbout: about.open()
        onUpdatesRequested: root.openUpdates()
        onExitRequested: root.requestExit()
        onMinimizeRequested: root.minimizeToTaskbar()
        onToggleMaximized: root.toggleMaximized()
    }
    Item {
        parent: surface
        anchors { top: top.bottom; bottom: parent.bottom; left: parent.left; right: parent.right }
        clip: true
        Item {
            id: home
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width; height: parent.height
            enabled: !root.settingsOpen
            visible: root.progress<1
            opacity: 1-root.progress*.44
            x: -width*root.progress*.15
            RowLayout {
                anchors { fill: parent; leftMargin: 28; rightMargin: 28; topMargin: 24; bottomMargin: 24 }
                spacing: 22
                ColumnLayout {
                    Layout.fillWidth: true; Layout.preferredWidth: 660; Layout.fillHeight: true; spacing: 14
                    Hero {
                        Layout.fillWidth: true
                        dragging: dropZone.containsDrag
                        onChoose: chooseDialog.open()
                        onWriteNote: noteDialog.begin()
                        onCaptureRequested: root.requestCapture()
                    }
                    FilePane {
                        id: filePane
                        Layout.fillWidth: true; Layout.fillHeight: true
                        tab: root.tab
                        shortcutsEnabled: !root.transitioning && !top.menuOpen && !conflictDialog.visible &&
                            !prompt.visible && !closeChoice.visible &&
                            !about.visible && !noteDialog.visible && !chooseDialog.visible && !saveDialog.visible && !folderDialog.visible
                        onSelectTab: index => root.tab = index
                        onSave: file => root.saveAs(file)
                        onDownloadTo: file => {
                            folderDialog.fileKeys = [file.key]
                            folderDialog.batch = false
                            folderDialog.all = false
                            folderDialog.currentFolder = downloads.folder
                            folderDialog.open()
                        }
                        onDownloadBatchTo: (keys, all) => {
                            folderDialog.fileKeys = keys
                            folderDialog.batch = true
                            folderDialog.all = all
                            folderDialog.currentFolder = downloads.folder
                            folderDialog.open()
                        }
                        onDeleteCopies: (ids, all) => {
                            const snapshot = ids.slice()
                            if (!snapshot.length) return
                            root.confirm(all ? qsTr("全部删除") : qsTr("删除本地副本"),
                                (all ? qsTr("将所有页面中的 %1 个本地副本移入回收站并移除下载记录？分享端的文件会保留。") :
                                       qsTr("将选中的 %1 个本地副本移入回收站并移除下载记录？分享端的文件会保留。")).arg(snapshot.length),
                                qsTr("删除"), function() { downloads.removeMany(snapshot) }, {kind:"danger"})
                        }
                        onDeleteCopy: file => root.confirm(qsTr("删除本地副本"),
                            qsTr("将 %1 移入回收站并移除下载记录？分享端的文件会保留。").arg(file.path),
                            qsTr("删除"), function() { downloads.removeMany([file.recordId]) }, {kind:"danger"})
                    }
                }
                SharePanel {
                    id: sharePanel
                    Layout.minimumWidth: 322; Layout.preferredWidth: 322; Layout.maximumWidth: 322; Layout.fillWidth: false; Layout.fillHeight: true
                }
            }
        }
        SettingsPage {
            id: settings
            trayAvailable: root.trayAvailable
            onUpdatesRequested: root.openUpdates()
            // Leave the curved bottom edge to the window surface, even while sliding.
            width: parent.width; height: parent.height - Theme.windowRadius
            enabled: root.settingsOpen
            visible: root.progress>0
            x: width*(1-root.progress)
            onBack: root.settingsOpen = false
        }
    }
    DropArea {
        id: dropZone
        anchors.fill: parent
        enabled: !root.transitioning && !root.settingsOpen
        onEntered: drag => drag.accepted = drag.hasUrls
        onDropped: event => {
            if (event.hasUrls) {
                bridge.addFiles(event.urls)
                event.accept(Qt.CopyAction)
            }
        }
    }
    WindowFrame { parent: surface; anchors.fill: parent; host: root; radius: root.cornerRadius; z: 1 }
    FileDialog {
        id: chooseDialog
        title: qsTr("添加到本机分享")
        fileMode: FileDialog.OpenFiles
        onAccepted: bridge.addFiles(selectedFiles)
    }
    FileDialog {
        id: saveDialog
        property var source: ({})
        title: qsTr("另存为")
        fileMode: FileDialog.SaveFile
        onAccepted: {
            if (source.id && source.note) bridge.saveNote(source.id,source.sha,"",selectedFile)
            else downloads.saveAs(source.path,selectedFile)
        }
    }
    FolderDialog {
        id: folderDialog
        property var fileKeys: []
        property bool batch: false
        property bool all: false
        title: all ? qsTr("全部下载至") : qsTr("下载至")
        onAccepted: {
            if (batch) downloads.startMany(fileKeys,selectedFolder,all)
            else downloads.start(fileKeys[0],selectedFolder)
        }
    }
    AboutSheet { id: about }
    UpdateSheet {
        id: updateSheet
        onInstallRequested: restart => {
            if (!restart) {
                bridge.installUpdate(false)
                root.showNotice(qsTr("将在退出时安装更新，请稍后手动启动 Riwo Drop。"))
            } else if (root.session.confirmQuit || filePane.unsaved) {
                root.confirm(qsTr("退出 Riwo Drop"),
                             (filePane.unsaved ? qsTranslate("PreviewSheet","放弃未保存的修改？") : "") +
                             (filePane.unsaved && root.session.confirmQuit ? "\n\n" : "") +
                             (root.session.confirmQuit ? qsTr("仍有文件正在处理，退出会中断操作。确定退出吗？") : ""),
                             qsTranslate("UpdateSheet","自动重启"), () => bridge.installUpdate(), {kind:"warning"})
            } else bridge.installUpdate()
        }
    }
    Sheet {
        id: conflictDialog
        objectName: "downloadConflict"
        width: Math.max(500,conflictActions.implicitWidth+2*padding)
        readonly property var pending: downloads.conflict
        property var current: ({})
        property string choice: ""
        function sync() {
            if (current.id) {
                if (current.id!==pending.id) close()
            } else if (pending.id) {
                current = pending
                choice = ""
                applyToBatch.checked = false
                open()
            }
        }
        onPendingChanged: Qt.callLater(sync)
        onClosed: {
            const id = current.id
            current = {}
            // Escape cancels just this item. Never apply a click to the next conflict.
            if (id) downloads.resolveConflict(id,choice,choice!=="" && applyToBatch.checked)
            Qt.callLater(sync)
        }
        ColumnLayout {
            anchors.fill: parent
            spacing: 16
            UiText { text: qsTr("存在同名文件"); font.pixelSize: 19; font.bold: true }
            UiText {
                objectName: "conflictPath"
                Layout.fillWidth: true
                text: conflictDialog.current.path || ""
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 5
                elide: Text.ElideMiddle
            }
            UiText {
                Layout.fillWidth: true
                text: [conflictDialog.current.source,conflictDialog.current.size].filter(Boolean).join("  ·  ")
                color: Theme.muted
                elide: Text.ElideMiddle
            }
            CheckBox {
                id: applyToBatch
                objectName: "applyToBatch"
                visible: !!conflictDialog.current.batch
                Layout.fillWidth: true
                padding: 0; spacing: 10
                text: qsTr("对本批次后续所有重名文件执行相同操作")
                indicator: Rectangle {
                    y: (parent.height-height)/2
                    implicitWidth: 19; implicitHeight: 19; radius: 5
                    color: applyToBatch.checked ? Theme.brand : Theme.field
                    border.color: applyToBatch.visualFocus ? Theme.focus : applyToBatch.checked ? Theme.brand : Theme.muted
                    Glyph { anchors.centerIn: parent; name: "Check"; extent: 16; tint: "white"; visible: applyToBatch.checked }
                }
                contentItem: UiText {
                    leftPadding: applyToBatch.indicator.width+applyToBatch.spacing
                    text: applyToBatch.text
                    wrapMode: Text.Wrap
                }
                Theme.ButtonCursor {}
            }
            RowLayout {
                id: conflictActions
                Layout.alignment: Qt.AlignRight
                spacing: 10
                AppButton {
                    objectName: "cancelConflict"
                    text: qsTr("取消"); kind: "border"
                    onClicked: { conflictDialog.choice = "cancel"; conflictDialog.close() }
                }
                AppButton {
                    objectName: "overwriteConflict"
                    text: qsTr("覆盖"); kind: "danger"
                    enabled: !!conflictDialog.current.canOverwrite
                    onClicked: { conflictDialog.choice = "overwrite"; conflictDialog.close() }
                }
                AppButton {
                    objectName: "numberConflict"
                    text: qsTr("自动编号"); kind: "primary"
                    onClicked: { conflictDialog.choice = "number"; conflictDialog.close() }
                }
            }
        }
    }
    Sheet {
        id: closeChoice
        objectName: "closeChoice"
        width: 540
        ColumnLayout {
            anchors.fill: parent
            spacing: 18
            RowLayout {
                UiText {
                    Layout.fillWidth: true
                    text: qsTr("关闭窗口时"); font.pixelSize: 19; font.bold: true
                }
                AppButton { glyph: "Close"; tip: qsTr("取消"); onClicked: closeChoice.close() }
            }
            UiText {
                Layout.fillWidth: true; wrapMode: Text.Wrap; lineHeight: 1.25; color: Theme.text
                text: qsTr("最小化到托盘后，分享和下载会在后台继续。应用会记住你的选择，可随时在设置中更改。")
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 12
                AppButton {
                    objectName: "chooseQuit"
                    text: qsTr("直接退出"); kind: "border"
                    onClicked: {
                        bridge.closeAction = "quit"
                        closeChoice.close()
                        root.requestExit()
                    }
                }
                AppButton {
                    objectName: "chooseTray"
                    text: qsTr("最小化到托盘"); kind: "primary"
                    onClicked: {
                        bridge.closeAction = "tray"
                        closeChoice.close()
                        root.minimizeToTray()
                    }
                }
            }
        }
    }
    Sheet {
        id: prompt
        objectName: "prompt"
        property bool showAbout: false
        property string heading
        property string message
        property string action
        property string actionKind
        property var callback
        ColumnLayout {
            anchors.fill: parent
            spacing: 20
            RowLayout {
                Layout.fillWidth: true
                UiText { Layout.fillWidth: true; text: prompt.heading; font.pixelSize: 19; font.bold: true }
                AppButton {
                    objectName: "closeHelp"
                    visible: prompt.showAbout
                    glyph: "Close"; tip: qsTr("关闭")
                    onClicked: prompt.close()
                }
            }
            DesktopScrollView {
                objectName: "promptScroll"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(bodyText.implicitHeight,root.height-210)
                UiText {
                    id: bodyText
                    width: prompt.availableWidth-12
                    text: prompt.message; wrapMode: Text.Wrap
                    lineHeight: 1.25; color: Theme.text
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                AppButton {
                    objectName: "aboutHelp"
                    visible: prompt.showAbout
                    text: qsTr("关于 Riwo Drop"); kind: "border"; glyph: "Info"
                    onClicked: { prompt.close(); about.open() }
                }
                Item { Layout.fillWidth: true }
                AppButton { objectName: "cancelPrompt"; text: qsTr("取消"); kind: "border"; visible: !!prompt.callback; onClicked: prompt.close() }
                AppButton {
                    objectName: "confirm"
                    text: prompt.action; kind: prompt.actionKind
                    onClicked: {
                        const fn = prompt.callback
                        prompt.callback = null
                        prompt.close()
                        if (fn) fn()
                    }
                }
            }
        }
    }
    Sheet {
        id: noteDialog
        objectName: "noteDialog"
        function begin() { input.clear(); open(); input.forceActiveFocus() }
        ColumnLayout {
            anchors.fill: parent; spacing: 16
            UiText { text: qsTr("新建文字便签"); font.pixelSize: 19; font.bold: true }
            DesktopScrollView {
                objectName: "noteScroll"
                Layout.fillWidth: true; Layout.preferredHeight: 210
                TextArea {
                    id: input
                    objectName: "noteInput"
                    padding: 14
                    wrapMode: TextEdit.Wrap
                    selectByMouse: true
                    color: Theme.ink; placeholderTextColor: Theme.muted
                    placeholderText: qsTr("输入或粘贴文字，将作为 UTF-8 文本文件分享")
                    background: Rectangle { radius: 9; color: Theme.field; border.color: Theme.focus }
                }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 10
                AppButton { text: qsTr("取消"); kind: "border"; onClicked: noteDialog.close() }
                AppButton {
                    objectName: "addNote"
                    text: qsTr("添加到列表"); glyph: "Plus"; kind: "primary"
                    enabled: input.text.trim().length>0
                    onClicked: {
                        const text = input.text
                        input.clear()
                        noteDialog.close()
                        bridge.note(text)
                    }
                }
            }
        }
    }
    Rectangle {
        id: toast
        objectName: "noticePanel"
        property bool error: false
        readonly property real inset: error ? 66 : 36
        parent: Overlay.overlay
        z: 1000
        anchors.horizontalCenter: parent.horizontalCenter
        y: parent.height-height-24-12*opacity
        radius: 10
        width: Math.min(parent.width-80, error ? 640 : parent.width, toastText.implicitWidth+inset)
        height: Math.max(44,toastText.implicitHeight+24)
        opacity: 0
        color: error ? Theme.errorPanel : Theme.ink
        border.width: error ? 1 : 0
        border.color: Theme.errorBorder
        Rectangle {
            visible: toast.error
            anchors { left: parent.left; leftMargin: 16; verticalCenter: parent.verticalCenter }
            width: 20; height: 20; radius: 10
            color: Theme.errorText
            UiText {
                anchors.centerIn: parent
                text: "!"; font.bold: true; color: Theme.errorPanel
                Accessible.ignored: true
            }
        }
        UiText {
            id: toastText
            anchors { left: parent.left; leftMargin: toast.inset-18; verticalCenter: parent.verticalCenter }
            objectName: "toastText"
            width: parent.width-toast.inset
            wrapMode: toast.error ? Text.Wrap : Text.NoWrap
            maximumLineCount: toast.error ? 5 : 1
            elide: toast.error ? Text.ElideRight : Text.ElideMiddle
            lineHeight: 1.15
            font.weight: toast.error ? Font.DemiBold : Font.Normal
            color: toast.error ? Theme.errorText : Theme.panel
        }
        SequentialAnimation on opacity {
            id: toastAnimation
            running: false
            NumberAnimation { from: 0; to: 1; duration: Theme.ms; easing.type: Easing.OutCubic }
            PauseAnimation { duration: toast.error ? 5800 : 1800 }
            NumberAnimation { to: 0; duration: Theme.ms; easing.type: Easing.InCubic }
        }
    }
}
