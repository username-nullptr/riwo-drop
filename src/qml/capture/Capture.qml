import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "../controls"

Item {
    id: root
    required property var capture
    readonly property var tools: capture.tools
    readonly property string mode: tools.mode
    readonly property rect crop: tools.crop
    readonly property bool hasInk: !["","mosaic","emoji"].includes(mode)
    // Reserve the tallest options panel before a tool is chosen so the
    // same screen position still hits that tool on the second click.
    readonly property real maxOptionsHeight: 2*choices.y + sizePicker.height
        + (choices.columns===1 ? 2*(outlineLabel.height+choices.spacing) : 0)
    readonly property int optionsGap: 12
    readonly property real total: bar.height+optionsGap+maxOptionsHeight+14
    readonly property bool below: crop.bottom+total<height
    readonly property bool above: !below && crop.top>=total
    function clampX(x,w) { return Math.max(4,Math.min(x,width-w-4)) }
    function toggleOption(name,value) {
        const fallback = name==="weight" ? 1 : 0
        capture.setOption(name,tools[name]===value ? fallback : value)
    }
    readonly property bool saveDialogOpen: saveDialog.opened
    PictureSaveDialog { id: saveDialog; sourceWindow: root.capture }

    Rectangle {
        anchors.fill: input
        visible: input.visible
        color: Qt.alpha(Theme.panel,.7)
        border.color: Theme.focus
        radius: 4
    }
    TextEdit {
        id: input
        objectName: "annotation"
        visible: false
        clip: true
        renderType: Text.NativeRendering
        textFormat: TextEdit.PlainText
        wrapMode: TextEdit.Wrap
        selectByMouse: true
        persistentSelection: true
        // The editor's paint layer highlights the selection beneath the outlines.
        selectionColor: "transparent"
        selectedTextColor: "transparent"
        function placeCursor(x,y) { cursorPosition = positionAt(x,y) }
        onTextChanged: root.capture.resizeEditor()
        onSelectionStartChanged: root.capture.textSelectionChanged()
        onSelectionEndChanged: root.capture.textSelectionChanged()
        Keys.onPressed: event => {
            if (event.matches(StandardKey.Undo) || event.matches(StandardKey.Redo)) {
                root.capture.trigger(event.matches(StandardKey.Undo) ? "undo" : "redo")
                event.accepted = true
            }
        }
        Keys.onEscapePressed: root.capture.commitText(true)
    }

    component Panel: Rectangle {
        required property bool shown
        color: Theme.panel; radius: 13; border.color: Theme.border
        enabled: shown
        opacity: shown ? 1 : 0
        visible: opacity>0 || shown
        scale: shown ? 1 : .96
        Behavior on opacity { NumberAnimation { duration: Theme.fadeInMs; easing.type: Easing.OutCubic } }
        Behavior on scale { NumberAnimation { duration: Theme.fadeInMs; easing.type: Easing.OutCubic } }
        MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; hoverEnabled: true }
        // Swallow right clicks above the controls as well as in the panel padding.
        MouseArea { anchors.fill: parent; z: 1; acceptedButtons: Qt.RightButton }
    }
    component Tool: AppButton {
        id: tool
        required property string toolName
        objectName: toolName
        width: text ? fullWidth : 34; height: 34
        glyphSize: 20
        focusPolicy: Qt.NoFocus
        checked: root.mode===toolName
        onCheckedChanged: if (checked) options.activeTool = tool
        onClicked: root.capture.trigger(toolName)
    }
    component Rule: Rectangle {
        width: 1; height: 18
        color: Theme.line
        anchors.verticalCenter: parent.verticalCenter
    }
    Panel {
        id: bar
        objectName: "tools"
        shown: root.tools.visible
        x: root.clampX(root.crop.right-width,width)
        y: root.below ? root.crop.bottom+10 : root.above ? root.crop.top-height-10 : root.height-height-10
        width: groups.implicitWidth+16; height: groups.implicitHeight+12
        Grid {
            id: groups
            x: 8; y: 6; spacing: 4
            columns: drawing.implicitWidth+actions.implicitWidth+28>root.width ? 1 : 2
            Row {
                id: drawing
                spacing: 2
                Tool { toolName: "box"; glyph: "Rectangle"; tip: qsTranslate("drop::Screenshot","矩形") }
                Tool { toolName: "oval"; glyph: "Ellipse"; tip: qsTranslate("drop::Screenshot","椭圆") }
                Tool { toolName: "arrow"; glyph: "Arrow"; tip: qsTranslate("drop::Screenshot","箭头") }
                Tool { toolName: "pen"; glyph: "Pencil"; tip: qsTranslate("drop::Screenshot","画笔") }
                Tool { toolName: "mosaic"; glyph: "Mosaic"; tip: qsTranslate("drop::Screenshot","马赛克") }
                Tool { toolName: "text"; glyph: "Text"; tip: qsTranslate("drop::Screenshot","文字") }
                Tool { toolName: "emoji"; glyph: "Emoji"; tip: qsTranslate("drop::Screenshot","表情") }
                Rule {}
                Tool { toolName: "undo"; glyph: "Undo"; enabled: root.tools.undo; tip: qsTranslate("drop::Screenshot","撤销")+"  Ctrl+Z" }
                Tool { toolName: "redo"; glyph: "Redo"; enabled: root.tools.redo; tip: qsTranslate("drop::Screenshot","重做")+"  Ctrl+Y" }
            }
            Row {
                id: actions
                spacing: 2
                Rule { visible: groups.columns===2 }
                Tool { toolName: "ocr"; glyph: "Ocr"; tip: qsTranslate("drop::Screenshot","提取文字") }
                Tool { toolName: "pin"; glyph: "Pin"; tip: qsTranslate("drop::Screenshot","钉在屏幕上") }
                Tool { toolName: "save"; glyph: "Download"; tip: qsTranslate("drop::Screenshot","另存为")+"  Ctrl+S" }
                Tool {
                    toolName: "share"; glyph: "Plus"; kind: "primary"
                    visible: !root.capture.editing
                    text: qsTranslate("drop::Screenshot","分享")
                }
                Rule {}
                Tool {
                    toolName: "reselect"; glyph: "SelectArea"
                    visible: !root.capture.editing
                    tip: qsTranslate("drop::Screenshot","重新选取")
                }
                Tool {
                    toolName: "cancel"; glyph: "Close"
                    iconTint: Theme.target.dangerFill
                    tip: qsTranslate("drop::Screenshot","取消")+"  Esc"
                }
                Tool {
                    toolName: "done"; glyph: "Check"; kind: "pale"
                    tip: (root.capture.editing ? qsTranslate("drop::Screenshot","完成标注") :
                          qsTranslate("drop::Screenshot","完成并复制"))+"  Enter"
                }
            }
        }
    }

    component Swatch: AppButton {
        id: dot
        required property string option
        required property int value
        property color paint: Theme.ink
        property int diameter: 16
        readonly property bool empty: option==="outline" && value===0
        objectName: (option==="weight" ? "size" : option) + value
        width: 28; height: 32
        focusPolicy: Qt.NoFocus
        checked: root.tools[option]===value
        onClicked: root.toggleOption(option,value)
        contentItem: Item {
            Rectangle {
                anchors.centerIn: parent
                width: 24; height: 24; radius: 12
                color: "transparent"; border.width: 2; border.color: Theme.accent
                opacity: dot.checked ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: Theme.fadeInMs } }
            }
            Rectangle {
                anchors.centerIn: parent
                width: dot.diameter; height: width; radius: width/2
                color: dot.paint
                border.color: Theme.border
                Rectangle {
                    visible: dot.option==="outline" && !dot.empty
                    anchors.centerIn: parent
                    width: 8; height: 8; radius: 4; color: Theme.panel
                }
                Rectangle {
                    visible: dot.empty
                    anchors.centerIn: parent
                    width: 19; height: 2; radius: 1; rotation: -45
                    color: Theme.target.dangerFill
                }
            }
        }
    }
    Panel {
        id: options
        objectName: "options"
        property Item activeTool
        readonly property real toolCenter: bar.x+groups.x+drawing.x
            + (activeTool ? activeTool.x+activeTool.width/2 : 0)
        shown: bar.shown && !!root.mode
        color: "transparent"; border.width: 0
        width: choices.implicitWidth+16; height: choices.implicitHeight+12
        // Keep the panel within the toolbar when possible, but always point at the tool.
        x: root.clampX(Math.max(bar.x,Math.min(Math.round(toolCenter-width/2),bar.x+bar.width-width)),width)
        y: root.below ? bar.y+bar.height+root.optionsGap : bar.y-height-root.optionsGap
        MenuSurface {
            objectName: "optionsSurface"
            anchors.fill: parent
            arrowX: options.toolCenter-options.x
            arrowBelow: !root.below
            // The tip protrudes beyond the panel's normal mouse area.
            MouseArea {
                width: 20; height: 7
                x: parent.arrowX-width/2
                y: parent.arrowBelow ? parent.height : -height
                acceptedButtons: Qt.AllButtons; hoverEnabled: true
            }
        }
        Grid {
            id: choices
            x: 8; y: 6
            columns: root.width < 760 ? 1 : 3
            spacing: 6
            Row {
                visible: root.mode!=="text"
                spacing: 1
                Repeater {
                    model: 3
                    Swatch {
                        required property int index
                        option: "weight"; value: index; diameter: 5+4*index
                        tip: qsTranslate("drop::Screenshot","大小")+" "+(index+1)
                    }
                }
            }
            Row {
                spacing: 6
                visible: root.mode==="text"
                UiText {
                    id: sizeLabel
                    height: 34
                    text: qsTranslate("drop::Screenshot","字号")
                    color: Theme.text
                }
                AppComboBox {
                    id: sizePicker
                    objectName: "fontSize"
                    width: 106; height: 34; menuWidth: 142
                    focusPolicy: Qt.NoFocus
                    Accessible.name: sizeLabel.text
                    model: [8,10,12,14,16,18,20,22,24,26,28,30,32,36,40,44,48,56,64,72,80,96,112,128]
                    label: index => index>=0 ? model[index]+" px" : "—"
                    currentIndex: model.indexOf(root.tools.fontSize)
                    onActivated: root.capture.setOption("fontSize",currentValue)
                    onDownChanged: if (!down && input.visible) input.forceActiveFocus()
                }
            }
            Row {
                visible: root.hasInk
                spacing: 1
                Repeater {
                    model: root.capture.swatches
                    Swatch {
                        required property int index
                        required property string modelData
                        option: "color"; value: index; paint: modelData
                        tip: modelData
                    }
                }
            }
            Row {
                visible: root.hasInk
                spacing: 1
                Rule {}
                UiText {
                    id: outlineLabel
                    height: 32; leftPadding: 6; rightPadding: 6
                    text: qsTranslate("drop::Screenshot","描边")
                    color: Theme.text
                }
                Swatch { option: "outline"; value: 0; paint: "transparent"; tip: qsTranslate("drop::Screenshot","无描边") }
                Repeater {
                    model: root.capture.swatches
                    Swatch {
                        required property int index
                        required property string modelData
                        option: "outline"; value: index+1; paint: modelData
                        tip: outlineLabel.text+" "+modelData
                    }
                }
            }
            Row {
                visible: root.mode==="emoji"
                Repeater {
                    model: root.capture.faces
                    AppButton {
                        required property int index
                        required property string modelData
                        objectName: "emoji"+index
                        width: 34; height: 32; textSize: 19
                        text: modelData
                        checked: root.tools.emoji===index
                        focusPolicy: Qt.NoFocus
                        onClicked: root.toggleOption("emoji",index)
                    }
                }
            }
        }
        Connections {
            target: root
            function onModeChanged() { if (options.shown) switchTool.restart() }
        }
        NumberAnimation {
            id: switchTool
            target: choices; property: "opacity"
            from: .4; to: 1; duration: Theme.fadeInMs; easing.type: Easing.OutCubic
        }
    }

    Popup {
        id: recognition
        objectName: "recognition"
        property bool hasText: false
        modal: true; focus: true; padding: 12
        enter: MenuEnter {}
        exit: MenuExit {}
        background: Rectangle { radius: 13; color: Theme.panel; border.color: Theme.border }
        contentItem: ColumnLayout {
            spacing: 10
            DesktopScrollView {
                Layout.fillWidth: true; Layout.fillHeight: true
                background: Rectangle { color: Theme.field; border.color: Theme.line; radius: 9 }
                TextArea {
                    id: result
                    objectName: "recognitionText"
                    readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap
                    textFormat: TextEdit.PlainText
                    color: Theme.ink; selectionColor: Theme.brand; selectedTextColor: "white"
                    font.family: Theme.font; font.pixelSize: 15
                    padding: 12; rightPadding: 20
                    background: null
                }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                AppButton {
                    id: closeText
                    text: qsTranslate("drop::Screenshot","关闭")
                    onClicked: recognition.close()
                }
                AppButton {
                    id: shareText
                    objectName: "shareText"
                    kind: "pale"; glyph: "Plus"
                    text: qsTranslate("drop::Screenshot","分享")
                    enabled: recognition.hasText
                    onClicked: root.capture.shareRecognition()
                }
                AppButton {
                    objectName: "copyText"
                    kind: "primary"; glyph: "Copy"
                    text: qsTranslate("drop::Screenshot","复制全文")
                    iconOnly: closeText.fullWidth+shareText.fullWidth+fullWidth+2*parent.spacing>recognition.availableWidth
                    enabled: recognition.hasText
                    onClicked: root.capture.copyRecognition()
                }
            }
        }
        Connections {
            target: root.capture
            function onRecognitionStarted(area) {
                recognition.x = area.x
                recognition.y = area.y
                recognition.width = area.width
                recognition.height = area.height
                recognition.hasText = false
                result.text = qsTranslate("drop::Screenshot","正在识别文字…")
                recognition.open()
                result.forceActiveFocus()
            }
            function onRecognitionFinished(text,success) {
                recognition.hasText = success && text.trim().length>0
                result.text = !success ? qsTranslate("drop::Screenshot","识别失败，请检查 OCR 组件和语言文件。") :
                              recognition.hasText ? text : qsTranslate("drop::Screenshot","未识别到文字")
                result.cursorPosition = 0
            }
        }
    }
}
