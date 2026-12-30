import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import "../controls"

Rectangle {
    id: bar
    required property Window host
    required property string preferencesKey
    readonly property bool menuOpen: appMenu.visible
    function closeMenu() { appMenu.close() }
    readonly property var stateData: bridge.session
    readonly property int available: stateData.addresses.length
    readonly property bool disconnected: stateData.running && !stateData.link && !stateData.appCount
    readonly property string networkIcon: stateData.link ? stateData.networkIcon : stateData.statusIcon
    readonly property string networkType: networkIcon==="Wifi" ? "Wi-Fi" :
        networkIcon==="Ethernet" ? qsTr("以太网") :
        networkIcon==="Cellular" ? qsTr("移动网络") : qsTr("局域网")
    readonly property string coverage: available>1 ? qsTr("%1 个可用地址").arg(available) : networkType
    function networkDetails() {
        if (disconnected) return qsTranslate("SharePanel","等待网络恢复，或重新选择地址")
        if (!stateData.running) {
            if (!available) return qsTr("暂无可用网络")
            return available>1 ? coverage : networkType+"  ·  "+stateData.addresses[0]
        }
        if (!stateData.link) return qsTr("网页连接已断开")
        return networkType+"  ·  "+stateData.protocol+"  ·  "+stateData.address+":"+stateData.port
    }
    signal preferences()
    signal help()
    signal about()
    signal updatesRequested()
    signal exitRequested()
    signal minimizeRequested()
    signal toggleMaximized()
    color: Theme.panel
    // In Qt 6.5 Rectangle.radius applies to all corners. Keep the bottom seam straight.
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: bar.radius; color: bar.color }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.line }
    Item {
        objectName: "titleDrag"
        anchors { left: parent.left; right: separator.left; top: parent.top; bottom: parent.bottom }
        DragHandler { target: null; onActiveChanged: if (active) bar.host.startSystemMove() }
        TapHandler { onDoubleTapped: bar.toggleMaximized() }
    }
    WindowControls {
        id: controls
        host: bar.host
        onMinimizeRequested: bar.minimizeRequested()
        onToggleMaximized: bar.toggleMaximized()
        anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
    }
    Rectangle {
        id: separator
        anchors { right: controls.left; rightMargin: 12; verticalCenter: parent.verticalCenter }
        width: 1; height: 24; color: Theme.line
    }
    component MenuEntry: MenuItem {
        id: entry
        required property string glyph
        property string shortcutLabel: ""
        property string badge: ""
        // Size the menu from the labels, independently of the row's assigned width.
        implicitWidth: horizontalPadding*2 + 18 + 12 + caption.implicitWidth
                       + (shortcutLabel ? 12 + hotkey.implicitWidth : 0)
                       + (badge ? 12 + badgeText.implicitWidth + 14 : 0)
        implicitHeight: 40
        horizontalPadding: 12
        hoverEnabled: true
        Theme.ButtonCursor {}
        background: HoverFill { active: entry.highlighted || entry.down }
        contentItem: RowLayout {
            spacing: 12
            Glyph {
                name: entry.glyph
                tint: entry.highlighted ? Theme.activeIcon : Theme.icon
                Layout.preferredWidth: 18; Layout.preferredHeight: 18
            }
            UiText {
                id: caption
                Layout.fillWidth: true
                text: entry.text
                color: entry.highlighted ? Theme.accent : Theme.ink
            }
            UiText {
                id: hotkey
                visible: !!entry.shortcutLabel
                text: entry.shortcutLabel; color: Theme.muted; font.pixelSize: 12
            }
            Rectangle {
                objectName: entry.objectName+"Badge"
                visible: !!entry.badge
                implicitWidth: badgeText.implicitWidth+14; implicitHeight: 21
                radius: 7; color: Theme.brand
                UiText {
                    id: badgeText
                    anchors.centerIn: parent
                    text: entry.badge; color: "white"
                    font.pixelSize: 12; font.weight: Font.DemiBold
                }
            }
        }
    }
    RowLayout {
        id: actions
        clip: true
        anchors { left: parent.left; leftMargin: 28; right: separator.left; rightMargin: 12;
                  top: parent.top; bottom: parent.bottom }
        onVisibleChanged: if (!visible && appMenu.visible) appMenu.close()
        spacing: bar.width<1000 ? 8 : 12
        Image { source: "image://art/logo/"+Theme.mode; Layout.preferredWidth: 39; Layout.preferredHeight: 39 }
        UiText { text: "Riwo Drop"; font.family: "Segoe UI"; font.bold: true; font.pixelSize: 24 }
        AppButton {
            id: updateBadge
            objectName: "updateBadge"
            visible: !!updater.info.version
            glyph: "Upgrade"; glyphSize: 20; kind: "primary"
            text: badgeLabel.elidedText
            TextMetrics {
                id: badgeLabel
                text: qsTr("新版")+" "+updater.info.version
                font.family: Theme.font; font.pixelSize: updateBadge.textSize; font.weight: Font.DemiBold
                elide: Text.ElideRight; elideWidth: 180
            }
            tip: qsTranslate("UpdateSheet","发现新版本 %1").arg(updater.info.version)
            Accessible.name: tip
            onClicked: bar.updatesRequested()
        }
        Item { Layout.fillWidth: true }
        RowLayout {
            id: network
            Layout.minimumWidth: 0; Layout.fillWidth: false
            spacing: 11
            readonly property color indicator: bar.stateData.running && (!bar.stateData.link || !bar.stateData.appCount) ?
                (Theme.dark ? "#ffc777" : "#94520a") : bar.stateData.running ? Theme.accent : Theme.muted
            Rectangle {
                implicitWidth: 36; implicitHeight: 36; radius: 11
                color: bar.stateData.running ? Theme.target.tint : Theme.target.field
                Behavior on color { Theme.Blend {} }
                Glyph {
                    anchors.centerIn: parent
                    name: bar.networkIcon; extent: 21; tint: network.indicator
                    Theme.FadeThrough on source {}
                }
                Rectangle {
                    anchors { right: parent.right; bottom: parent.bottom; margins: -2 }
                    width: 12; height: 12; radius: 6
                    border.width: 2; border.color: Theme.panel; color: network.indicator
                    Behavior on color { Theme.Blend {} }
                }
            }
            ColumnLayout {
                Layout.minimumWidth: 0; Layout.preferredWidth: implicitWidth
                Behavior on Layout.preferredWidth {
                    NumberAnimation { id: resizeLabels; duration: Theme.fadeInMs; easing.type: Easing.OutCubic }
                }
                // Reveal the text as the column grows without moving an ellipsis on every frame.
                clip: resizeLabels.running
                spacing: 3
                UiText {
                    id: status
                    objectName: "networkStatus"
                    Layout.fillWidth: true; elide: resizeLabels.running ? Text.ElideNone : Text.ElideRight
                    text: bar.disconnected ? qsTr("分享网络已断开") :
                          !bar.stateData.running ? qsTr("分享已停止") :
                          bar.stateData.appCount ? qsTr("App 分享中 · %1 个地址").arg(bar.stateData.appCount) :
                          qsTr("自动发现不可用")
                    font.pixelSize: 14; font.weight: Font.DemiBold
                    color: bar.stateData.running ? network.indicator : Theme.text
                    Behavior on color { Theme.Blend {} }
                    Theme.FadeThrough on text {}
                }
                UiText {
                    id: details
                    objectName: "networkDetails"
                    Layout.fillWidth: true; elide: resizeLabels.running ? Text.ElideNone : Text.ElideRight
                    text: bar.networkDetails()
                    font.pixelSize: 12; color: Theme.muted
                    Behavior on color { Theme.Blend {} }
                    Theme.FadeThrough on text {}
                }
            }
            HoverHandler { id: networkHover }
            ToolTip.visible: networkHover.hovered && (bar.available>0 || status.truncated || details.truncated)
            ToolTip.delay: 450
            ToolTip.text: [status.text,details.text,...bar.stateData.adapters].join("\n")
        }
        Rectangle {
            Layout.leftMargin: 6; Layout.rightMargin: 6
            implicitWidth: 1; implicitHeight: 26; color: Theme.line
        }
        Row {
            id: connections
            readonly property string summary: qsTr("%1 个连接").arg(bar.stateData.clients)
            Layout.preferredHeight: 36
            spacing: 6
            Accessible.role: Accessible.StaticText
            Accessible.name: summary
            Glyph { name: "People"; anchors.verticalCenter: parent.verticalCenter }
            UiText {
                objectName: "connectionCount"
                anchors.verticalCenter: parent.verticalCenter
                text: String(bar.stateData.clients)
                color: Theme.muted; font.pixelSize: 14; font.weight: Font.Medium
                Accessible.ignored: true
            }
            HoverHandler { id: connectionHover }
            ToolTip.visible: connectionHover.hovered
            ToolTip.delay: 450
            ToolTip.text: summary
        }
        AppButton {
            id: menuButton
            objectName: "menuButton"
            Layout.leftMargin: 4
            implicitWidth: 36; implicitHeight: 36
            // The popup is positioned in button coordinates. Keep this anchor stationary.
            scale: 1
            tip: qsTr("菜单"); glyph: "Menu"; glyphSize: 21
            checked: appMenu.visible
            onClicked: appMenu.open()
            background: Rectangle {
                radius: 9
                color: menuButton.checked || menuButton.down ? Theme.tint :
                       menuButton.hovered ? Theme.hover : "transparent"
                border.color: menuButton.visualFocus ? Theme.focus : "transparent"
            }
            Menu {
                id: appMenu
                objectName: "appMenu"
                x: (menuButton.width-width)/2
                y: menuButton.height + 13
                width: Math.max(208,2*Math.ceil(Math.max(checkUpdates.implicitWidth,preferencesEntry.implicitWidth)/2)+2*padding)
                padding: 7
                modal: true
                dim: true
                focus: true
                transformOrigin: Item.Top
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                background: MenuSurface {}
                Overlay.modal: MenuSurface.Shade {}
                enter: MenuEnter {}
                exit: MenuExit {}
                MenuEntry {
                    id: preferencesEntry
                    objectName: "preferences"
                    text: qsTr("首选项"); glyph: "Gear"; shortcutLabel: bar.preferencesKey
                    onTriggered: bar.preferences()
                }
                MenuEntry {
                    objectName: "help"
                    text: qsTr("帮助"); glyph: "Help"
                    onTriggered: bar.help()
                }
                MenuEntry {
                    id: checkUpdates
                    objectName: "checkUpdates"
                    visible: updater.info.configured
                    enabled: visible
                    text: qsTr("检查更新"); glyph: updater.info.version ? "Upgrade" : "Rotate"
                    badge: updater.info.version ? qsTr("新版") : ""
                    Accessible.name: updater.info.version ? text+" · "+updater.info.version : text
                    onTriggered: bar.updatesRequested()
                }
                MenuEntry {
                    objectName: "about"
                    text: qsTr("关于"); glyph: "Info"
                    onTriggered: bar.about()
                }
                MenuSeparator {
                    horizontalPadding: 12; verticalPadding: 5
                    contentItem: Rectangle { implicitHeight: 1; color: Theme.line }
                }
                MenuEntry {
                    objectName: "exit"
                    text: qsTr("退出"); glyph: "Quit"
                    onTriggered: bar.exitRequested()
                }
            }
        }
    }
}
