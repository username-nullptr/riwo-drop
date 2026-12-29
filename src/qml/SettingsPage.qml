import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

Rectangle {
    id: page
    color: Theme.base
    objectName: "settingsPage"
    required property bool trayAvailable
    readonly property bool compactStyle: height < 622
    signal back()
    signal updatesRequested()
    FolderDialog {
        id: folderDialog
        title: qsTr("默认下载路径")
        onAccepted: downloads.setDefaultFolder(selectedFolder)
    }

    component Section: Card {
        id: group
        required property string title
        property string hint: ""
        property bool compact: false
        default property alias content: body.data
        Layout.fillWidth: true
        implicitHeight: body.implicitHeight + (compact ? 28 : 44)
        ColumnLayout {
            id: body
            // Inactive StackLayout pages can have zero width during retranslation.
            anchors.centerIn: parent
            width: Math.max(1, (group.width || header.width) - 48)
            spacing: group.compact ? 12 : 16
            RowLayout {
                Layout.fillWidth: true; spacing: 16
                UiText { text: group.title; font.pixelSize: 18; font.bold: true }
                UiText {
                    visible: !!group.hint
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignRight
                    wrapMode: Text.Wrap; font.pixelSize: 13; color: Theme.muted
                    text: group.hint
                }
            }
        }
    }

    component Choice: AbstractButton {
        id: option
        required property bool selected
        property color surface: Theme.target.field
        hoverEnabled: enabled
        padding: 0
        implicitHeight: 48
        opacity: enabled ? 1 : 0.5
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Accessible.role: Accessible.RadioButton
        Accessible.checked: selected
        onVisualFocusChanged: if (visualFocus) scroll.reveal(option)
        Theme.ButtonCursor {}
        background: Rectangle {
            radius: 12
            color: option.selected ? Theme.target.tint : option.enabled && option.hovered ? Theme.target.hover : option.surface
            border.width: option.selected || option.visualFocus ? 2 : 1
            border.color: option.visualFocus ? Theme.accent : option.selected ? Theme.focus :
                          option.enabled && option.hovered ? Theme.target.border : Theme.target.line
            Behavior on border.color { Theme.Blend {} }
            Behavior on color { Theme.Blend {} }
        }
        contentItem: Item {
            UiText {
                x: 16
                anchors.verticalCenter: parent.verticalCenter
                text: option.text
                font.pixelSize: 15
                font.weight: option.selected ? Font.DemiBold : Font.Normal
                color: option.selected ? Theme.accent : Theme.ink
            }
            Rectangle {
                width: 20; height: 20; radius: 10
                anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                color: option.selected ? Theme.brand : Theme.field
                border.width: 2
                border.color: option.selected ? Theme.brand : Theme.muted
                antialiasing: true
                Glyph {
                    anchors.centerIn: parent; extent: 16; name: "Check"; tint: "white"
                    visible: option.selected
                }
            }
        }
    }
    component Field: TextField {
        id: field
        implicitHeight: 42
        leftPadding: 12; rightPadding: 12
        font.family: Theme.font; font.pixelSize: 15
        color: Theme.ink; placeholderTextColor: Theme.muted
        selectByMouse: true
        background: Rectangle {
            radius: 10; color: Theme.field
            border.color: field.activeFocus ? Theme.focus : Theme.line
        }
        onActiveFocusChanged: if (activeFocus) scroll.reveal(field)
    }
    component ThemeRow: ColumnLayout {
        id: group
        required property string title
        required property string glyph
        default property alias choices: cards.data
        Layout.fillWidth: true
        spacing: page.compactStyle ? 6 : 9
        RowLayout {
            Layout.fillWidth: true
            spacing: 9
            Glyph {
                name: group.glyph; tint: Theme.accent
                Layout.preferredWidth: 21; Layout.preferredHeight: 21
            }
            UiText { text: group.title; font.pixelSize: 16; font.weight: Font.DemiBold }
            Rectangle { Layout.fillWidth: true; Layout.leftMargin: 4; height: 1; color: Theme.line }
        }
        RowLayout {
            id: cards
            Layout.fillWidth: true
            spacing: 14
        }
    }

    component ThemeChoice: Choice {
        id: card
        readonly property var colors: Theme.palettes[objectName]
        implicitHeight: page.compactStyle ? 114 : 134
        surface: Theme.target.panel
        selected: bridge.theme === objectName
        onClicked: bridge.theme = objectName
        contentItem: Item {
            Image {
                id: landscape
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 6 }
                height: card.height - 44
                source: "image://art/preview/" + card.objectName
                sourceSize: Qt.size(Math.max(1,width),Math.max(1,height))
            }
            RowLayout {
                anchors { left: parent.left; right: parent.right; top: landscape.bottom; bottom: parent.bottom
                          leftMargin: 13; rightMargin: 13 }
                spacing: 6
                UiText {
                    objectName: "themeLabel"
                    Layout.fillWidth: true
                    text: card.text
                    font.pixelSize: 14
                    font.weight: card.selected ? Font.DemiBold : Font.Medium
                    color: card.selected ? Theme.accent : Theme.ink
                    fontSizeMode: Text.HorizontalFit; minimumPixelSize: 11
                    elide: Text.ElideRight
                }
                Row {
                    spacing: 4
                    Repeater {
                        model: [card.colors.tint,card.colors.brand,card.colors.ink]
                        Rectangle {
                            required property color modelData
                            width: 11; height: 11; radius: 6
                            color: modelData
                            border.color: Qt.alpha(Theme.ink,.12)
                        }
                    }
                }
            }
            Rectangle {
                anchors { right: parent.right; top: parent.top; margins: 12 }
                width: 22; height: 22; radius: 11
                color: card.colors.brand
                border.width: 2; border.color: "white"
                opacity: card.selected ? 1 : 0
                scale: card.selected ? 1 : .6
                Behavior on opacity { NumberAnimation { duration: Theme.ms } }
                Behavior on scale { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutBack } }
                Glyph { anchors.centerIn: parent; extent: 16; name: "Check"; tint: "white" }
            }
        }
    }

    component NetworkPage: ColumnLayout {
        id: network
        spacing: 16
        property string mode: bridge.proxy.mode
        readonly property bool custom: mode==="http" || mode==="socks5"
        // The proxy fields can take focus before the expanded layout is positioned.
        onHeightChanged: if (custom && server.activeFocus) Qt.callLater(() => scroll.reveal(server))
        function applyProxy() {
            if (custom && (!server.acceptableInput || !port.acceptableInput)) return
            bridge.setProxy(mode, custom ? server.text : bridge.proxy.host,
                            custom ? Number(port.text) : bridge.proxy.port)
        }
        Section {
            title: qsTr("文件传输")
            RowLayout {
                spacing: 12
                UiText { id: transferLabel; text: qsTr("最大同时下载数"); font.weight: Font.DemiBold }
                Item { Layout.fillWidth: true }
                AppButton {
                    objectName: "fewerTransfers"
                    text: "−"; textSize: 20; kind: "border"
                    tip: qsTr("减少并发数")
                    enabled: transfers.value>1
                    onClicked: transfers.applyStep(-1)
                }
                Field {
                    id: transfers
                    objectName: "maxTransfers"
                    Layout.preferredWidth: 68
                    Layout.preferredHeight: 36
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: 16; font.weight: Font.DemiBold
                    Accessible.name: transferLabel.text
                    inputMethodHints: Qt.ImhDigitsOnly
                    validator: RegularExpressionValidator { regularExpression: /[0-9]*/ }
                    text: String(downloads.maxTransfers)
                    readonly property int value: length ?
                        Math.min(downloads.transferLimit,Math.max(1,Number(text))) : downloads.maxTransfers
                    function applyStep(step) {
                        downloads.maxTransfers = Math.min(downloads.transferLimit,Math.max(1,value+step))
                        // Also normalize unchanged values such as empty input or leading zeros.
                        if (text!==String(downloads.maxTransfers))
                            text = Qt.binding(() => String(downloads.maxTransfers))
                    }
                    onEditingFinished: applyStep(0)
                    Keys.onUpPressed: applyStep(1)
                    Keys.onDownPressed: applyStep(-1)
                }
                AppButton {
                    objectName: "moreTransfers"
                    text: "+"; textSize: 20; kind: "border"
                    tip: qsTr("增加并发数")
                    enabled: transfers.value<downloads.transferLimit
                    onClicked: transfers.applyStep(1)
                }
            }
            UiText {
                Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.muted
                text: qsTr("每个客户端可同时下载 1–%1 个文件，上限根据本机逻辑核心数计算。").arg(downloads.transferLimit)
            }
            RowLayout {
                spacing: 12
                UiText { text: qsTr("传输限速"); font.weight: Font.DemiBold }
                Field {
                    id: speed
                    objectName: "speedLimit"
                    Layout.preferredWidth: 136
                    validator: IntValidator { bottom: 0; top: 10000000; locale: "C" }
                    inputMethodHints: Qt.ImhDigitsOnly
                    text: String(bridge.speedLimit)
                    Accessible.name: qsTr("传输限速")
                    function commit() {
                        if (acceptableInput) bridge.speedLimit = Number(text)
                        text = String(bridge.speedLimit)
                    }
                    onEditingFinished: commit()
                    onActiveFocusChanged: if (!activeFocus) commit()
                }
                UiText { text: "KiB/s" }
                UiText {
                    Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.muted
                    text: qsTr("上传和下载各自共享此上限，0 表示不限速。")
                }
            }
        }
        Section {
            title: qsTr("分享链接")
            hint: qsTr("切换协议会生成新的分享链接")
            AppSwitch {
                id: httpsOption
                objectName: "httpsSwitch"
                Layout.fillWidth: true
                onVisualFocusChanged: if (visualFocus) scroll.reveal(httpsOption)
                text: qsTr("启用 HTTPS")
                description: qsTr("使用自签名证书，浏览器可能提示证书不受信任。")
                checked: bridge.https
                onClicked: bridge.https = !bridge.https
            }
            UiText {
                visible: !!bridge.session.fingerprint
                Layout.fillWidth: true; wrapMode: Text.WrapAnywhere; color: Theme.muted
                text: "SHA-256  " + bridge.session.fingerprint
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }
            AppSwitch {
                id: http2Option
                objectName: "http2Switch"
                Layout.fillWidth: true
                onVisualFocusChanged: if (visualFocus) scroll.reveal(http2Option)
                text: qsTr("启用 HTTP/2")
                description: qsTr("兼容 HTTP/1.1。浏览器通常需要同时开启 HTTPS。")
                checked: bridge.http2
                onClicked: bridge.http2 = !bridge.http2
            }
        }
        Section {
            title: qsTr("代理")
            RowLayout {
                spacing: 12
                Repeater {
                    model: [{key:"system",label:qsTr("跟随系统")},{key:"direct",label:qsTr("不使用代理")},
                            {key:"http",label:"HTTP"},{key:"socks5",label:"SOCKS5"}]
                    delegate: Choice {
                        required property var modelData
                        objectName: "proxy_"+modelData.key
                        text: modelData.label
                        selected: network.mode===modelData.key
                        onClicked: {
                            network.mode = modelData.key
                            network.applyProxy()
                            if (network.custom) Qt.callLater(function() {
                                server.forceActiveFocus()
                                scroll.reveal(server)
                            })
                        }
                    }
                }
            }
            RowLayout {
                visible: network.custom
                spacing: 12
                Field {
                    id: server
                    objectName: "proxyHost"
                    Layout.fillWidth: true
                    text: bridge.proxy.host
                    placeholderText: qsTr("代理主机")
                    maximumLength: 253
                    validator: RegularExpressionValidator { regularExpression: /[^\s\/@?#]+/ }
                    onEditingFinished: network.applyProxy()
                }
                Field {
                    id: port
                    objectName: "proxyPort"
                    Layout.preferredWidth: 116
                    text: String(bridge.proxy.port)
                    placeholderText: qsTr("端口")
                    validator: IntValidator { bottom: 1; top: 65535; locale: "C" }
                    onEditingFinished: network.applyProxy()
                }
            }
            UiText {
                Layout.fillWidth: true; color: Theme.muted; wrapMode: Text.Wrap
                text: network.custom && (!server.acceptableInput || !port.acceptableInput)
                      ? qsTr("请填写主机和端口，当前代理设置暂时保持不变。")
                      : qsTr("应用于桌面端新建的清单和文件请求。")
            }
        }
    }

    RowLayout {
        id: header
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(856, page.width - 72)
        height: 72
        spacing: 10
        AppButton { objectName: "back"; glyph: "Back"; glyphSize: 22; tip: qsTr("返回"); onClicked: page.back() }
        UiText { text: qsTr("设置"); font.pixelSize: 25; font.bold: true; Layout.fillWidth: true }
        UiText {
            Layout.maximumWidth: (header.width - tabs.width)/2 - 16
            wrapMode: Text.Wrap
            horizontalAlignment: Text.AlignRight
            text: bridge.saved ? qsTr("设置自动保存") : qsTr("设置保存失败")
            color: bridge.saved ? Theme.muted : (Theme.dark ? "#ff9fae" : "#a12741")
            font.pixelSize: 13
        }
    }

    TabBar {
        id: tabs
        objectName: "settingsTabs"
        Binding { target: tabs.contentItem; property: "interactive"; value: false }
        Binding { target: tabs.contentItem; property: "keyNavigationEnabled"; value: true }
        anchors.centerIn: header
        width: Math.min(448, header.width - 390); height: 42
        padding: 4; spacing: 0
        background: Rectangle {
            radius: 12; color: Theme.panel; border.color: Theme.line
            Rectangle {
                x: tabs.padding + tabs.currentIndex*width
                y: tabs.padding
                width: tabs.availableWidth/tabs.count; height: tabs.availableHeight
                radius: 9; color: Theme.tint
                Behavior on x { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
            }
        }
        component SettingsTab: TabButton {
            id: tab
            hoverEnabled: enabled
            Theme.ButtonCursor {}
            background: Rectangle {
                radius: 9; color: "transparent"
                border.color: tab.visualFocus ? Theme.focus : "transparent"
            }
            contentItem: UiText {
                text: tab.text
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: 15; font.weight: tab.checked ? Font.DemiBold : Font.Medium
                color: tab.checked || tab.hovered ? Theme.accent : Theme.text
                Behavior on color { Theme.Blend {} }
            }
        }
        SettingsTab { objectName: "generalTab"; text: qsTr("常规") }
        SettingsTab { objectName: "networkTab"; text: qsTr("网络") }
        SettingsTab { objectName: "styleTab"; text: qsTr("风格") }
        SettingsTab { objectName: "updatesTab"; text: qsTr("更新") }
    }

    Flickable {
        id: scroll
        objectName: "settingsScroll"
        ScrollInput { view: scroll }
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        contentWidth: width
        contentHeight: sections.height
        flickableDirection: Flickable.VerticalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        pixelAligned: true
        function reveal(item) {
            const top = item.mapToItem(contentItem, 0, 0).y - 12
            const bottom = top + item.height + 24
            if (top < contentY) contentY = Math.max(0, top)
            else if (bottom > contentY + height) contentY = bottom - height
        }
        ScrollBar.vertical: OverlayScrollBar {
            objectName: "settingsScrollBar"
            rightPadding: 10
        }

        StackLayout {
            id: sections
            anchors.horizontalCenter: parent.horizontalCenter
            width: header.width
            currentIndex: tabs.currentIndex
            height: currentIndex===0 ? general.implicitHeight : currentIndex===1 ? (networkPage.item?.implicitHeight || 0)
                    : currentIndex===2 ? style.implicitHeight : updatePage.implicitHeight
            onCurrentIndexChanged: {
                scroll.cancelFlick()
                scroll.contentY = 0
                if (page.visible) fadeIn.restart()
            }
            NumberAnimation on opacity {
                id: fadeIn
                running: false
                from: .35; to: 1; duration: Theme.ms; easing.type: Easing.OutCubic
            }
            ColumnLayout {
                id: general
                readonly property bool compact: bridge.autoStartAvailable && page.height < 640
                spacing: compact ? 12 : 16
                Card {
                    Layout.fillWidth: true
                    implicitHeight: general.compact ? 74 : 88
                    UiText {
                        id: languageTitle
                        anchors { left: parent.left; leftMargin: 24; verticalCenter: parent.verticalCenter }
                        text: qsTr("语言"); font.pixelSize: 18; font.bold: true
                    }
                    ComboBox {
                        id: language
                        objectName: "languagePicker"
                        anchors { right: parent.right; rightMargin: 24; verticalCenter: parent.verticalCenter }
                        width: 304; height: 44
                        leftPadding: 14; rightPadding: 40
                        model: bridge.languageOptions
                        textRole: "name"; valueRole: "code"
                        currentIndex: model.findIndex(entry => entry.code===bridge.language)
                        function label(index) {
                            const entry = model[index]
                            if (!entry) return ""
                            return entry.code==="system" ? qsTr("跟随系统")+"  ·  "+entry.name : entry.name
                        }
                        displayText: label(currentIndex)
                        Accessible.name: languageTitle.text + " · " + displayText
                        onActivated: bridge.language = currentValue
                        onVisualFocusChanged: if (visualFocus) scroll.reveal(language)
                        hoverEnabled: true
                        Theme.ButtonCursor {}
                        background: Rectangle {
                            radius: 10; color: Theme.field
                            border.color: language.visualFocus || language.down ? Theme.focus :
                                          language.hovered ? Theme.border : Theme.line
                        }
                        contentItem: RowLayout {
                            spacing: 10
                            Glyph {
                                name: "Globe"; tint: Theme.activeIcon
                                Layout.preferredWidth: 20; Layout.preferredHeight: 20
                            }
                            UiText {
                                Layout.fillWidth: true
                                text: language.displayText
                                color: Theme.text; font.pixelSize: 15; font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                        }
                        indicator: Glyph {
                            anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                            name: "Chevron"; tint: Theme.activeIcon
                            rotation: language.down ? 180 : 0
                        }
                        popup: ListPopup {
                            objectName: "languagePopup"
                            // The ComboBox handles keyboard navigation and commits the highlighted row.
                            focus: false
                            width: language.width; y: language.height + 12
                            height: Math.min(language.count,8)*42 + 2*padding
                            transformOrigin: Item.Top
                            // Qt also scrolls to the current row when the enter transition finishes.
                            function showSelection() {
                                contentItem.positionViewAtIndex(language.currentIndex, ListView.Center)
                            }
                            onAboutToShow: Qt.callLater(showSelection)
                            onOpened: Qt.callLater(showSelection)
                            contentItem: DesktopList {
                                objectName: "languageList"
                                clip: true
                                model: language.delegateModel
                                currentIndex: language.highlightedIndex
                                highlightMoveDuration: 0
                            }
                        }
                        delegate: ItemDelegate {
                            id: lang
                            required property int index
                            objectName: "language_" + language.model[index].code
                            width: ListView.view.width - 12; height: 42
                            horizontalPadding: 14
                            text: language.label(index)
                            highlighted: language.highlightedIndex===index
                            readonly property bool selected: language.currentIndex===index
                            Accessible.role: Accessible.RadioButton
                            Accessible.checked: selected
                            Theme.ButtonCursor {}
                            background: Rectangle {
                                radius: 9
                                color: lang.selected ? Theme.tint : lang.highlighted ? Theme.hover : "transparent"
                            }
                            contentItem: RowLayout {
                                UiText {
                                    Layout.fillWidth: true
                                    text: lang.text; elide: Text.ElideRight; font.pixelSize: 15
                                    color: lang.selected ? Theme.accent : Theme.ink
                                    font.weight: lang.selected ? Font.DemiBold : Font.Normal
                                }
                                Glyph {
                                    visible: lang.selected
                                    name: "Check"; tint: Theme.activeIcon
                                    Layout.preferredWidth: 18; Layout.preferredHeight: 18
                                }
                            }
                        }
                    }
                }
                AppSwitch {
                    id: startup
                    objectName: "autoStart"
                    visible: bridge.autoStartAvailable
                    Layout.fillWidth: true
                    implicitHeight: general.compact ? 56 : 68
                    leftPadding: 24; rightPadding: 22
                    text: qsTr("开机自启")
                    checked: bridge.autoStart
                    onClicked: bridge.autoStart = !bridge.autoStart
                    onVisualFocusChanged: if (visualFocus) scroll.reveal(startup)
                    background: Card {
                        border.color: startup.visualFocus ? Theme.focus : startup.hovered ? Theme.border : Theme.line
                    }
                }
                Section {
                    compact: general.compact
                    title: qsTr("关闭窗口时")
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 16
                        Choice {
                            objectName: "closeQuit"; text: qsTr("直接退出")
                            selected: !page.trayAvailable || bridge.closeAction==="quit"
                            onClicked: bridge.closeAction="quit"
                        }
                        Choice {
                            objectName: "closeTray"; text: qsTr("最小化到托盘"); enabled: page.trayAvailable
                            selected: page.trayAvailable && bridge.closeAction==="tray"
                            onClicked: bridge.closeAction="tray"
                        }
                    }
                }
                Section {
                    compact: general.compact
                    title: qsTr("默认下载路径")
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 16
                        UiText {
                            objectName: "defaultPath"
                            Layout.fillWidth: true; elide: Text.ElideMiddle
                            text: downloads.defaultPath; color: Theme.text
                            HoverHandler { id: pathHover }
                            ToolTip.visible: truncated && pathHover.hovered
                            ToolTip.text: text
                        }
                        AppButton {
                            id: folderButton
                            objectName: "defaultFolder"
                            enabled: !downloads.progress.busy && !downloads.progress.paused
                            kind: "border"; glyph: "Open"; text: qsTr("更改目录")
                            onVisualFocusChanged: if (visualFocus) scroll.reveal(folderButton)
                            onClicked: { folderDialog.currentFolder = downloads.defaultFolder; folderDialog.open() }
                        }
                    }
                }
            }
            Loader {
                id: networkPage
                active: tabs.currentIndex===1
                sourceComponent: NetworkPage {}
            }
            ColumnLayout {
                id: style
                spacing: page.compactStyle ? 14 : 20
                ThemeRow {
                    title: qsTr("白天"); glyph: "Sun"
                    ThemeChoice { objectName: "Light"; text: qsTr("晴空雪峰") }
                    ThemeChoice { objectName: "Mint"; text: qsTr("青野风车") }
                    ThemeChoice { objectName: "Peach"; text: qsTr("樱花小镇") }
                    ThemeChoice { objectName: "Lagoon"; text: qsTr("碧海白帆") }
                }
                ThemeRow {
                    title: qsTr("黄昏"); glyph: "Sunset"
                    ThemeChoice { objectName: "Dusk"; text: qsTr("赤沙落日") }
                    ThemeChoice { objectName: "Violet"; text: qsTr("紫岚山寺") }
                    ThemeChoice { objectName: "Twilight"; text: qsTr("暮色长桥") }
                    ThemeChoice { objectName: "Harvest"; text: qsTr("金穗田园") }
                }
                ThemeRow {
                    title: qsTr("夜晚"); glyph: "Moon"
                    ThemeChoice { objectName: "Dark"; text: qsTr("银河星台") }
                    ThemeChoice { objectName: "Ocean"; text: qsTr("深海灯塔") }
                    ThemeChoice { objectName: "Rose"; text: qsTr("霓虹都市") }
                    ThemeChoice { objectName: "Aurora"; text: qsTr("极光松林") }
                }
            }
            ColumnLayout {
                id: updatePage
                spacing: 16
                Card {
                    Layout.fillWidth: true
                    implicitHeight: 88
                    RowLayout {
                        anchors { fill: parent; leftMargin: 24; rightMargin: 24 }
                        spacing: 14
                        Image {
                            source: "image://art/logo/"+Theme.mode
                            Layout.preferredWidth: 44; Layout.preferredHeight: 44
                            fillMode: Image.PreserveAspectFit
                        }
                        UiText { text: "Riwo Drop"; font.pixelSize: 19; font.bold: true }
                        UiText { text: "v"+bridge.versions.app; color: Theme.muted }
                        Item { Layout.fillWidth: true }
                        AppButton {
                            objectName: "settingsCheckUpdates"
                            visible: updater.info.configured
                            text: updater.info.version ? qsTranslate("UpdateSheet","发现新版本 %1").arg(updater.info.version)
                                                       : qsTranslate("TopBar","检查更新")
                            glyph: updater.info.version ? "Upgrade" : "Rotate"
                            kind: updater.info.version ? "primary" : "pale"
                            onClicked: page.updatesRequested()
                        }
                    }
                }
                Card {
                    Layout.fillWidth: true
                    implicitHeight: updateChoices.implicitHeight + 44
                    ColumnLayout {
                        id: updateChoices
                        anchors.centerIn: parent
                        width: Math.max(1,(parent.width || header.width)-48)
                        spacing: 20
                        AppSwitch {
                            objectName: "automaticUpdates"
                            Layout.fillWidth: true
                            enabled: updater.info.configured
                            text: qsTr("自动检查更新")
                            description: qsTr("启动约一分钟后检查，之后每 30 分钟检查一次。")
                            checked: updater.automatic
                            onClicked: updater.automatic = !checked
                        }
                        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.line }
                        AppSwitch {
                            objectName: "previewUpdates"
                            Layout.fillWidth: true
                            enabled: updater.info.configured && updater.info.phase!=="downloading" && updater.info.phase!=="preparing"
                            opacity: enabled ? 1 : .5
                            text: qsTr("使用预览版")
                            description: qsTr("检查更新时包含预览版。预览版提供新功能，但可能不够稳定。")
                            checked: updater.previews
                            onClicked: updater.previews = !checked
                        }
                    }
                }
            }
        }
    }
}
