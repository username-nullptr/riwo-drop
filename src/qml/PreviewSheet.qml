import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs
import "../structured-preview.js" as Structured

Sheet {
    id: sheet
    objectName: "previewSheet"
    width: Math.min(1080,Overlay.overlay.width-64)
    height: Math.min(880,Overlay.overlay.height-64)
    property string kind: ""
    Timer {
        id: slowRead
        interval: 1500
        running: sheet.kind==="loading"
    }
    property int pageCount: 0
    property int pageIndex: 0
    property int pageOffset: 0
    property int section: 0
    property bool more: false
    property bool turning: false
    property bool retry: false
    property int progress: -1
    readonly property bool segmented: section>0 || more
    signal inspectReaders(var file)
    property string localId: ""
    property bool savedCopy: false
    readonly property var readers: bridge.readers[localId] || []
    readonly property int activeReads: readers.filter(r => r.connections>0).length
    property string mediaKey: ""
    property string interruption: ""
    property var latestMedia: null
    property real resumeAt: 0
    property bool resumePaused: false
    function checkMedia() {
        if (!mediaKey || !visible) return
        const local = !!localId
        let state, file
        if (local) {
            file = bridge.shared.find(row => row.id===localId)
            state = !file ? "revoked" : file.missing ? "deleted" : file.review ? "replaced" :
                    file.sha!==originalSha ? "updated" : "available"
        } else {
            const current = downloads.sourceState(mediaKey)
            state = current.state
            file = current.file
        }
        if (state==="available") {
            if (interruption==="offline") {
                interruption = ""
                kind = "loading"
                filePreview.open(mediaKey,"")
            }
            return
        }
        if (video.item) {
            resumeAt = videoPlayback.position
            resumePaused = videoPlayback.paused
            video.item.shutdown()
        }
        video.source = ""
        filePreview.cancelRead()
        interruption = state
        latestMedia = state==="updated" ? file : null
        kind = "interrupted"
    }
    Connections {
        target: downloads
        function onSourcesChanged() { if (!sheet.localId) sheet.checkMedia() }
    }
    function resumeWhenReady() {
        // Windows reports PlayingState before the initial buffer can seek.
        // Wait for the playback clock to advance before consuming the bookmark.
        if ((!resumeAt && !resumePaused) || !video.item || !mediaKey || interruption ||
                !videoPlayback.seekable || !videoPlayback.playing || videoPlayback.buffering ||
                videoPlayback.position<=0 || videoPlayback.duration<=0) return
        const pos = resumeAt, pause = resumePaused
        resumeAt = 0
        resumePaused = false
        if (pos>0) videoPlayback.seek(pos)
        if (pause) videoPlayback.toggle()
    }
    Connections {
        target: videoPlayback
        function onStateChanged() {
            if (sheet.mediaKey && videoPlayback.failed) filePreview.cancelRead()
            sheet.resumeWhenReady()
        }
        function onPositionChanged() { sheet.resumeWhenReady() }
    }
    property bool isNote: false
    property bool imageNote: false
    property string conflictSha: ""
    property string editId: ""
    property string originalSha: ""
    readonly property bool editing: !!editId && kind==="text"
    readonly property bool editableImage: !!editId && imageNote && kind==="image" && !loadingImage
    property string markup: ""
    readonly property bool tabular: markup==="csv" || markup==="tsv"
    // Keep explicit choices in this window only. A remote key includes the peer
    // and file version and stays the same when a download becomes available.
    readonly property var previewModes: new Map()
    property string modeKey: ""
    property bool modeReady: false
    readonly property string language: kind==="text" && !isNote ? Structured.codeType(fileName) : ""
    property var grid: null
    property string tableSource: ""
    property bool sourceDirty: false
    function currentText() {
        if (grid) return Structured.tableText(grid)
        const value = editing && pageCount===1 ? body.text : filePreview.fullText()
        return editing && tabular ? Structured.withEndings(value,tableSource) : value
    }
    function refreshHighlight() {
        if (kind==="text") filePreview.highlight(body.textDocument,language,Structured.codeSpans,Theme.dark)
    }
    Connections {
        target: Theme
        function onDarkChanged() { sheet.refreshHighlight() }
    }
    function openGrid() {
        try {
            const table = Structured.parseTable(currentText(),markup)
            sourceDirty = dirty
            grid = table
            filePreview.setTable(table)
            renderStatus = "table"
        } catch (error) {
            renderStatus = "limited"
            Qt.callLater(() => { if (renderStatus==="limited") modes.currentIndex = 0 })
        }
    }
    function closeGrid() {
        const changed = grid.changes>0
        const value = changed ? Structured.tableText(grid) : ""
        grid = null
        filePreview.setTable(null)
        renderStatus = ""
        if (changed) {
            tableSource = value
            pageCount = filePreview.setDraft(value)
            readPage(0)
            dirty = filePreview.modified(value)
        }
    }
    function invalidateRender() {
        if (!renderStatus) return
        filePreview.cancelRender()
        renderStatus = ""
        revision = 0
        documentSize = Qt.size(0,0)
        formattedScroll.contentItem.contentX = formattedScroll.contentItem.contentY = 0
    }
    readonly property bool rendered: !!markup && modes.currentIndex===1
    property string renderStatus: ""
    property size documentSize: Qt.size(0,0)
    property rect paintedArea: Qt.rect(0,0,0,0)
    property int revision: 0
    readonly property bool showImage: kind==="image" || kind==="pdf" || (rendered && renderStatus==="svg")
    readonly property bool firstLoad: kind==="loading" || ((kind==="video" || kind==="audio") && video.status===Loader.Loading) ||
                                      (rendered && renderStatus==="loading")
    readonly property bool loadingImage: kind==="image" && progress>=0
    readonly property bool hasNext: more || (!rendered && pageIndex+1<pageCount)
    readonly property bool repainting: rendered && renderStatus==="document" && filePreview.rendering
    Timer {
        id: repaintDelay
        interval: 160
        running: sheet.repainting
    }
    component Spinner: BusyIndicator {
        padding: 0
        implicitWidth: 20; implicitHeight: 20
        palette.dark: Theme.accent
        running: visible
    }
    function updateViewport() {
        if (!rendered || grid || !visible || kind!=="text" || renderStatus==="svg" ||
                renderStatus==="limited" || renderStatus==="unsupported") return
        const view = formattedScroll.contentItem
        const rect = Qt.rect(Math.max(0,Math.floor(view.contentX)),Math.max(0,Math.floor(view.contentY)),
                             Math.ceil(formattedScroll.availableWidth),Math.ceil(formattedScroll.availableHeight))
        if (!renderStatus) renderStatus = "loading"
        filePreview.render(markup,bodyFont,Theme.text,rect,Screen.devicePixelRatio,currentText())
    }
    readonly property font bodyFont: Qt.font({family: Theme.font,pixelSize: 15})
    onRenderedChanged: {
        if (rendered) {
            if (editing && tabular) return openGrid()
            if (renderStatus==="limited") renderStatus = ""
            Qt.callLater(updateViewport)
        }
        else if (grid) closeGrid()
        else if (renderStatus==="loading") {
            filePreview.cancelRender()
            renderStatus = ""
        }
    }
    property string fileName: ""
    property string initialText: ""
    property bool dirty: false
    function checkConflict() {
        if ((!editing && !editableImage) || !dirty || saving || confirming) return
        const row = bridge.shared.find(entry => entry.id===editId)
        const diskSha = row && (row.missing ? "missing" : row.sha)
        if (diskSha && diskSha!==originalSha && diskSha!==conflictSha) {
            conflictSha = diskSha
            conflict.open()
        }
    }
    onDirtyChanged: if (dirty) Qt.callLater(checkConflict)
    property bool saving: false
    property bool changingPage: false
    closePolicy: dirty || saving ? Popup.NoAutoClose : Popup.CloseOnEscape

    function startEdit() {
        modeReady = false
        const latest = bridge.shared.find(entry => entry.id===localId)
        if (latest) {
            originalSha = latest.sha
            info.text = latest.size
            isNote = !!latest.note
        }
        grid = null
        modes.currentIndex = 0
        invalidateRender()
        markup = ""
        more = turning = retry = false
        pageOffset = section = pageIndex = 0
        editId = localId
        kind = "loading"
        progress = -1
        filePreview.edit(localId)
    }
    Sheet {
        id: warnReaders
        width: Math.min(440,sheet.width)
        property string digest
        ColumnLayout {
            anchors.fill: parent; spacing: 16
            UiText {
                Layout.fillWidth: true; wrapMode: Text.Wrap
                text: qsTr("%1 个节点正在访问。保存会中断访问，是否继续？").arg(sheet.activeReads)
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                AppButton { text: qsTr("取消"); onClicked: warnReaders.close() }
                AppButton {
                    objectName: "continueSave"
                    text: qsTr("继续保存"); kind: warnReaders.digest ? "danger" : "warning"
                    onClicked: { warnReaders.close(); sheet.save(warnReaders.digest,false,"",true) }
                }
            }
        }
    }
    function save(expected = "", reload = false, destination = "", confirmed = false) {
        if (!saveButton.enabled || (!editing && !editableImage)) return
        if (!confirmed && !reload && !destination && activeReads) {
            warnReaders.digest = expected
            warnReaders.open()
            return
        }
        if (editableImage) {
            saving = true
            filePreview.saveImage(editId,originalSha,expected,reload)
            return
        }
        const value = currentText()
        if (!reload && isNote && !value.trim()) return
        saving = true
        filePreview.saveText(editId,originalSha,value,destination,expected,reload,tabular)
    }
    FileDialog {
        id: saveDraft
        title: qsTr("另存为")
        fileMode: FileDialog.SaveFile
        onAccepted: sheet.save("",false,selectedFile)
    }
    Sheet {
        id: conflict
        objectName: "editConflict"
        width: Math.min(570,sheet.width)
        ColumnLayout {
            anchors.fill: parent; spacing: 16
            UiText {
                text: sheet.conflictSha==="missing" ? qsTr("原文件已被删除") : qsTr("原文件已被其他程序修改")
                font.pixelSize: 17
            }
            UiText {
                Layout.fillWidth: true; wrapMode: Text.Wrap
                text: sheet.conflictSha==="missing" ? qsTr("强制保存将重新创建原文件。") :
                      qsTr("重新加载会放弃当前编辑并分享磁盘上的内容。强制保存会用当前编辑覆盖磁盘上的文件。")
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                AppButton {
                    objectName: "reloadText"
                    visible: sheet.conflictSha!=="missing"
                    text: qsTr("重新加载"); kind: "warning"
                    onClicked: { conflict.close(); sheet.save(sheet.conflictSha,true) }
                }
                AppButton {
                    objectName: "overwriteText"
                    text: qsTr("强制保存"); kind: "danger"
                    onClicked: { conflict.close(); sheet.save(sheet.conflictSha) }
                }
            }
        }
    }
    function requestClose() {
        if (saving) return
        if (dirty) discard.open()
        else close()
    }
    readonly property bool confirming: discard.visible || conflict.visible || warnReaders.visible || saveDraft.visible
    Shortcut { sequence: "Ctrl+S"; enabled: sheet.opened && (sheet.editing || sheet.editableImage) && !sheet.confirming; onActivated: sheet.save() }
    Shortcut { sequence: "Escape"; enabled: sheet.opened && sheet.dirty && !sheet.confirming; onActivated: sheet.requestClose() }
    Sheet {
        id: discard
        width: Math.max(400,discardActions.implicitWidth+2*padding)
        ColumnLayout {
            anchors.fill: parent; spacing: 18
            UiText { text: qsTr("放弃未保存的修改？"); font.pixelSize: 17; Layout.fillWidth: true; wrapMode: Text.Wrap }
            RowLayout {
                id: discardActions
                Layout.alignment: Qt.AlignRight
                AppButton { objectName: "keepEditing"; text: qsTr("继续编辑"); onClicked: discard.close() }
                AppButton {
                    objectName: "discardChanges"; text: qsTr("放弃修改"); kind: "danger"
                    onClicked: { discard.close(); sheet.close() }
                }
            }
        }
    }

    function readPage(index) {
        changingPage = true
        pageIndex = index
        body.text = filePreview.page(index)
        changingPage = false
        body.cursorPosition = 0
        scroll.contentItem.contentX = scroll.contentItem.contentY = 0
    }

    function turn(direction) {
        if (turning) return
        const index = pageIndex+direction
        if (kind==="pdf") return goToPage(index)
        if (!rendered && index>=0 && index<pageCount) return readPage(index)
        turning = true
        retry = false
        filePreview.advance(direction)
    }
    function goToPage(index) {
        if (turning || index===pageIndex || index<0 || index>=pageCount) return
        turning = true
        retry = false
        filePreview.showPdfPage(index)
    }

    function show(file) {
        localId = file.id || ""
        modeKey = localId ? "local:" + file.path : "remote:" + file.key
        savedCopy = !localId && !!file.path
        mediaKey = (file.videoType || file.audioType) && (localId || !file.path) ? localId || file.key : ""
        interruption = ""
        resumeAt = 0
        resumePaused = false
        latestMedia = null
        isNote = !!file.note
        imageNote = !!file.imageNote
        editId = isNote || imageNote || file.textFile ? localId : ""
        originalSha = file.sha || ""
        fileName = file.name
        info.text = file.size
        kind = "loading"
        open()
        if (editId) filePreview.edit(editId)
        else filePreview.open(file.id || file.key,file.id ? "" : file.path || "")
    }
    onAboutToHide: {
        modeReady = false
        mediaKey = ""
        // Keep the last frame through the fade while the decoder shuts down.
        if (video.item) video.item.shutdown()
        else video.source = ""
        filePreview.cancelRead()
        filePreview.cancelRender()
    }
    onClosed: {
        video.source = ""
        grid = null
        modes.currentIndex = 0
        markup = ""
        renderStatus = ""
        revision = 0
        documentSize = Qt.size(0,0)
        paintedArea = Qt.rect(0,0,0,0)
        formattedScroll.contentItem.contentX = formattedScroll.contentItem.contentY = 0
        kind = ""
        dirty = false
        editId = localId = conflictSha = initialText = tableSource = ""
        body.text = ""
        pageCount = 0
        progress = -1
        pageIndex = 0
        pageOffset = section = 0
        more = turning = retry = false
        canvas.cancelFlick()
        canvas.zoom = 0
        canvas.contentX = canvas.contentY = 0
        filePreview.clear()
    }
    Connections {
        target: filePreview
        function onImageEdited() { if (sheet.editableImage) sheet.dirty = true }
        function onReadProgress(percent) { sheet.progress = percent }
        function onMediaReady(source,audio) {
            sheet.kind = audio ? "audio" : "video"
            video.setSource("VideoPreview.qml", { mediaUrl: source, audioOnly: audio, fileName: title.text })
        }
        function onPdfPageReady(index,pages) {
            sheet.turning = sheet.retry = false
            sheet.pageCount = pages
            sheet.pageIndex = index
            sheet.kind = "pdf"
            canvas.cancelFlick()
            canvas.contentX = canvas.contentY = 0
        }
        function onRenderReady(status,extent,area,serial) {
            sheet.renderStatus = status
            if (status==="document") {
                sheet.documentSize = extent
                sheet.paintedArea = area
                sheet.revision = serial
                // A scroll or resize may have arrived while this region was painting.
                Qt.callLater(sheet.updateViewport)
            } else if (status==="limited") {
                modes.currentIndex = 0
            }
        }
        function onSectionFailed() {
            sheet.turning = false
            sheet.retry = true
        }
        function onSectionReady(pages,offset,index,more,backwards) {
            const initial = !sheet.segmented
            sheet.turning = sheet.retry = false
            sheet.more = more
            sheet.section = index
            sheet.pageOffset = offset
            sheet.pageCount = pages
            if (initial) return
            sheet.readPage(backwards ? pages-1 : 0)
            sheet.renderStatus = ""
            sheet.revision = 0
            sheet.documentSize = Qt.size(0,0)
            formattedScroll.contentItem.contentX = formattedScroll.contentItem.contentY = 0
            if (sheet.rendered) Qt.callLater(sheet.updateViewport)
        }
        function onReady(kind,pages) {
            if (kind!=="text") {
                modes.currentIndex = 0
                sheet.markup = ""
                sheet.section = sheet.pageOffset = 0
                sheet.more = sheet.turning = sheet.retry = false
                body.text = ""
            }
            sheet.kind = kind
            if (kind==="text") sheet.markup = sheet.isNote ? "" : filePreview.markupFor(sheet.fileName)
            if (sheet.editing) {
                sheet.tableSource = sheet.tabular ? filePreview.fullText() : ""
                sheet.pageCount = sheet.isNote && filePreview.singleEditor() ? 1 : Math.max(1,pages)
                if (sheet.pageCount>1) sheet.readPage(0)
                else {
                    sheet.changingPage = true
                    body.text = filePreview.fullText()
                    sheet.initialText = body.text
                    sheet.changingPage = false
                }
                body.cursorPosition = 0
                scroll.contentItem.contentX = scroll.contentItem.contentY = 0
                sheet.dirty = false
            } else {
                sheet.pageCount = pages
                if (pages) {
                    sheet.readPage(0)
                }
            }
            if (sheet.markup && body.length) {
                const render = sheet.previewModes.get(sheet.modeKey) ?? bridge.renderByDefault
                modes.currentIndex = render ? 1 : 0
            }
            sheet.modeReady = true
            if (sheet.editing && !sheet.rendered) body.forceActiveFocus()
            sheet.refreshHighlight()
        }
    }
    Connections {
        target: bridge
        function onFilesChanged() {
            sheet.checkConflict()
            if (sheet.localId) sheet.checkMedia()
        }
        function onEditSaved(id,status,sha) {
            if (!sheet.saving || sheet.editId!==id) return
            sheet.saving = false
            if (status==="conflict") {
                sheet.conflictSha = sha
                conflict.open()
            } else if (status==="reloaded") {
                sheet.conflictSha = ""
                sheet.originalSha = sha
                sheet.dirty = false
                sheet.startEdit()
            } else if (status==="saved" || status==="exported") sheet.close()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 14
        RowLayout {
            spacing: 12
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                UiText {
                    id: title
                    objectName: "previewTitle"
                    text: sheet.fileName+(sheet.dirty ? " *" : "")
                    Layout.fillWidth: true
                    elide: Text.ElideMiddle
                    font.pixelSize: 18; font.weight: Font.DemiBold
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    UiText {
                        id: origin
                        objectName: "previewOrigin"
                        text: sheet.localId ? qsTr("本机分享") : sheet.savedCopy ?
                              qsTr("已下载 · 本地文件") : qsTr("远程文件 · 网络访问")
                        color: Theme.muted; font.pixelSize: 13
                        elide: Text.ElideRight
                        Layout.maximumWidth: implicitWidth
                    }
                    UiText {
                        id: info
                        visible: !sheet.dirty && parent.width>=origin.implicitWidth+implicitWidth+parent.spacing
                        color: Theme.muted; font.pixelSize: 13
                    }
                    Item { Layout.fillWidth: true }
                }
            }
            ReaderButton {
                objectName: "previewReaders"
                count: sheet.localId ? sheet.readers.length : 0
                onClicked: sheet.inspectReaders({id:sheet.localId,name:sheet.fileName})
            }
            // Keep the tabs anchored when SVG zoom controls appear.
            RowLayout {
                visible: sheet.showImage
                opacity: viewport.pageOpacity
                spacing: 4
                AppButton {
                    objectName: "zoomOut"
                    text: "−"; textSize: 20; tip: qsTr("缩小")
                    onClicked: canvas.step(-1)
                }
                UiText {
                    Layout.minimumWidth: 55
                    horizontalAlignment: Text.AlignHCenter
                    text: Math.round(canvas.factor*100)+"%"
                    color: Theme.text
                }
                AppButton {
                    objectName: "zoomIn"
                    text: "+"; textSize: 20; tip: qsTr("放大")
                    onClicked: canvas.step(1)
                }
                AppButton {
                    objectName: "previewZoom"
                    text: canvas.zoom ? qsTr("适应窗口") : "1:1"
                    kind: "pale"
                    onClicked: canvas.toggleFit()
                }
            }
            TabBar {
                id: modes
                objectName: "previewModes"
                onCurrentIndexChanged: {
                    if (sheet.modeReady && sheet.markup && sheet.renderStatus!=="limited")
                        sheet.previewModes.set(sheet.modeKey,currentIndex===1)
                }
                Binding { target: modes.contentItem; property: "interactive"; value: false }
                Binding { target: modes.contentItem; property: "keyNavigationEnabled"; value: true }
                visible: !!sheet.markup
                Layout.preferredWidth: sheet.width<980 ? 192 : 232; Layout.preferredHeight: 38
                padding: 3; spacing: 0
                property real tabPosition: sheet.rendered ? 1 : 0
                Behavior on tabPosition {
                    enabled: sheet.modeReady && sheet.visible && !!sheet.markup
                    NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic }
                }
                background: Rectangle {
                    radius: 11; color: Theme.field; border.color: Theme.line
                    Rectangle {
                        objectName: "previewTabIndicator"
                        x: modes.padding + modes.tabPosition*width
                        y: modes.padding
                        width: modes.availableWidth/2; height: modes.availableHeight
                        radius: 8; color: Theme.tint
                    }
                }
                component ModeTab: TabButton {
                    id: mode
                    hoverEnabled: true
                    Theme.ButtonCursor {}
                    background: Rectangle {
                        radius: 8; color: "transparent"
                        border.color: mode.visualFocus ? Theme.focus : "transparent"
                    }
                    contentItem: UiText {
                        text: mode.text; horizontalAlignment: Text.AlignHCenter
                        font.weight: mode.checked ? Font.DemiBold : Font.Medium
                        fontSizeMode: Text.HorizontalFit; minimumPixelSize: 11
                        color: mode.checked || mode.hovered ? Theme.accent : Theme.text
                        Behavior on color { Theme.Blend {} }
                    }
                }
                ModeTab { objectName: "previewSourceTab"; text: qsTr("纯文本") }
                ModeTab {
                    objectName: "previewRenderedTab"
                    text: sheet.tabular ? qsTr("表格预览") : qsTr("渲染预览")
                }
            }
            AppButton {
                objectName: "saveDraftAs"
                text: qsTr("另存为")
                visible: sheet.editing && !sheet.isNote && sheet.dirty && !sheet.showImage
                enabled: !sheet.saving
                onClicked: saveDraft.open()
            }
            AppButton {
                objectName: "annotateImage"
                visible: sheet.editableImage
                enabled: !sheet.saving
                glyph: "Pencil"; tip: qsTr("标注")
                onClicked: filePreview.annotate()
            }
            AppButton {
                id: saveButton
                objectName: "saveNote"
                visible: sheet.editing || sheet.editableImage
                enabled: sheet.dirty && !sheet.saving && (!sheet.isNote || sheet.pageCount>1 || body.text.trim().length>0)
                text: qsTr("保存")
                kind: "primary"; tip: text+"  Ctrl+S"
                onClicked: sheet.save()
            }
            AppButton {
                objectName: "copyPreview"
                visible: sheet.kind==="text" && sheet.pageCount>0 || sheet.imageNote && sheet.kind==="image" && !sheet.loadingImage
                glyph: "Copy"; text: sheet.imageNote ? qsTranslate("FilePane","复制图片") : qsTr("复制全文"); kind: "pale"
                iconOnly: sheet.imageNote && sheet.width<910
                onClicked: {
                    if (sheet.imageNote) filePreview.copyImageNote()
                    else if (sheet.editing && sheet.dirty) bridge.copy(sheet.currentText())
                    else filePreview.copyAll()
                }
            }
            AppButton {
                objectName: "closePreview"
                glyph: "Close"; tip: qsTr("关闭")
                enabled: !sheet.saving
                onClicked: sheet.requestClose()
            }
        }
        Card {
            id: viewport
            Layout.fillWidth: true; Layout.fillHeight: true
            color: Theme.field; radius: 12
            clip: !!sheet.markup
            // Share the indicator's progress so a quick reversal continues from its current position.
            readonly property real offset: (sheet.rendered ? 1 : 0) - modes.tabPosition
            readonly property real pageOpacity: 1 - .65*Math.abs(offset)
            component PageShift: Translate { x: Math.round(10*viewport.offset) }
            Loader {
                id: video
                asynchronous: true
                anchors { fill: parent; margins: 10 }
                onStatusChanged: if (status===Loader.Error) sheet.kind = "videoError"
            }
            DesktopScrollView {
                id: scroll
                objectName: "previewScroll"
                contentWidth: Math.max(availableWidth,body.implicitWidth)
                visible: sheet.kind==="text" && !sheet.rendered && (sheet.editing || body.length>0)
                opacity: viewport.pageOpacity
                transform: PageShift {}
                anchors { fill: parent; margins: 12; rightMargin: 2; bottomMargin: 2 }
                rightPadding: 14; bottomPadding: 14
                TextArea {
                    id: body
                    objectName: "previewText"
                    placeholderText: sheet.editing ? qsTr("空文件") : ""
                    placeholderTextColor: Theme.muted
                    readOnly: !sheet.editing || sheet.saving; selectByMouse: true
                    onTextChanged: if (sheet.editing && !sheet.changingPage) {
                        sheet.invalidateRender()
                        const edited = sheet.pageCount>1 ? filePreview.editPage(sheet.pageIndex,text) : text!==sheet.initialText
                        sheet.dirty = sheet.tabular && sheet.tableSource.length<=2*1024*1024 ?
                            filePreview.modified(sheet.pageCount>1 ? filePreview.fullText() : text) : edited
                    }
                    wrapMode: TextEdit.NoWrap; textFormat: TextEdit.PlainText
                    color: Theme.text; selectionColor: Theme.brand; selectedTextColor: "white"
                    font.family: "Consolas"; font.pixelSize: 15
                    padding: 4; background: null
                }
            }
            TableView {
                id: cells
                objectName: "previewTable"
                anchors { fill: parent; margins: 10 }
                visible: sheet.rendered && !!sheet.grid
                opacity: viewport.pageOpacity
                transform: PageShift {}
                clip: true
                reuseItems: false
                model: filePreview.cells
                ScrollInput { view: cells }
                property int selectedRow: -1
                property int selectedColumn: -1
                onVisibleChanged: if (!visible) selectedRow = selectedColumn = -1
                boundsBehavior: Flickable.StopAtBounds
                columnSpacing: 1; rowSpacing: 1
                columnWidthProvider: column => Math.max(156,Math.floor((width-columns+1)/Math.max(1,columns)))
                onWidthChanged: if (visible) forceLayout()
                ScrollBar.vertical: OverlayScrollBar { objectName: "tableVBar" }
                ScrollBar.horizontal: OverlayScrollBar { objectName: "tableHBar" }
                delegate: TextArea {
                    id: cell
                    required property int row
                    required property int column
                    required property string display
                    objectName: "previewCell"+row+"_"+column
                    implicitHeight: Math.max(42,contentHeight+20)
                    text: display
                    color: row===0 ? Theme.accent : Theme.text
                    font.pixelSize: 14
                    font.weight: row===0 ? Font.DemiBold : Font.Normal
                    readonly property bool selected: row===cells.selectedRow && column===cells.selectedColumn
                    property bool editingCell: false
                    selectByMouse: editingCell; activeFocusOnTab: true
                    textFormat: TextEdit.PlainText; wrapMode: TextEdit.Wrap
                    padding: 10
                    selectionColor: Theme.brand; selectedTextColor: "white"
                    readOnly: !editingCell || sheet.saving || !sheet.editing
                    onActiveFocusChanged: {
                        if (activeFocus) {
                            cells.selectedRow = row
                            cells.selectedColumn = column
                        } else finishEdit()
                    }
                    function beginEdit(position) {
                        if (sheet.saving || !sheet.editing) return
                        forceActiveFocus()
                        editingCell = true
                        cursorPosition = position
                        if (bridge.touchInput) Qt.inputMethod.show()
                    }
                    function finishEdit() {
                        if (!editingCell) return
                        deselect()
                        editingCell = false
                    }
                    MouseArea {
                        anchors.fill: parent
                        enabled: !cell.editingCell
                        cursorShape: Qt.ArrowCursor
                        onClicked: cell.forceActiveFocus()
                        onDoubleClicked: mouse => cell.beginEdit(cell.positionAt(mouse.x,mouse.y))
                    }
                    Keys.onPressed: event => {
                        if (inputMethodComposing) return
                        if (!editingCell && event.key===Qt.Key_F2) {
                            beginEdit(length)
                            event.accepted = true
                        } else if (event.key===Qt.Key_Return || event.key===Qt.Key_Enter) {
                            event.accepted = true
                            if (readOnly) return
                            if (event.modifiers & Qt.AltModifier) {
                                const at = selectionStart
                                remove(at,selectionEnd)
                                insert(at,"\n")
                                cursorPosition = at+1
                            } else finishEdit()
                        }
                    }
                    background: Rectangle {
                        color: cell.editingCell ? Theme.field : cell.selected || cell.row===0 ? Theme.tint : Theme.panel
                        border.width: cell.selected ? 2 : 0
                        border.color: cell.editingCell ? Theme.focus : Theme.accent
                        radius: 3
                    }
                    onTextChanged: if (activeFocus && !readOnly && sheet.grid) {
                        Structured.editCell(sheet.grid,row,column,text)
                        sheet.dirty = sheet.sourceDirty || sheet.grid.changes>0
                    }
                    onImplicitHeightChanged: if (activeFocus) Qt.callLater(cells.forceLayout)
                }
            }
            DesktopScrollView {
                id: formattedScroll
                objectName: "renderedScroll"
                visible: sheet.rendered && !sheet.grid && sheet.markup!=="svg" && sheet.renderStatus!=="unsupported"
                opacity: viewport.pageOpacity
                transform: PageShift {}
                anchors { fill: parent; margins: 16; rightMargin: 2; bottomMargin: 2 }
                rightPadding: 14; bottomPadding: 14
                contentWidth: Math.max(availableWidth,sheet.documentSize.width)
                contentHeight: Math.max(availableHeight,sheet.documentSize.height)
                onAvailableWidthChanged: if (visible) Qt.callLater(sheet.updateViewport)
                onAvailableHeightChanged: if (visible) Qt.callLater(sheet.updateViewport)
                Connections {
                    target: formattedScroll.contentItem
                    enabled: formattedScroll.visible
                    function onContentXChanged() { Qt.callLater(sheet.updateViewport) }
                    function onContentYChanged() { Qt.callLater(sheet.updateViewport) }
                }
                Image {
                    objectName: "renderedText"
                    visible: sheet.renderStatus==="document"
                    x: sheet.paintedArea.x; y: sheet.paintedArea.y
                    width: sheet.paintedArea.width; height: sheet.paintedArea.height
                    cache: false
                    source: sheet.revision ? "image://preview/document-"+sheet.revision : ""
                }
            }
            Flickable {
                id: canvas
                visible: sheet.showImage
                opacity: viewport.pageOpacity
                transform: PageShift {}
                anchors { fill: parent; margins: 10 }
                clip: true
                objectName: "imageCanvas"
                // Zero tracks the viewport. Manual zoom uses the decoded image's pixels.
                property real zoom: 0
                readonly property real fit: picture.status===Image.Ready ?
                    Math.min(width/picture.sourceSize.width,height/picture.sourceSize.height) : 1
                readonly property real factor: zoom || fit
                readonly property bool wide: contentWidth>width
                readonly property bool tall: contentHeight>height
                contentWidth: Math.max(width,picture.width)
                contentHeight: Math.max(height,picture.height)
                boundsBehavior: Flickable.StopAtBounds
                flickableDirection: Flickable.AutoFlickIfNeeded

                function zoomAt(value,x,y) {
                    if (picture.status!==Image.Ready) return
                    cancelFlick()
                    // Account for the empty margins when only one axis overflows.
                    const u = (contentX+x-picture.x)/picture.width
                    const v = (contentY+y-picture.y)/picture.height
                    zoom = value
                    contentX = Math.max(0,Math.min(contentWidth-width,u*picture.width-x))
                    contentY = Math.max(0,Math.min(contentHeight-height,v*picture.height-y))
                }
                function step(steps,x=width/2,y=height/2) {
                    const next = factor*Math.pow(1.2,steps)
                    zoomAt(Math.max(Math.min(.1,fit),Math.min(Math.max(16,fit*8),next)),x,y)
                }
                function toggleFit() { zoomAt(zoom ? 0 : 1,width/2,height/2) }
                ScrollInput {
                    id: input
                    view: canvas
                    zoomEnabled: true
                    onZoom: (steps,x,y) => canvas.step(steps,x,y)
                }
                ScrollBar.horizontal: OverlayScrollBar { objectName: "imageHBar" }
                ScrollBar.vertical: OverlayScrollBar { objectName: "imageVBar" }
                Image {
                    id: picture
                    objectName: "previewImage"
                    anchors.centerIn: parent
                    source: sheet.showImage ? "image://preview/"+filePreview.frame : ""
                    cache: false
                    width: Math.max(1,Math.round(sourceSize.width*canvas.factor))
                    height: Math.max(1,Math.round(sourceSize.height*canvas.factor))
                    fillMode: Image.PreserveAspectFit
                    HoverHandler {
                        cursorShape: pan.active || canvas.dragging ? Qt.ClosedHandCursor :
                            canvas.wide || canvas.tall ? Qt.OpenHandCursor : Qt.ArrowCursor
                    }
                    DragHandler {
                        id: pan
                        target: null
                        enabled: !bridge.touchInput && (canvas.wide || canvas.tall)
                        acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad | PointerDevice.Stylus
                        acceptedButtons: Qt.LeftButton
                        onTranslationChanged: delta => input.pan(delta.x,delta.y)
                    }
                    TapHandler { onDoubleTapped: canvas.toggleFit() }
                }
            }
            Column {
                anchors.centerIn: parent; spacing: 16
                visible: sheet.kind==="interrupted"
                UiText {
                    objectName: "playbackInterruption"
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: sheet.interruption==="updated" ? qsTr("文件已更新，当前播放已停止") :
                          sheet.interruption==="deleted" ? qsTr("源文件已删除") :
                          sheet.interruption==="replaced" ? qsTr("源文件已替换") :
                          sheet.interruption==="offline" ? qsTr("连接中断，等待重新连接…") :
                          sheet.interruption==="expired" ? qsTr("分享已到期") : qsTr("分享已取消")
                }
                AppButton {
                    objectName: "openLatest"
                    anchors.horizontalCenter: parent.horizontalCenter
                    visible: !!sheet.latestMedia && !!(sheet.latestMedia.videoType || sheet.latestMedia.audioType || sheet.latestMedia.textFile || sheet.latestMedia.pdfFile || sheet.latestMedia.imageFile)
                    text: qsTr("打开最新版本"); kind: "notice"
                    onClicked: sheet.show(sheet.latestMedia)
                }
            }
            Spinner {
                objectName: "previewSpinner"
                visible: sheet.firstLoad
                width: 32; height: 32
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: message.top
                anchors.bottomMargin: 12
            }
            UiText {
                id: message
                objectName: "previewMessage"
                anchors.centerIn: parent
                anchors.verticalCenterOffset: sheet.firstLoad ? 20 : 0
                opacity: viewport.pageOpacity
                transform: PageShift {}
                width: parent.width-40
                horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                color: Theme.muted
                text: sheet.kind==="loading" && !slowRead.running ? qsTr("读取较慢，可随时关闭预览") :
                      sheet.rendered && sheet.renderStatus==="loading" ? qsTr("正在渲染…") :
                      sheet.firstLoad ? qsTr("正在加载…") :
                      sheet.kind==="unsupported" || (sheet.rendered && sheet.renderStatus==="unsupported") ? qsTr("文件损坏或格式不受支持") :
                      sheet.kind==="videoError" ? qsTr("无法加载播放器") :
                      sheet.kind==="failed" ? qsTr("无法读取文件，文件可能已更改或分享已失效") :
                      sheet.kind==="text" && !sheet.editing && !body.length ? qsTr("空文件") : ""
            }
            Rectangle {
                objectName: "previewDetailStatus"
                visible: sheet.loadingImage || (sheet.repainting && !repaintDelay.running)
                anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: 14 }
                width: detail.implicitWidth+26; height: 34
                radius: 17; color: Theme.panel; border.color: Theme.line
                Row {
                    id: detail
                    anchors.centerIn: parent
                    spacing: 8
                    Spinner { anchors.verticalCenter: parent.verticalCenter }
                    UiText {
                        anchors.verticalCenter: parent.verticalCenter
                        font.pixelSize: 13; color: Theme.text
                        text: sheet.loadingImage ? qsTr("正在加载完整图片…") +
                            (sheet.progress<100 ? " "+sheet.progress+"%" : "") : qsTr("正在渲染…")
                    }
                }
            }
            ProgressBar {
                id: readBar
                visible: sheet.progress>=0
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 12 }
                height: 4; padding: 0
                value: sheet.progress/100
                background: Rectangle { radius: 2; color: Theme.line }
                contentItem: Item {
                    Rectangle {
                        width: parent.width*readBar.visualPosition; height: parent.height
                        radius: 2; color: Theme.accent
                        Behavior on width { NumberAnimation { duration: 120 } }
                    }
                }
            }
        }
        UiText {
            visible: sheet.renderStatus==="limited"
            text: qsTr("无法渲染此文档，已切回纯文本")
            color: Theme.muted
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignHCenter
        }
        RowLayout {
            visible: sheet.rendered ? sheet.segmented && (sheet.markup==="html" || sheet.markup==="markdown")
                                    : sheet.pageCount>1 || sheet.segmented
            Layout.fillWidth: true
            spacing: 12
            Spinner {
                objectName: "previewPageSpinner"
                visible: sheet.turning || (sheet.more && filePreview.readingSection && !sheet.firstLoad)
            }
            UiText {
                objectName: "previewPageHint"
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: sheet.retry ? Theme.errorText : Theme.muted
                text: sheet.retry ? qsTr("读取失败，可再次翻页重试") :
                      sheet.turning ? qsTr("正在加载…") :
                      sheet.firstLoad ? "" :
                      sheet.more && filePreview.readingSection ? qsTr("正在预读后续内容…") :
                      sheet.hasNext ? qsTr("还有内容，请翻页继续") : qsTr("已到末页")
            }
            AppButton {
                objectName: "previewPrevious"
                tip: qsTranslate("FilePane","上一页"); glyph: "Chevron"; rotation: 90
                enabled: !sheet.turning && (sheet.section>0 || (!sheet.rendered && sheet.pageIndex>0))
                onClicked: sheet.turn(-1)
            }
            TextField {
                objectName: "pdfPageNumber"
                visible: sheet.kind==="pdf"
                enabled: !sheet.turning
                Layout.preferredWidth: Math.max(56,String(sheet.pageCount).length*10+24)
                color: Theme.text
                horizontalAlignment: TextInput.AlignHCenter
                selectByMouse: true
                validator: IntValidator { bottom: 1; top: sheet.pageCount }
                background: Rectangle { radius: 6; color: Theme.field; border.color: Theme.line }
                text: String(sheet.pageIndex+1)
                onEditingFinished: {
                    if (acceptableInput) sheet.goToPage(Number(text)-1)
                    text = Qt.binding(() => String(sheet.pageIndex+1))
                }
            }
            UiText {
                visible: sheet.kind==="pdf"
                text: "/ "+sheet.pageCount
                color: Theme.muted
            }
            UiText {
                visible: sheet.kind!=="pdf"
                text: (sheet.rendered ? sheet.section+1 : sheet.pageOffset+sheet.pageIndex+1)+" / "+
                    (sheet.more ? "…" : sheet.rendered ? sheet.section+1 : sheet.pageOffset+sheet.pageCount)
                color: Theme.muted
            }
            AppButton {
                objectName: "previewNext"
                tip: qsTranslate("FilePane","下一页"); glyph: "Chevron"; rotation: -90
                enabled: !sheet.turning && sheet.hasNext
                onClicked: sheet.turn(1)
            }
        }
    }
}
