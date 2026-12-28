import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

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
    property string localId: ""
    property bool isNote: false
    property string conflictSha: ""
    property string editId: ""
    property string originalSha: ""
    readonly property bool editing: !!editId && kind==="text"
    property string markup: ""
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
        if (!rendered || !visible || kind!=="text" || renderStatus==="svg" ||
                renderStatus==="limited" || renderStatus==="unsupported") return
        const view = formattedScroll.contentItem
        const rect = Qt.rect(Math.max(0,Math.floor(view.contentX)),Math.max(0,Math.floor(view.contentY)),
                             Math.ceil(formattedScroll.availableWidth),Math.ceil(formattedScroll.availableHeight))
        if (!renderStatus) renderStatus = "loading"
        filePreview.render(markup,bodyFont,Theme.text,rect,Screen.devicePixelRatio)
    }
    readonly property font bodyFont: Qt.font({family: Theme.font,pixelSize: 15})
    onRenderedChanged: {
        if (rendered) {
            if (renderStatus==="limited") renderStatus = ""
            Qt.callLater(updateViewport)
        }
        else if (renderStatus==="loading") {
            filePreview.cancelRender()
            renderStatus = ""
        }
    }
    property string fileName: ""
    property string initialText: ""
    property bool dirty: false
    function checkConflict() {
        if (!editing || !dirty || saving || discard.visible || saveDraft.visible || conflict.visible) return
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
        const latest = bridge.shared.find(entry => entry.id===localId)
        if (latest) {
            originalSha = latest.sha
            info.text = latest.size
            isNote = !!latest.note
        }
        modes.currentIndex = 0
        markup = ""
        more = turning = retry = false
        pageOffset = section = pageIndex = 0
        editId = localId
        kind = "loading"
        progress = -1
        filePreview.edit(localId)
    }
    function save(expected = "", reload = false, destination = "") {
        if (!saveButton.enabled || !editing) return
        const value = pageCount>1 ? filePreview.fullText() : body.text
        if (!reload && isNote && !value.trim()) return
        saving = true
        filePreview.saveText(editId,originalSha,value,destination,expected,reload)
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
                    text: qsTr("重新加载"); kind: "primary"
                    onClicked: { conflict.close(); sheet.save(sheet.conflictSha,true) }
                }
                AppButton {
                    objectName: "overwriteText"
                    text: qsTr("强制保存"); kind: "border"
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
    Shortcut { sequence: "Ctrl+S"; enabled: sheet.opened && sheet.editing && !discard.visible && !conflict.visible && !saveDraft.visible; onActivated: sheet.save() }
    Shortcut { sequence: "Escape"; enabled: sheet.opened && sheet.dirty && !discard.visible && !conflict.visible && !saveDraft.visible; onActivated: sheet.requestClose() }
    Sheet {
        id: discard
        width: 400
        ColumnLayout {
            anchors.fill: parent; spacing: 18
            UiText { text: qsTr("放弃未保存的修改？"); font.pixelSize: 17 }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                AppButton { objectName: "keepEditing"; text: qsTr("继续编辑"); onClicked: discard.close() }
                AppButton {
                    objectName: "discardChanges"; text: qsTr("放弃修改"); kind: "border"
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
        isNote = !!file.note
        editId = isNote ? localId : ""
        originalSha = file.sha || ""
        fileName = file.name
        info.text = file.size
        kind = "loading"
        open()
        filePreview.open(file.id || file.key,file.id ? "" : file.path || "")
    }
    onAboutToHide: {
        // Keep the last frame through the fade while the decoder shuts down.
        if (video.item) video.item.shutdown()
        else video.source = ""
        filePreview.cancelRead()
        filePreview.cancelRender()
    }
    onClosed: {
        video.source = ""
        modes.currentIndex = 0
        markup = ""
        renderStatus = ""
        revision = 0
        documentSize = Qt.size(0,0)
        paintedArea = Qt.rect(0,0,0,0)
        formattedScroll.contentItem.contentX = formattedScroll.contentItem.contentY = 0
        kind = ""
        dirty = false
        editId = localId = conflictSha = initialText = ""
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
            if (sheet.editing) {
                sheet.pageCount = filePreview.singleEditor() ? 1 : pages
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
                body.forceActiveFocus()
            } else {
                sheet.pageCount = pages
                if (pages) {
                    sheet.readPage(0)
                    sheet.markup = filePreview.markupFor(title.text)
                }
            }
        }
    }
    Connections {
        target: bridge
        function onFilesChanged() { sheet.checkConflict() }
        function onTextSaved(id,status,sha) {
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
            UiText {
                id: title
                objectName: "previewTitle"
                text: sheet.fileName+(sheet.dirty ? " *" : "")
                Layout.fillWidth: true
                elide: Text.ElideMiddle
                font.pixelSize: 18; font.weight: Font.DemiBold
            }
            UiText { id: info; visible: !sheet.dirty; color: Theme.muted; font.pixelSize: 13 }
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
                visible: !!sheet.markup
                Layout.preferredWidth: 264; Layout.preferredHeight: 38
                padding: 3; spacing: 0
                property real tabPosition: sheet.rendered ? 1 : 0
                Behavior on tabPosition {
                    enabled: sheet.visible && !!sheet.markup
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
                    HoverHandler { cursorShape: Qt.PointingHandCursor }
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
                    text: sheet.markup==="csv" || sheet.markup==="tsv" ? qsTr("表格预览") :
                          ["json","jsonl","ndjson"].includes(sheet.markup) ? qsTr("格式化预览") : qsTr("渲染预览")
                }
            }
            AppButton {
                objectName: "editText"
                text: qsTr("编辑"); kind: "pale"
                visible: !!sheet.localId && sheet.kind==="text" && !sheet.editing
                onClicked: sheet.startEdit()
            }
            AppButton {
                objectName: "saveDraftAs"
                text: qsTr("另存为")
                visible: sheet.editing && !sheet.isNote && sheet.dirty
                enabled: !sheet.saving
                onClicked: saveDraft.open()
            }
            AppButton {
                id: saveButton
                objectName: "saveNote"
                visible: sheet.editing
                enabled: sheet.dirty && !sheet.saving && (!sheet.isNote || sheet.pageCount>1 || body.text.trim().length>0)
                text: qsTr("保存")
                kind: "primary"; tip: text+"  Ctrl+S"
                onClicked: sheet.save()
            }
            AppButton {
                objectName: "copyPreview"
                visible: sheet.kind==="text" && sheet.pageCount>0
                glyph: "Copy"; text: qsTr("复制全文"); kind: "pale"
                onClicked: sheet.editing && sheet.dirty ?
                    bridge.copy(sheet.pageCount>1 ? filePreview.fullText() : body.text) : filePreview.copyAll()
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
                    readOnly: !sheet.editing || sheet.saving; selectByMouse: true
                    onTextChanged: if (sheet.editing && !sheet.changingPage) {
                        sheet.dirty = sheet.pageCount>1 ? filePreview.editPage(sheet.pageIndex,text) : text!==sheet.initialText
                    }
                    wrapMode: TextEdit.NoWrap; textFormat: TextEdit.PlainText
                    color: Theme.text; selectionColor: Theme.brand; selectedTextColor: "white"
                    font.family: "Consolas"; font.pixelSize: 15
                    padding: 4; background: null
                }
            }
            DesktopScrollView {
                id: formattedScroll
                objectName: "renderedScroll"
                visible: sheet.rendered && sheet.markup!=="svg" && sheet.renderStatus!=="unsupported"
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
