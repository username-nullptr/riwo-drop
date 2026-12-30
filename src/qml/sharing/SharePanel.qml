import QtQuick
import QtQuick.Layouts
import QtQuick.Controls.Basic
import "../controls"
import "../preview"

ColumnLayout {
    id: side
    spacing: 16
    readonly property bool compact: height<590
    readonly property var info: bridge.session
    readonly property string link: info.link
    component MenuChoice: ListOption {
        id: choice
        Accessible.role: Accessible.RadioButton
        Accessible.checked: checked
        Glyph {
            objectName: choice.objectName+"Mark"
            visible: choice.checked
            name: "Check"; tint: Theme.accent; extent: 16
            anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
        }
    }
    function chooseNetwork() {
        bridge.refreshInterfaces()
        networkMenu.open()
    }
    function interval(n) {
        if (!n) return qsTr("永久")
        if (n%1440===0) return qsTr("%1 天").arg(n/1440)
        if (n%60===0) return qsTr("%1 小时").arg(n/60)
        return qsTr("%1 分钟").arg(n)
    }
    Card {
        Layout.fillWidth: true; Layout.fillHeight: true
        ColumnLayout {
            anchors.fill: parent; anchors.margins: 21
            anchors.topMargin: side.compact ? 14 : 21
            anchors.bottomMargin: side.compact ? 14 : 21
            spacing: side.compact ? 6 : 9
            RowLayout {
                UiText { text: qsTr("网页链接"); font.pixelSize: 18; font.bold: true; Layout.fillWidth: true }
                AppButton {
                    objectName: "renew"
                    enabled: !side.info.busy && !!side.link; glyph: "Rotate"; glyphSize: 20
                    tip: qsTr("重新生成链接，旧链接将失效")
                    onClicked: bridge.renew()
                }
            }
            AppButton {
                id: lan
                objectName: "lan"
                enabled: !side.info.busy
                Layout.fillWidth: true; Layout.preferredHeight: 40
                kind: "pale"; scale: 1
                text: side.info.address || qsTr("选择网页地址")
                tip: qsTr("只选择网页地址，App 在所有直连局域网分享")
                onClicked: side.chooseNetwork()
                contentItem: RowLayout {
                    spacing: 9
                    Glyph {
                        objectName: "lanIcon"
                        name: side.info.networkIcon; tint: lan.iconTint; Layout.leftMargin: 12
                        Layout.preferredWidth: 19; Layout.preferredHeight: 19
                    }
                    UiText {
                        Layout.fillWidth: true; elide: Text.ElideRight
                        text: lan.text; color: lan.ink; font.weight: Font.DemiBold
                    }
                    Glyph {
                        name: "Chevron"; tint: lan.iconTint; Layout.rightMargin: 12
                        Layout.preferredWidth: 17; Layout.preferredHeight: 17
                    }
                }
                ListPopup {
                    id: networkMenu
                    objectName: "networkMenu"
                    readonly property var options: bridge.addressOptions
                    width: 300; x: (lan.width-width)/2; y: lan.height+11
                    onAboutToShow: arrowX = width/2
                    contentItem: DesktopList {
                        implicitHeight: Math.max(1,Math.min(7,networkMenu.options.length))*42
                        clip: true
                        model: networkMenu.options.length ? networkMenu.options : [{ip: "", name: "", id: ""}]
                        delegate: MenuChoice {
                            id: address
                            required property var modelData
                            required property int index
                            objectName: "address"+index
                            width: ListView.view.width; height: 42
                            enabled: !!modelData.ip
                            text: enabled ? modelData.ip+(modelData.name ? "    "+modelData.name : "") :
                                            qsTranslate("TopBar","暂无可用网络")
                            checked: enabled && modelData.id===side.info.adapterId && modelData.ip===side.info.address
                            contentItem: UiText {
                                leftPadding: 10; rightPadding: address.checked ? 30 : 10; elide: Text.ElideRight
                                text: address.text
                            }
                            onClicked: { networkMenu.close(); bridge.start(modelData.ip,modelData.id) }
                        }
                    }
                }
            }
            Item {
                Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumHeight: 74
                Image {
                    id: illustration
                    objectName: "shareImage"
                    readonly property url targetSource: side.link ? "image://art/qr/"+encodeURIComponent(side.link) :
                        "image://art/device/"+Theme.mode
                    // Size the outgoing image by its own source, but retire its link immediately.
                    readonly property bool qr: source.toString().startsWith("image://art/qr/")
                    readonly property bool canZoom: qr && source===targetSource
                    onTargetSourceChanged: if (zoom.visible) zoom.close()
                    anchors.centerIn: parent
                    width: Math.min(parent.width,qr ? 164 : 230)
                    height: Math.min(parent.height,qr ? 164 : 154)
                    source: targetSource
                    Theme.FadeThrough on source {}
                    scale: .94 + .06 * opacity
                    fillMode: Image.PreserveAspectFit
                    cache: false; smooth: !qr
                    TapHandler { enabled: illustration.canZoom; onTapped: zoom.open() }
                    HoverHandler { enabled: illustration.canZoom; cursorShape: Qt.PointingHandCursor }
                }
            }
            Sheet {
                id: zoom
                width: 376
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                ColumnLayout {
                    anchors.fill: parent; spacing: 14
                    RowLayout {
                        UiText {
                            Layout.fillWidth: true; font.pixelSize: 18; font.bold: true
                            text: qsTr("网页链接")
                        }
                        AppButton { objectName: "closeQr"; glyph: "Close"; tip: qsTr("关闭"); onClicked: zoom.close() }
                    }
                    Image {
                        objectName: "largeQr"
                        Layout.preferredWidth: 328; Layout.preferredHeight: 328
                        source: zoom.visible && illustration.canZoom ? illustration.source : ""
                        cache: false; smooth: false
                    }
                    UiText {
                        Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                        text: hint.text; color: Theme.muted
                    }
                }
            }
            UiText {
                id: hint
                Layout.fillWidth: true; Layout.minimumWidth: 0
                horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                font.pixelSize: 13; color: Theme.muted
                text: !side.info.running ? qsTr("开启后，所有直连局域网的 App 均可下载") :
                    !side.link ? qsTr("等待网络恢复，或重新选择地址") :
                    !side.info.uploads ? qsTr("手机扫码下载，上传已关闭") :
                    qsTr("手机连接同一网络，扫码收发文件")
                Theme.FadeThrough on text {}
            }
            UiText {
                // Reserve space before fading in the name so it never overlaps the hint.
                property real expansion: side.info.discoverable ? 1 : 0
                Behavior on expansion { NumberAnimation { duration: Theme.ms; easing.type: Easing.InOutQuad } }
                visible: expansion>0
                opacity: Math.max(0,2*expansion-1)
                Layout.preferredHeight: implicitHeight*expansion
                Layout.topMargin: (expansion-1)*parent.spacing
                Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; elide: Text.ElideMiddle
                font.pixelSize: 13; color: Theme.muted; text: bridge.localName || side.info.address
            }
            Rectangle {
                radius: 10; color: Theme.field; border.color: Theme.line
                Layout.fillWidth: true; Layout.preferredHeight: 42
                RowLayout {
                    anchors { fill: parent; leftMargin: 12; rightMargin: 5 }
                    spacing: 3
                    TextField {
                        objectName: "url"
                        Layout.fillWidth: true; padding: 0; readOnly: true; selectByMouse: true; clip: true
                        font.family: "Consolas"; font.pixelSize: 13
                        text: side.link; placeholderText: qsTr("暂无可用链接")
                        color: Theme.text; placeholderTextColor: Theme.muted
                        Accessible.name: qsTr("网页链接")
                        background: null
                        onTextChanged: cursorPosition=0
                        HoverHandler { id: linkHover }
                        ToolTip.visible: linkHover.hovered && !!text
                        ToolTip.text: text
                    }
                    AppButton {
                        objectName: "copyLink"
                        enabled: !side.info.busy && !!side.link; glyph: "Copy"; iconTint: Theme.activeIcon
                        tip: qsTr("复制完整链接"); onClicked: bridge.copy(side.link,true)
                    }
                }
            }
            AppButton {
                Layout.fillWidth: true; Layout.preferredHeight: 41
                objectName: "previewShare"
                enabled: !side.info.busy && !!side.link; text: qsTr("打开网页版"); glyph: "File"; kind: "pale"
                onClicked: Qt.openUrlExternally(side.link)
            }
        }
    }
    Card {
        id: sharingControls
        objectName: "sharingControls"
        Layout.preferredHeight: durationArea.height + (side.compact ? 22 : 30)
        Layout.fillWidth: true
        Item {
            id: durationArea
            anchors { left: parent.left; leftMargin: 12; right: power.left; rightMargin: 8
                      verticalCenter: parent.verticalCenter }
            height: Math.max(56, duration.contentItem.implicitHeight + 12)
            AppButton {
                id: duration
                objectName: "duration"
                readonly property bool permanent: side.info.minutes === 0
                readonly property string title: qsTr("链接有效期")
                enabled: !side.info.busy
                anchors.fill: parent
                text: side.interval(side.info.minutes)
                scale: 1
                leftPadding: 9
                verticalPadding: (height - contentItem.implicitHeight)/2
                Accessible.name: title + " · " + text + " · " + bridge.remaining
                tip: qsTr("更改有效期会生成新链接")
                onClicked: durations.open()
                contentItem: RowLayout {
                    spacing: 10
                    Rectangle {
                        implicitWidth: 40; implicitHeight: 40; radius: 11; color: Theme.tint
                        Glyph {
                            objectName: "durationIcon"
                            anchors.centerIn: parent
                            name: duration.permanent ? "Infinity" : "Clock"
                            extent: 24; tint: Theme.activeIcon
                        }
                    }
                    Column {
                        id: durationLabels
                        Layout.fillWidth: true; Layout.minimumWidth: 0
                        spacing: 5
                        UiText {
                            objectName: "durationStatus"
                            width: parent.width
                            fontSizeMode: Text.HorizontalFit; minimumPixelSize: 11
                            text: side.info.running && !duration.permanent ? bridge.remaining : duration.title
                            font.pixelSize: 13; color: Theme.muted
                        }
                        RowLayout {
                            id: durationValue
                            spacing: 3
                            UiText {
                                Layout.maximumWidth: durationLabels.width - durationValue.spacing - arrow.width
                                fontSizeMode: Text.HorizontalFit; minimumPixelSize: 11
                                text: duration.text; color: Theme.accent
                                font.weight: Font.DemiBold; font.pixelSize: 15
                            }
                            Glyph {
                                id: arrow
                                name: "Chevron"; tint: Theme.activeIcon
                                Layout.preferredWidth: 16; Layout.preferredHeight: 16
                            }
                        }
                    }
                }
                ListPopup {
                    id: durations
                    objectName: "durations"
                    x: (sharingControls.width-width)/2-durationArea.x; y: -height-13; width: 288
                    arrowBelow: true
                    arrowX: parent.width/2-x
                    property int unit: 1
                    function apply() {
                        if (!amount.acceptableInput) return
                        const minutes = Number(amount.text)*unit
                        close()
                        bridge.setDuration(minutes)
                    }
                    onAboutToShow: {
                        const n = side.info.minutes
                        unit = n && n%1440===0 ? 1440 : n && n%60===0 ? 60 : 1
                        amount.text = n ? String(n/unit) : ""
                    }
                    transformOrigin: Item.Bottom
                    contentItem: ColumnLayout {
                        spacing: 8
                        GridLayout {
                            columns: 2; columnSpacing: 4; rowSpacing: 2
                            Layout.fillWidth: true
                            Repeater {
                                model: [5,15,30,60,120,180,300,0]
                                delegate: MenuChoice {
                                    required property int modelData
                                    objectName: "minutes"+modelData
                                    Layout.fillWidth: true; Layout.preferredWidth: 1
                                    text: side.interval(modelData); checked: side.info.minutes===modelData
                                    onClicked: { durations.close(); bridge.setDuration(modelData) }
                                }
                            }
                        }
                        Rectangle { Layout.fillWidth: true; height: 1; color: Theme.line }
                        UiText { text: qsTr("自定义有效期"); color: Theme.muted; font.pixelSize: 13; Layout.leftMargin: 6 }
                        RowLayout {
                            Layout.fillWidth: true; spacing: 4
                            TextField {
                                id: amount
                                objectName: "durationAmount"
                                Layout.preferredWidth: 72; Layout.preferredHeight: 36
                                horizontalAlignment: TextInput.AlignHCenter
                                selectByMouse: true; maximumLength: 4
                                validator: RegularExpressionValidator { regularExpression: /[1-9][0-9]{0,3}/ }
                                inputMethodHints: Qt.ImhDigitsOnly
                                placeholderText: "1–9999"; color: Theme.ink; placeholderTextColor: Theme.muted
                                Accessible.name: qsTr("自定义有效期")
                                onAccepted: durations.apply()
                                background: Rectangle {
                                    radius: 8; color: Theme.field
                                    border.color: amount.activeFocus ? Theme.focus : Theme.border
                                }
                            }
                            Repeater {
                                model: [1,60,1440]
                                delegate: AppButton {
                                    required property int modelData
                                    objectName: "durationUnit"+modelData
                                    Layout.fillWidth: true; Layout.preferredWidth: 1
                                    text: modelData===1 ? qsTr("分钟") : modelData===60 ? qsTr("小时") : qsTr("天")
                                    textSize: 13
                                    checked: durations.unit===modelData
                                    kind: checked ? "pale" : "plain"
                                    onClicked: durations.unit=modelData
                                }
                            }
                        }
                        AppButton {
                            objectName: "applyDuration"
                            Layout.fillWidth: true; text: qsTr("应用"); kind: "primary"
                            enabled: amount.acceptableInput
                            onClicked: durations.apply()
                        }
                    }
                }
            }
        }
        AppButton {
            id: power
            objectName: "power"
            enabled: !side.info.busy
            anchors { right: parent.right; rightMargin: 21; verticalCenter: parent.verticalCenter }
            width: Math.max(108, implicitWidth); height: 40
            kind: side.info.running ? "border" : "primary"
            glyph: side.info.running ? "Stop" : "Start"
            text: side.info.running ? qsTr("停止分享") : qsTr("开始分享")
            onClicked: bridge.setSharing(!side.info.running)
        }
    }
}
