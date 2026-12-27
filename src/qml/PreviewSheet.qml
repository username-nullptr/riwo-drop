import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Sheet {
    id: sheet
    objectName: "previewSheet"
    width: Math.min(1080,Overlay.overlay.width-64)
    height: Math.min(880,Overlay.overlay.height-64)
    property string kind: ""
    property int pageCount: 0
    property int pageIndex: 0
    property string noteId: ""
    property string originalSha: ""
    readonly property bool editing: !!noteId && kind==="text"
    property bool dirty: false
    property bool saving: false
    closePolicy: dirty || saving ? Popup.NoAutoClose : Popup.CloseOnEscape

    function save() {
        if (!saveButton.enabled || !editing) return
        saving = true
        bridge.saveNote(noteId,originalSha,body.text)
    }
    function requestClose() {
        if (saving) return
        if (dirty) discard.open()
        else close()
    }
    Shortcut { sequence: "Ctrl+S"; enabled: sheet.opened && sheet.editing && !discard.visible; onActivated: sheet.save() }
    Shortcut { sequence: "Escape"; enabled: sheet.opened && sheet.dirty && !discard.visible; onActivated: sheet.requestClose() }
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
        pageIndex = index
        body.text = filePreview.page(index)
        body.cursorPosition = 0
        scroll.contentItem.contentX = scroll.contentItem.contentY = 0
    }

    function show(file) {
        noteId = file.note && file.id ? file.id : ""
        originalSha = file.sha || ""
        title.text = file.name
        info.text = file.size
        kind = "loading"
        open()
        filePreview.open(file.id || file.key,file.id ? "" : file.path || "")
    }
    onAboutToHide: video.source = ""
    onClosed: {
        kind = ""
        dirty = false
        noteId = ""
        body.text = ""
        pageCount = 0
        pageIndex = 0
        canvas.cancelFlick()
        canvas.zoom = 0
        canvas.contentX = canvas.contentY = 0
        filePreview.clear()
    }
    Connections {
        target: filePreview
        function onVideoReady(source) {
            sheet.kind = "video"
            video.setSource("VideoPreview.qml", { mediaUrl: source })
        }
        function onReady(kind,pages) {
            sheet.kind = kind
            if (sheet.editing) {
                sheet.pageCount = 1
                body.text = filePreview.fullText()
                body.cursorPosition = 0
                scroll.contentItem.contentX = scroll.contentItem.contentY = 0
                sheet.dirty = false
                body.forceActiveFocus()
            } else {
                sheet.pageCount = pages
                if (pages) sheet.readPage(0)
            }
        }
    }
    Connections {
        target: bridge
        function onNoteSaved(id,ok,exported) {
            if (exported || !sheet.saving || sheet.noteId!==id) return
            sheet.saving = false
            if (ok) sheet.close()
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
                Layout.fillWidth: true
                elide: Text.ElideMiddle
                font.pixelSize: 18; font.weight: Font.DemiBold
            }
            UiText { id: info; visible: !sheet.dirty; color: Theme.muted; font.pixelSize: 13 }
            AppButton {
                id: saveButton
                objectName: "saveNote"
                visible: sheet.editing
                enabled: sheet.dirty && !sheet.saving && body.text.trim().length>0
                text: qsTr("保存")
                kind: "primary"; tip: text+"  Ctrl+S"
                onClicked: sheet.save()
            }
            AppButton {
                objectName: "copyPreview"
                visible: sheet.kind==="text" && sheet.pageCount>0
                glyph: "Copy"; text: qsTr("复制全文"); kind: "pale"
                onClicked: sheet.editing && sheet.dirty ? bridge.copy(body.text) : filePreview.copyAll()
            }
            RowLayout {
                visible: sheet.kind==="image"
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
            AppButton {
                objectName: "closePreview"
                glyph: "Close"; tip: qsTr("关闭")
                enabled: !sheet.saving
                onClicked: sheet.requestClose()
            }
        }
        Card {
            Layout.fillWidth: true; Layout.fillHeight: true
            color: Theme.field; radius: 12
            Loader {
                id: video
                anchors { fill: parent; margins: 10 }
                onStatusChanged: if (status===Loader.Error) sheet.kind = "videoError"
            }
            DesktopScrollView {
                id: scroll
                objectName: "previewScroll"
                contentWidth: Math.max(availableWidth,body.implicitWidth)
                visible: sheet.kind==="text" && (sheet.editing || body.length>0)
                anchors { fill: parent; margins: 12; rightMargin: 2; bottomMargin: 2 }
                rightPadding: 14; bottomPadding: 14
                TextArea {
                    id: body
                    objectName: "previewText"
                    readOnly: !sheet.editing || sheet.saving; selectByMouse: true
                    onTextChanged: if (sheet.editing) sheet.dirty = true
                    wrapMode: TextEdit.NoWrap; textFormat: TextEdit.PlainText
                    color: Theme.text; selectionColor: Theme.brand; selectedTextColor: "white"
                    font.family: "Consolas"; font.pixelSize: 15
                    padding: 4; background: null
                }
            }
            Flickable {
                id: canvas
                visible: sheet.kind==="image"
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
                    source: sheet.kind==="image" ? "image://preview/"+filePreview.frame : ""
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
            UiText {
                objectName: "previewMessage"
                anchors.centerIn: parent
                width: parent.width-40
                horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                color: Theme.muted
                text: sheet.kind==="loading" ? qsTr("正在加载…") :
                      sheet.kind==="large" ? qsTr("文件或图片尺寸过大，无法预览") :
                      sheet.kind==="unsupported" ? qsTr("文件损坏或格式不受支持") :
                      sheet.kind==="videoError" ? qsTr("无法加载视频播放器") :
                      sheet.kind==="failed" ? qsTr("无法读取文件，文件可能已更改或分享已失效") :
                      sheet.kind==="text" && !sheet.editing && !body.length ? qsTr("空文件") : ""
            }
        }
        RowLayout {
            visible: sheet.pageCount>1
            Layout.alignment: Qt.AlignHCenter
            spacing: 12
            AppButton {
                objectName: "previewPrevious"
                tip: qsTranslate("FilePane","上一页"); glyph: "Chevron"; rotation: 90
                enabled: sheet.pageIndex>0
                onClicked: sheet.readPage(sheet.pageIndex-1)
            }
            UiText { text: (sheet.pageIndex+1)+" / "+sheet.pageCount; color: Theme.muted }
            AppButton {
                objectName: "previewNext"
                tip: qsTranslate("FilePane","下一页"); glyph: "Chevron"; rotation: -90
                enabled: sheet.pageIndex+1<sheet.pageCount
                onClicked: sheet.readPage(sheet.pageIndex+1)
            }
        }
    }
}
