import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Card {
    id: pane
    objectName: "filePane"
    required property int tab
    property real pagePosition: tab
    Behavior on pagePosition { NumberAnimation { duration: Theme.ms; easing.type: Easing.InOutCubic } }
    signal selectTab(int index)
    signal save(var file)
    signal downloadTo(var file)
    signal deleteCopy(var file)
    signal deleteCopies(var ids, bool all)
    signal downloadBatchTo(var keys, bool all)
    required property bool shortcutsEnabled
    readonly property bool keysEnabled: enabled && shortcutsEnabled && !preview.visible && !actions.visible && !destination.visible
    component BatchButton: AppButton {
        property bool destructive: false
        implicitHeight: 32
        implicitWidth: iconOnly ? 32 : fullWidth-4
        glyphSize: 16; textSize: 13
        ink: destructive ? (Theme.dark ? "#ffadb4" : "#b52940") :
             hot || kind==="pale" ? Theme.accent : Theme.text
        iconTint: ink
        readonly property color danger: Theme.dark ? "#ff7181" : "#db3048"
        baseFill: destructive ? Qt.alpha(danger,.11) :
                  kind==="pale" ? Theme.target.tint : Qt.alpha(Theme.ink,Theme.dark ? .08 : .06)
        hoverFill: destructive ? Qt.alpha(danger,.1) : Theme.hover
        hoverDuration: 120
    }
    component SelectionBox: Rectangle {
        required property bool marked
        Accessible.role: Accessible.CheckBox
        Accessible.checked: marked
        implicitWidth: 20; implicitHeight: 20; radius: 6
        color: marked ? Theme.brand : Theme.field
        border.width: 2
        border.color: marked ? color : Theme.muted
        Glyph { anchors.centerIn: parent; name: "Check"; extent: 16; visible: parent.marked; tint: "white" }
    }
    readonly property var progress: downloads.progress
    readonly property int pageSize: 50
    function canDownload(file, repeatNotes = true) {
        return !file.running && (!file.path || (repeatNotes && (!!file.note || !!file.imageNote)))
    }
    function canPreview(file) { return !file.missing && !file.review && !(file.path && file.localState) && !!(file.note || file.textFile || file.imageFile || file.videoType || file.audioType || file.pdfFile) }
    // Qt 6.5 keeps one tooltip per window. Its anchor can disappear with its delegate.
    Component.onCompleted: {
        const tip = pane.ToolTip.toolTip
        tip.x = Qt.binding(() => {
            const anchor = tip.parent
            return anchor ? (anchor.width-tip.implicitWidth)/2 : 0
        })
    }
    readonly property var counts: [bridge.shared.length, downloads.files.length, downloads.active.length,
                                   downloads.finished.length]
    Item {
        id: tabs
        x: 12; y: 4; width: parent.width-24; height: 58
        readonly property real historyWidth: 42
        readonly property real pageWidth: (width-historyWidth)/4
        Repeater {
            model: [qsTr("本机分享"),qsTr("外部分享"),qsTr("正在下载"),qsTr("已下载"),qsTr("传输记录")]
            delegate: AbstractButton {
                id: tabButton
                required property int index
                required property string modelData
                objectName: "tab"+index
                text: modelData
                x: index*tabs.pageWidth
                height: tabs.height
                width: index===4 ? tabs.historyWidth : tabs.pageWidth
                hoverEnabled: enabled
                onClicked: pane.selectTab(index)
                readonly property int total: pane.counts[index] || 0
                readonly property bool highlighted: index===pane.tab || hovered || visualFocus
                readonly property string speed: index===2 ? pane.progress.totalSpeed : ""
                Accessible.name: modelData+(total ? " · "+qsTr("共 %1 项").arg(total) : "")+
                                 (speed ? " · "+speed : "")
                ToolTip.visible: hovered && (total || index===4 || tabText.truncated)
                ToolTip.delay: 450
                ToolTip.text: Accessible.name
                contentItem: Item {
                    Row {
                        visible: tabButton.index<4
                        anchors.centerIn: parent
                        anchors.verticalCenterOffset: tabButton.speed ? -9 : 0
                        spacing: 6
                        UiText {
                            id: tabText
                            anchors.verticalCenter: parent.verticalCenter
                            width: Math.min(implicitWidth,tabButton.width-8-(badge.visible ? badge.width+6 : 0))
                            text: tabButton.text
                            horizontalAlignment: Text.AlignHCenter
                            font.pixelSize: pane.width<590 ? 14 : 15
                            fontSizeMode: Text.HorizontalFit; minimumPixelSize: 11; elide: Text.ElideRight
                            font.weight: Font.DemiBold
                            color: tabButton.highlighted ? Theme.accent : Theme.muted
                            Behavior on color { ColorAnimation { duration: Theme.ms } }
                        }
                        Rectangle {
                            id: badge
                            anchors.verticalCenter: parent.verticalCenter
                            visible: tabButton.total>0
                            height: 21; radius: height/2
                            width: Math.max(height,badgeText.implicitWidth+12)
                            color: tabButton.highlighted ? Theme.tint : Theme.field
                            UiText {
                                id: badgeText
                                objectName: "tabCount"+tabButton.index
                                anchors.centerIn: parent
                                text: tabButton.total>99 ? "99+" : String(tabButton.total)
                                color: tabText.color
                                font.pixelSize: 12; font.weight: Font.DemiBold
                            }
                        }
                    }
                    UiText {
                        objectName: tabButton.index===2 ? "totalDownloadSpeed" : ""
                        visible: !!tabButton.speed
                        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 8 }
                        width: parent.width-4
                        horizontalAlignment: Text.AlignHCenter
                        font.pixelSize: 12; font.weight: Font.DemiBold
                        fontSizeMode: Text.HorizontalFit; minimumPixelSize: 10
                        text: tabButton.speed ? "↓ "+tabButton.speed : ""
                        color: Theme.accent
                    }
                    Glyph { visible: tabButton.index===4; name: "Clock"; tint: tabText.color; anchors.centerIn: parent }
                }
                Theme.ButtonCursor {}
            }
        }
    }
    Rectangle { x: 1; y: 62; width: parent.width-2; height: 1; color: Theme.line }
    Rectangle {
        objectName: "tabMarker"
        y: 59; height: 3; radius: 1.5; color: Theme.accent
        // Only pagePosition animates. Track every layout frame, including a resize mid-swipe.
        x: tabs.x + pane.pagePosition*tabs.pageWidth
        width: tabs.pageWidth + Math.max(0,pane.pagePosition-3)*(tabs.historyWidth-tabs.pageWidth)
    }
    Item {
        anchors { fill: parent; topMargin: 63; bottomMargin: 12 }
        clip: true
        Repeater {
            model: 5
            delegate: Item {
                id: page
                required property int index
                readonly property var entries: index===0 ? bridge.shared : index===1 ? downloads.files :
                    index===2 ? downloads.active : index===3 ? downloads.finished : bridge.events
                readonly property int total: entries.length
                readonly property int pageCount: Math.max(1,Math.ceil(total/pane.pageSize))
                property int currentPage: 1
                readonly property int offset: (currentPage-1)*pane.pageSize
                onPageCountChanged: if (currentPage>pageCount) currentPage = pageCount
                onCurrentPageChanged: {
                    if (actions.opened && actions.pageIndex===index) actions.close()
                    Qt.callLater(list.positionViewAtBeginning)
                }
                objectName: "listPage"+index
                property bool selecting: false
                property string anchorKey: ""
                property var selected: new Set()
                function key(file) {
                    return index===0 ? file.id : index===3 ? file.recordId : file.key
                }
                readonly property var keys: entries.map(file => page.key(file))
                readonly property var selection: selecting ? entries.filter(file => page.selected.has(page.key(file))) : []
                readonly property var chosen: selection.map(file => page.key(file))
                readonly property var downloadable: index===1 ?
                    (selecting ? selection : entries).filter(f => pane.canDownload(f, selecting)).map(f => f.key) : []
                onKeysChanged: {
                    if (!keys.length) finishSelection()
                    else {
                        if (anchorKey && !keys.includes(anchorKey)) anchorKey = ""
                        if (selecting) selected = new Set(keys.filter(k => selected.has(k)))
                    }
                }
                function finishSelection() {
                    selecting = false
                    selected = new Set()
                    anchorKey = ""
                }
                function selectAll() {
                    selecting = true
                    selected = new Set(keys)
                }
                function pick(file, modifiers) {
                    const id = key(file)
                    const ctrl = modifiers & Qt.ControlModifier
                    const shift = modifiers & Qt.ShiftModifier
                    if (!selecting && !ctrl && !shift) {
                        anchorKey = id
                        return
                    }
                    const at = keys.indexOf(id)
                    if (at<0) return
                    selecting = true
                    const next = new Set(shift && !ctrl ? [] : selected)
                    if (shift) {
                        if (!anchorKey) anchorKey = keys[offset]
                        const from = keys.indexOf(anchorKey)
                        for (let i=Math.min(at,from); i<=Math.max(at,from); ++i) next.add(keys[i])
                    } else {
                        anchorKey = id
                        if (next.has(id)) next.delete(id)
                        else next.add(id)
                    }
                    selected = next
                }
                Shortcut {
                    sequence: StandardKey.SelectAll
                    enabled: page.active && page.total>0 && pane.keysEnabled
                    onActivated: page.selectAll()
                }
                Shortcut {
                    sequence: "Escape"
                    enabled: page.active && page.selecting && pane.keysEnabled
                    onActivated: page.finishSelection()
                }
                readonly property bool active: pane.tab===index
                onActiveChanged: if (!active) finishSelection()
                width: parent.width; height: parent.height
                enabled: active
                visible: Math.abs(index-pane.pagePosition)<1
                x: width*(index-pane.pagePosition)
                ColumnLayout {
                    anchors.centerIn: parent
                    visible: opacity>0
                    opacity: !page.total && page.index<4 ? 1 : 0
                    Behavior on opacity { NumberAnimation { duration: Theme.ms; easing.type: Easing.InOutQuad } }
                    spacing: 7
                    Image {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: 144; Layout.preferredHeight: 96
                        fillMode: Image.PreserveAspectFit
                        source: "image://art/box/"+Theme.mode+(page.index ? "/inbox" : "/shared")
                    }
                    UiText {
                        Layout.alignment: Qt.AlignHCenter
                        color: Theme.text; font.pixelSize: 16; font.weight: Font.DemiBold
                        text: [bridge.session.preparing ? qsTr("正在处理文件…") : qsTr("暂无本机分享"),
                               qsTr("暂无外部分享"),qsTr("没有正在下载的文件"),qsTr("暂无下载记录")][page.index] || ""
                    }
                    UiText {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.maximumWidth: pane.width-52
                        wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
                        color: Theme.muted; font.pixelSize: 13
                        visible: page.index<2
                        text: page.index ? qsTr("同一局域网内的分享会自动出现在这里") :
                            qsTr("选择文件或新建文字便签，开始第一次分享")
                    }
                }
                RowLayout {
                    id: batch
                    visible: page.total>0
                    x: tabs.x; width: tabs.width-8; height: 46; spacing: 8
                    readonly property bool hasSelection: page.chosen.length>0
                    readonly property bool compactTasks: allButton.fullWidth+batchCount.implicitWidth+
                        pauseButton.fullWidth+resumeButton.fullWidth+cancelButton.fullWidth+80>width
                    BatchButton {
                        id: allButton
                        objectName: "selectAll"+page.index
                        visible: page.selecting
                        text: page.chosen.length===page.total ? qsTr("取消全选") : qsTr("全选")
                        kind: "pale"
                        onClicked: {
                            if (page.chosen.length===page.total) page.selected = new Set()
                            else page.selectAll()
                        }
                    }
                    UiText {
                        id: batchCount
                        objectName: "batchCount"+page.index
                        Layout.fillWidth: true; Layout.leftMargin: 6
                        color: page.selecting ? Theme.accent : Theme.muted
                        font.pixelSize: 13; elide: Text.ElideRight
                        text: page.selecting ? qsTr("已选 %1").arg(page.chosen.length) :
                            page.index===1 || page.index===2 ?
                            qsTr("传输中 %1 / %2").arg(pane.progress.count).arg(downloads.maxTransfers) :
                            qsTr("共 %1 项").arg(page.total)
                    }
                    BatchButton {
                        objectName: "multiSelect"+page.index
                        visible: !page.selecting
                        text: qsTr("多选"); glyph: "SelectArea"
                        onClicked: page.selecting = true
                    }
                    BatchButton {
                        objectName: page.index===0 ? "unshareSelected" : ""
                        visible: page.selecting && page.index===0
                        text: qsTr("取消分享"); enabled: batch.hasSelection
                        onClicked: {
                            const ids = page.chosen
                            page.finishSelection()
                            for (const id of ids) bridge.remove(id)
                        }
                    }
                    Rectangle {
                        visible: page.index===1
                        enabled: page.downloadable.length>0
                        implicitWidth: primary.width+divider.width+arrow.width; implicitHeight: 32
                        radius: 8; color: Theme.tint
                        AppButton {
                            id: primary
                            objectName: page.index===1 ? "downloadAll" : ""
                            text: page.selecting ? qsTr("下载") : qsTr("全部下载")
                            glyph: "Download"; kind: "pale"; height: parent.height; textSize: 13; glyphSize: 16
                            tip: page.selecting ? "" : qsTr("将所有页面中未下载的文件加入队列")
                            onClicked: {
                                if (page.selecting) {
                                    downloads.startMany(page.downloadable)
                                    page.finishSelection()
                                } else downloads.startAll()
                            }
                        }
                        Rectangle {
                            id: divider
                            anchors.left: primary.right; anchors.verticalCenter: parent.verticalCenter
                            width: 1; height: 18; color: Theme.accent; opacity: .35
                        }
                        AppButton {
                            id: arrow
                            objectName: page.index===1 ? "downloadAllMenu" : ""
                            anchors.left: divider.right; height: parent.height
                            glyph: "Chevron"; kind: "pale"
                            tip: page.selecting ? qsTr("下载至") : qsTr("全部下载至")
                            onClicked: {
                                destination.sourcePage = page
                                const point = mapToItem(pane,width/2,height)
                                destination.x = point.x-destination.width+width/2
                                destination.y = point.y+10
                                destination.open()
                            }
                        }
                    }
                    BatchButton {
                        id: pauseButton
                        objectName: page.index===2 ? "pauseSelected" : ""
                        visible: page.selecting && page.index===2
                        enabled: visible && page.selection.some(f => !f.paused)
                        glyph: "Pause"; text: qsTr("暂停"); iconOnly: batch.compactTasks
                        onClicked: downloads.pauseMany(page.chosen,true)
                    }
                    BatchButton {
                        id: resumeButton
                        objectName: page.index===2 ? "resumeSelected" : ""
                        visible: page.selecting && page.index===2
                        enabled: visible && page.selection.some(f => f.paused)
                        glyph: "Start"; text: qsTr("继续下载"); iconOnly: batch.compactTasks
                        onClicked: downloads.pauseMany(page.chosen,false)
                    }
                    BatchButton {
                        id: cancelButton
                        objectName: page.index===2 ? "cancelSelected" : ""
                        visible: page.selecting && page.index===2; enabled: batch.hasSelection
                        glyph: "Stop"; text: qsTr("取消下载"); iconOnly: batch.compactTasks
                        onClicked: { downloads.cancelMany(page.chosen); page.finishSelection() }
                    }
                    BatchButton {
                        objectName: page.index===4 ? "copyEvents" : ""
                        visible: page.selecting && page.index===4; enabled: batch.hasSelection
                        glyph: "Copy"; text: qsTr("复制"); kind: "pale"
                        onClicked: bridge.copy(page.selection.map(f => f.text).join("\n"))
                    }
                    BatchButton {
                        objectName: page.index===3 ? "forgetSelected3" : ""
                        visible: page.selecting && page.index===3; enabled: batch.hasSelection
                        text: qsTr("删除记录")
                        onClicked: {
                            downloads.forgetMany(page.chosen)
                            page.finishSelection()
                        }
                    }
                    BatchButton {
                        objectName: page.index===3 ? "deleteCopies" : ""
                        visible: page.index===3; enabled: !page.selecting || batch.hasSelection
                        destructive: true; glyph: "Trash"
                        text: page.selecting ? qsTr("删除") : qsTr("全部删除")
                        onClicked: pane.deleteCopies(page.selecting ? page.chosen : page.keys,!page.selecting)
                    }
                    AppButton {
                        objectName: "endSelection"+page.index
                        visible: page.selecting
                        glyph: "Close"; tip: qsTr("取消")
                        onClicked: page.finishSelection()
                    }
                }
                ListModel { id: rows }
                DesktopList {
                    id: list
                    objectName: "fileList"+page.index
                    anchors.fill: parent
                    // Rows align with the tabs. Only the scrollbar extends to the card edge.
                    anchors.leftMargin: tabs.x
                    anchors.topMargin: batch.visible ? batch.height : 0
                    anchors.bottomMargin: pager.visible ? pager.height : 0
                    clip: true
                    // Keep delegates alive across snapshots and list reordering.
                    readonly property var entries: page.entries.slice(page.offset,page.offset+pane.pageSize)
                    property int shownPage: 0
                    function key(file) { return page.key(file) }
                    onEntriesChanged: {
                        const paging = shownPage!==page.currentPage
                        if (paging) {
                            model = null
                            rows.clear()
                            shownPage = page.currentPage
                        }
                        const keys = entries.map(key)
                        for (let i=rows.count-1; i>=0; --i) {
                            if (!keys.includes(key(rows.get(i).entry))) rows.remove(i)
                        }
                        for (let i=0; i<keys.length; ++i) {
                            let from = i
                            while (from<rows.count && key(rows.get(from).entry)!==keys[i]) ++from
                            const row = {entry: entries[i]}
                            if (from===rows.count) rows.insert(i,row)
                            else {
                                if (from!==i) rows.move(from,i,1)
                                rows.set(i,row)
                            }
                        }
                        if (paging) model = rows
                    }
                    delegate: page.index===4 ? logRow : fileRow
                    add: Transition {
                        NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Theme.ms; easing.type: Easing.InOutQuad }
                        NumberAnimation { property: "x"; from: 18; to: 0; duration: Theme.ms; easing.type: Easing.OutCubic }
                    }
                    remove: Transition {
                        NumberAnimation { property: "opacity"; to: 0; duration: Theme.ms; easing.type: Easing.OutCubic }
                        NumberAnimation { property: "x"; to: -18; duration: Theme.ms; easing.type: Easing.InOutCubic }
                    }
                    component Reflow: Transition {
                        property int curve: Easing.OutCubic
                        id: reflow
                        NumberAnimation { properties: "x,y"; duration: Theme.ms; easing.type: reflow.curve }
                        NumberAnimation { property: "opacity"; to: 1; duration: Theme.ms }
                    }
                    displaced: Reflow {}
                    move: Reflow {}
                    removeDisplaced: Reflow { curve: Easing.InOutCubic }
                }
                Item {
                    id: pager
                    objectName: "pager"+page.index
                    visible: page.pageCount>1
                    x: tabs.x; width: tabs.width
                    anchors.bottom: parent.bottom
                    height: 42
                    Rectangle { width: parent.width; height: 1; color: Theme.line }
                    UiText {
                        objectName: "totalCount"+page.index
                        anchors { left: parent.left; leftMargin: 9; verticalCenter: parent.verticalCenter; verticalCenterOffset: 4 }
                        text: qsTr("共 %1 项").arg(page.total)
                        color: Theme.muted; font.pixelSize: 13
                    }
                    Row {
                        anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter; verticalCenterOffset: 4 }
                        spacing: 8
                        AppButton {
                            objectName: "prevPage"+page.index
                            tip: qsTr("上一页"); glyph: "Chevron"; rotation: 90
                            enabled: page.currentPage>1
                            onClicked: --page.currentPage
                        }
                        UiText {
                            objectName: "pageNumber"+page.index
                            anchors.verticalCenter: parent.verticalCenter
                            text: page.currentPage+" / "+page.pageCount
                            color: Theme.text; font.pixelSize: 13; font.weight: Font.DemiBold
                        }
                        AppButton {
                            objectName: "nextPage"+page.index
                            tip: qsTr("下一页"); glyph: "Chevron"; rotation: -90
                            enabled: page.currentPage<page.pageCount
                            onClicked: ++page.currentPage
                        }
                    }
                }
                Component {
                    id: logRow
                    UiText {
                        id: eventRow
                        required property var entry
                        required property int index
                        objectName: "fileRow4_"+index
                        ListView.onRemove: enabled = false
                        readonly property bool marked: page.selected.has(entry.key)
                        text: entry.text; font.pixelSize: 13; color: Theme.text
                        width: tabs.width; height: 46
                        leftPadding: page.selecting ? 40 : 10
                        rightPadding: page.selecting ? 10 : copyEvent.width+18
                        SelectionBox {
                            objectName: "selectionBox4_"+eventRow.index
                            x: 10; anchors.verticalCenter: parent.verticalCenter
                            visible: page.selecting; marked: eventRow.marked
                            Accessible.name: eventRow.text
                            Accessible.onPressAction: page.pick(eventRow.entry,Qt.NoModifier)
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: page.selecting ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: mouse => page.pick(eventRow.entry,mouse.modifiers)
                        }
                        AppButton {
                            id: copyEvent
                            objectName: "copyEvent"+eventRow.index
                            anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                            visible: !page.selecting
                            glyph: "Copy"; tip: qsTr("复制"); iconTint: Theme.activeIcon
                            onClicked: bridge.copy(eventRow.entry.text)
                        }
                        elide: Text.ElideMiddle
                        HoverHandler { id: logHover }
                        HoverFill { active: logHover.hovered || eventRow.marked; z: -1; anchors.margins: 2 }
                        ToolTip.visible: logHover.hovered && !copyEvent.hovered && truncated
                        ToolTip.text: "<pre>"+text.replace(/&/g,"&amp;").replace(/</g,"&lt;")+"</pre>"
                        Rectangle { width: parent.width; height: 1; color: Theme.line; anchors.bottom: parent.bottom }
                    }
                }
                Component {
                    id: fileRow
                    Item {
                        id: row
                        required property var entry
                        readonly property var modelData: entry
                        readonly property bool marked: page.selected.has(page.key(entry))
                        ListView.onRemove: enabled = false
                        readonly property bool note: !!modelData.note
                        readonly property bool imageNote: !!modelData.imageNote
                        required property int index
                        objectName: "fileRow"+page.index+"_"+index
                        readonly property bool running: !!modelData.running
                        readonly property bool restoring: !!modelData.restoring
                        readonly property string savedPath: page.index===1 || page.index===3 ? modelData.path || "" : ""
                        readonly property var transfer: running ? pane.progress.transfers[modelData.key] : null
                        readonly property real ratio: running && modelData.bytes ?
                            (transfer ? transfer.current : modelData.received)/modelData.bytes : 0
                        readonly property string percent: (ratio*100).toFixed(1)+"%"
                        width: tabs.width; height: savedPath ? 84 : 76
                        TapHandler {
                            enabled: !page.selecting && !row.restoring
                            acceptedButtons: Qt.RightButton
                            onTapped: point => actions.show(row,point.position,row.modelData,page.index,0)
                        }
                        MouseArea {
                            anchors.fill: parent
                            cursorShape: page.selecting ? Qt.PointingHandCursor : Qt.ArrowCursor
                            onClicked: mouse => page.pick(row.modelData,mouse.modifiers)
                            onDoubleClicked: mouse => {
                                if (page.selecting || mouse.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) {
                                    page.pick(row.modelData,mouse.modifiers)
                                    return
                                }
                                if (!pane.canPreview(row.modelData)) return
                                if (page.index===2) downloads.pauseMany([row.modelData.key],!row.modelData.paused)
                                else preview.show(row.modelData)
                            }
                        }
                        HoverHandler { id: fileHover }
                        HoverFill { active: fileHover.hovered || row.marked; anchors.topMargin: 3; anchors.bottomMargin: 3 }
                        RowLayout {
                            id: fileLayout
                            anchors.fill: parent; anchors.rightMargin: page.selecting ? 10 : 0
                            spacing: 10
                            SelectionBox {
                                objectName: "selectionBox"+page.index+"_"+row.index
                                visible: page.selecting; marked: row.marked
                                Layout.leftMargin: 10
                                Accessible.name: row.modelData.name
                                Accessible.onPressAction: page.pick(row.modelData,Qt.NoModifier)
                            }
                            Rectangle {
                                Layout.leftMargin: page.selecting ? 0 : 9; Layout.preferredWidth: 42; Layout.preferredHeight: 42
                                radius: 11
                                color: row.note ? (Theme.dark ? "#463429" : "#fff2de") : Theme.tint
                                Glyph {
                                    visible: !row.restoring && !thumbnail.visible
                                    anchors.centerIn: parent; extent: 22; name: row.note ? "Note" : row.imageNote ? "SelectArea" : "File"
                                    tint: row.note ? (Theme.dark ? "#ffbe78" : "#af5912") : Theme.activeIcon
                                }
                                Image {
                                    id: thumbnail
                                    objectName: "imageNoteThumbnail"+page.index+"_"+row.index
                                    anchors.fill: parent; anchors.margins: 4
                                    asynchronous: true
                                    sourceSize: Qt.size(84,84)
                                    fillMode: Image.PreserveAspectFit
                                    source: row.modelData.thumbnail || ""
                                    visible: status===Image.Ready
                                }
                                BusyIndicator {
                                    anchors.centerIn: parent
                                    width: 22; height: 22; padding: 0
                                    palette.dark: Theme.activeIcon
                                    visible: row.restoring
                                    running: visible
                                }
                            }
                            ColumnLayout {
                                Layout.fillWidth: true; Layout.minimumWidth: 0
                                spacing: row.savedPath ? 3 : 6
                                clip: true
                                UiText {
                                    objectName: "fileTitle"+page.index+"_"+row.index
                                    Layout.fillWidth: true; Layout.minimumWidth: 0
                                    elide: row.note ? Text.ElideRight : Text.ElideMiddle
                                    text: row.note ? row.modelData.note.replace(/\s+/g," ").trim()+
                                        (row.modelData.completeNote ? "" : "…") : row.modelData.name
                                    HoverHandler { id: nameHover }
                                    ToolTip.visible: nameHover.hovered && truncated && !preview.visible && !actions.visible
                                    ToolTip.delay: 450
                                    ToolTip.text: "<pre>"+text.replace(/&/g,"&amp;").replace(/</g,"&lt;")+"</pre>"
                                }
                                UiText {
                                    objectName: "fileSource"+page.index+"_"+row.index
                                    Layout.fillWidth: true; Layout.minimumWidth: 0; elide: Text.ElideMiddle
                                    color: Theme.muted; font.pixelSize: 12
                                    text: (row.restoring ? qsTr("正在处理文件…") : row.modelData.missing ? qsTr("源文件已删除") :
                                        row.modelData.review ? qsTr("文件已替换，等待确认") : row.modelData.size)+"   ·   "+(page.index===0 ?
                                        (row.note ? row.modelData.name : row.imageNote ? qsTranslate("Hero","截图") : row.modelData.path) : row.modelData.source || "")
                                    HoverHandler { id: sourceHover }
                                    ToolTip.visible: sourceHover.hovered && truncated && !preview.visible && !actions.visible
                                    ToolTip.delay: 450
                                    ToolTip.text: "<pre>"+text.replace(/&/g,"&amp;").replace(/</g,"&lt;")+"</pre>"
                                }
                                UiText {
                                    objectName: "savedPath"+page.index+"_"+row.index
                                    visible: row.savedPath.length>0
                                    Layout.fillWidth: true; elide: Text.ElideMiddle
                                    color: Theme.muted; font.pixelSize: 12
                                    text: Qt.platform.os==="windows" ? row.savedPath.replace(/\//g,"\\") : row.savedPath
                                    HoverHandler { id: pathHover }
                                    ToolTip.visible: pathHover.hovered && truncated && !preview.visible && !actions.visible
                                    ToolTip.delay: 450
                                    ToolTip.text: "<pre>"+text.replace(/&/g,"&amp;").replace(/</g,"&lt;")+"</pre>"
                                }
                                Rectangle {
                                    visible: row.running
                                    Layout.fillWidth: true; implicitHeight: 4; radius: 2; color: Theme.line
                                    Rectangle { height: 4; radius: 2; color: Theme.brand; width: parent.width*row.ratio }
                                }
                            }
                            ColumnLayout {
                                visible: (page.index===1 || page.index===2 ||
                                          (page.index===3 && !!row.modelData.localState)) && stateLabel.text.length>0
                                Layout.fillWidth: false
                                Layout.maximumWidth: row.width*.34
                                spacing: 4
                                UiText {
                                    id: stateLabel
                                    objectName: "fileState"+page.index+"_"+row.index
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignRight
                                    elide: Text.ElideLeft
                                    font.pixelSize: 12; font.weight: Font.DemiBold
                                    color: row.running || (row.modelData.path && !row.modelData.failed) ? Theme.accent : Theme.muted
                                    text: row.running ? (row.modelData.paused ? qsTr("已暂停") :
                                        row.modelData.waiting ? qsTr("等待重连") :
                                        row.modelData.conflict ? qsTr("等待确认") :
                                        !row.transfer ? qsTr("排队中 · %1").arg(row.modelData.position) :
                                        row.transfer.checking ? qsTr("校验中") : qsTr("正在下载"))+"  "+row.percent :
                                        row.modelData.localState==="modified" ? qsTr("本地已修改") :
                                        row.modelData.localState==="unavailable" ? qsTr("本地不可用") :
                                        row.modelData.localState==="checking" ? qsTr("正在核对") :
                                        row.modelData.newVersion ? qsTr("有新版本") :
                                        row.modelData.failed ? qsTr("下载失败") : row.note || row.imageNote ? "" :
                                        row.modelData.path ? qsTr("已下载") : qsTr("未下载")
                                }
                                UiText {
                                    objectName: "fileSpeed"+page.index+"_"+row.index
                                    Layout.alignment: Qt.AlignRight
                                    visible: !!text
                                    text: row.transfer?.speed ? "↓ "+row.transfer.speed : ""
                                    font.pixelSize: 12; font.weight: Font.Medium; color: Theme.text
                                }
                            }
                            Item {
                                id: actionsColumn
                                objectName: "fileActions"+page.index+"_"+row.index
                                readonly property bool local: page.index===0
                                readonly property bool canCopy: !page.selecting && !row.modelData.missing &&
                                    !row.modelData.review && !(row.modelData.path && row.modelData.localState) &&
                                    (row.note || row.imageNote || !!row.modelData.textFile)
                                // The local list owns both slots even when neither button is displayed.
                                visible: local || canCopy
                                implicitWidth: local ? Math.max(readers.implicitWidth+fileLayout.spacing+copyAction.implicitWidth,
                                                                approve.visible ? approve.implicitWidth : 0) : copyAction.implicitWidth
                                implicitHeight: Math.max(copyAction.implicitHeight,approve.visible ? approve.implicitHeight : 0)
                                Layout.minimumWidth: implicitWidth
                                Layout.leftMargin: local ? 4 : 0
                                ReaderButton {
                                    id: readers
                                    objectName: actionsColumn.local ? "readerCount"+row.index : ""
                                    anchors.verticalCenter: parent.verticalCenter
                                    enabled: !page.selecting
                                    count: actionsColumn.local && !row.restoring && !row.modelData.review && !row.modelData.missing ?
                                           (bridge.readers[row.modelData.id] || []).length : 0
                                    onClicked: readerDetails.show(row.modelData)
                                }
                                AppButton {
                                    id: approve
                                    objectName: actionsColumn.local ? "approveShare"+row.index : ""
                                    anchors { verticalCenter: parent.verticalCenter; right: parent.right }
                                    visible: actionsColumn.local && !!row.modelData.review && !page.selecting
                                    text: qsTr("确认分享"); kind: "warning"
                                    tip: qsTr("分享此路径下的新文件？")
                                    textSize: 13
                                    onClicked: { approval.file = row.modelData; approval.open() }
                                }
                                AppButton {
                                    id: copyAction
                                    objectName: "noteAction"+page.index+"_"+row.index
                                    anchors { verticalCenter: parent.verticalCenter; right: parent.right }
                                    visible: actionsColumn.canCopy
                                    glyph: "Copy"
                                    tip: row.imageNote ? qsTr("复制图片") : row.note ? qsTr("复制便签") : qsTr("复制文本")
                                    iconTint: Theme.activeIcon
                                    onClicked: {
                                        const file = row.modelData
                                        if (file.completeNote) bridge.copy(file.note)
                                        else filePreview.copyFile(file.id || file.key,file.id ? "" : row.savedPath)
                                    }
                                }
                            }
                            AppButton {
                                objectName: "togglePause"+page.index+"_"+row.index
                                visible: !page.selecting && row.running
                                glyph: row.modelData.paused ? "Start" : "Pause"
                                tip: row.modelData.paused ? qsTr("继续下载") : qsTr("暂停")
                                kind: "pale"
                                onClicked: downloads.pauseMany([row.modelData.key],!row.modelData.paused)
                            }
                            AppButton {
                                objectName: page.index===1 ? "quickDownload"+row.index : ""
                                visible: !page.selecting && page.index===1 && pane.canDownload(row.modelData)
                                glyph: "Download"; tip: row.modelData.localState ? qsTr("重新下载，保留本地文件") : qsTr("下载"); iconTint: Theme.activeIcon
                                onClicked: downloads.start(row.modelData.key)
                            }
                            AppButton {
                                objectName: page.index===0 ? "quickUnshare"+row.index : ""
                                visible: !page.selecting && page.index===0
                                glyph: "Close"; tip: qsTr("取消分享")
                                onClicked: bridge.remove(row.modelData.id)
                            }
                            AppButton {
                                objectName: "more"+page.index+"_"+row.index
                                visible: !page.selecting
                                enabled: !row.restoring
                                Layout.rightMargin: 8
                                text: "•••"; tip: qsTr("更多操作"); scale: 1
                                implicitWidth: 36; implicitHeight: 34
                                onClicked: actions.show(this,Qt.point(width/2,0),row.modelData,page.index,height)
                            }
                        }
                    }
                }
            }
        }
    }
    Connections {
        target: downloads
        function onFilesChanged() { if (!actions.local) actions.close() }
    }
    ListPopup {
        id: destination
        property var sourcePage
        width: Math.ceil(folderOption.fullWidth+leftPadding+rightPadding+8)
        arrowX: width-16
        contentItem: ListOption {
            id: folderOption
            objectName: "downloadAllTo"
            readonly property bool all: !destination.sourcePage || !destination.sourcePage.selecting
            text: all ? qsTr("全部下载至") : qsTr("下载至")
            enabled: !!destination.sourcePage && destination.sourcePage.downloadable.length>0
            onClicked: {
                destination.close()
                pane.downloadBatchTo(destination.sourcePage.downloadable.slice(),all)
            }
        }
    }
    readonly property bool unsaved: preview.dirty
    PreviewSheet {
        id: preview
        onInspectReaders: file => readerDetails.show(file)
    }
    Sheet {
        id: readerDetails
        objectName: "readerDetails"
        width: Math.min(480,Overlay.overlay.width-40)
        property string fileId: ""
        property string fileName: ""
        readonly property var rows: bridge.readers[fileId] || []
        function show(file) {
            fileId = file.id
            fileName = file.name
            open()
        }
        ColumnLayout {
            anchors.fill: parent; spacing: 12
            UiText {
                objectName: "readerTitle"
                text: readerDetails.rows.length ? qsTr("%1 个节点正在访问").arg(readerDetails.rows.length)
                                                : qsTr("当前没有节点访问")
                Layout.fillWidth: true; wrapMode: Text.Wrap
                font.pixelSize: 18; font.weight: Font.DemiBold
            }
            UiText { text: readerDetails.fileName; Layout.fillWidth: true; elide: Text.ElideMiddle; color: Theme.muted }
            DesktopList {
                objectName: "readerList"
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(5,count)*64
                clip: true
                model: readerDetails.rows
                delegate: Column {
                    required property var modelData
                    width: ListView.view.width; height: 64; spacing: 5
                    Rectangle { height: 1; width: parent.width; color: Theme.line }
                    UiText {
                        width: parent.width; elide: Text.ElideRight
                        text: modelData.ip + (modelData.ports?.length ? ":"+modelData.ports.join(", ") : "")
                        font.weight: Font.DemiBold; color: Theme.accent
                    }
                    UiText {
                        font.pixelSize: 12; color: Theme.muted
                        text: [modelData.client==="app" ? qsTr("桌面端") : qsTr("网页端"),
                               modelData.mode==="play" ? qsTr("播放") : modelData.mode==="preview" ? qsTr("预览") : qsTr("下载"),
                               modelData.connections ? qsTr("%1 个连接").arg(modelData.connections) : qsTr("刚刚访问"),
                               qsTr("%1 开始").arg(Qt.formatTime(new Date(modelData.since),"hh:mm:ss"))].join("  ·  ")
                    }
                }
            }
            UiText {
                text: qsTr("桌面客户端和每个网页标签页各算一个节点。同一节点的多个端口合并显示。")
                font.pixelSize: 12; color: Theme.muted; wrapMode: Text.Wrap; Layout.fillWidth: true
            }
            AppButton { objectName: "closeReaders"; text: qsTr("关闭"); kind: "border"; Layout.alignment: Qt.AlignRight; onClicked: readerDetails.close() }
        }
    }
    Sheet {
        id: approval
        width: Math.min(480,Overlay.overlay.width-40)
        property var file: ({})
        ColumnLayout {
            anchors.fill: parent; spacing: 16
            UiText { text: qsTr("分享此路径下的新文件？"); font.pixelSize: 17; Layout.fillWidth: true; wrapMode: Text.Wrap }
            UiText {
                Layout.fillWidth: true; wrapMode: Text.WrapAnywhere
                text: (approval.file.path || "")+"\n"+(approval.file.size || "")
            }
            UiText { text: qsTr("确认后，接收端可以读取新内容。"); Layout.fillWidth: true; wrapMode: Text.Wrap }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                AppButton { text: qsTr("取消"); onClicked: approval.close() }
                AppButton {
                    objectName: "confirmShare"
                    text: qsTr("确认分享"); kind: "warning"
                    onClicked: { bridge.approve(approval.file.id,approval.file.sha); approval.close() }
                }
            }
        }
    }
    Connections {
        target: downloads
        function onUpdated(name,key,folder) {
            newer.jobs = newer.jobs.concat([{name,key,folder}])
            newer.refresh()
        }
        function onSourcesChanged() { newer.refresh() }
    }
    Sheet {
        id: newer
        width: Math.min(480,Overlay.overlay.width-40)
        property var jobs: []
        property var latest: null
        function refresh() {
            if (!jobs.length) return
            const info = downloads.sourceState(jobs[0].key)
            latest = info.state==="updated" ? info.file : null
            if (latest && !visible) open()
            if (!latest && info.state!=="available" && info.state!=="offline") {
                if (visible) close()
                else { jobs = jobs.slice(1); Qt.callLater(refresh) }
            }
        }
        onClosed: { jobs = jobs.slice(1); Qt.callLater(refresh) }
        ColumnLayout {
            anchors.fill: parent; spacing: 16
            UiText { text: qsTr("文件已更新，原下载已停止"); font.pixelSize: 17 }
            UiText { text: newer.jobs[0]?.name || ""; Layout.fillWidth: true; elide: Text.ElideMiddle }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                AppButton { text: qsTr("取消"); onClicked: newer.close() }
                AppButton {
                    objectName: "downloadLatest"
                    text: qsTr("下载最新版本"); kind: "notice"; enabled: !!newer.latest
                    onClicked: { downloads.start(newer.latest.key,newer.jobs[0].folder); newer.close() }
                }
            }
        }
    }
    component FileOption: ListOption {
        // Popup children are effectively invisible before open(). Measure the
        // items offered for this file while computing the anchor position.
        required property bool offered
        visible: offered
        width: actions.availableWidth
    }
    ListPopup {
        id: actions
        objectName: "fileActions"
        modal: false
        property var file: ({})
        property int pageIndex: 0
        readonly property bool local: pageIndex===0
        readonly property bool completed: !local && !file.running && !!file.path
        readonly property bool downloadable: pageIndex===1 && pane.canDownload(file)
        width: {
            let widest = 0
            for (const option of contentItem.children)
                if (option.offered) widest = Math.max(widest,option.fullWidth)
            return Math.max(96,Math.ceil(widest+leftPadding+rightPadding+8))
        }
        function show(origin,point,entry,index,anchorHeight) {
            file = entry
            pageIndex = index
            contentItem.forceLayout()
            const at = origin.mapToItem(pane,point.x,point.y)
            const scene = origin.mapToItem(null,point.x,point.y)
            // The overflow button aligns to the right edge. A context click
            // opens at the pointer, keeping the menu within the window.
            const offset = anchorHeight ? width-24 : 24
            const left = Math.max(12,Math.min(scene.x-offset,pane.Window.width-width-12))
            arrowX = scene.x-left
            x = at.x-arrowX
            arrowBelow = scene.y+anchorHeight+height+20>pane.Window.height
            y = arrowBelow ? at.y-height-12 : at.y+anchorHeight+12
            open()
        }
        transformOrigin: arrowBelow ? Item.BottomRight : Item.TopRight
        contentItem: Column {
            FileOption {
                objectName: "previewFile"
                offered: pane.canPreview(actions.file)
                text: qsTr("在线查看")
                onClicked: { actions.close(); preview.show(actions.file) }
            }
            FileOption {
                objectName: "download"
                offered: actions.downloadable
                text: qsTr("下载")
                onClicked: { actions.close(); downloads.start(actions.file.key) }
            }
            FileOption {
                objectName: "downloadTo"
                offered: actions.downloadable
                text: qsTr("下载至")
                onClicked: { actions.close(); pane.downloadTo(actions.file) }
            }
            FileOption {
                objectName: "saveCopy"
                offered: actions.file.note || actions.file.imageNote ? actions.local && !actions.file.missing && !actions.file.review : actions.completed
                text: qsTr("另存为")
                onClicked: { actions.close(); pane.save(actions.file) }
            }
            FileOption {
                objectName: "revealFile"
                offered: (actions.local && !actions.file.note && !actions.file.imageNote) || actions.completed
                text: qsTr("在资源管理器中打开")
                onClicked: {
                    actions.close()
                    if (actions.local) bridge.show(actions.file.id)
                    else downloads.show(actions.file.path)
                }
            }
            FileOption {
                objectName: "forgetFile"
                offered: actions.completed
                text: qsTr("删除记录")
                onClicked: { actions.close(); downloads.forgetMany([actions.file.recordId]) }
            }
            FileOption {
                objectName: "removeFile"
                offered: actions.local || (actions.completed && !actions.file.localState)
                text: actions.local ? qsTr("取消分享") : qsTr("删除")
                onClicked: {
                    actions.close()
                    if (actions.local) bridge.remove(actions.file.id)
                    else pane.deleteCopy(actions.file)
                }
            }
            FileOption {
                offered: !!actions.file.running
                text: actions.file.paused ? qsTr("继续下载") : qsTr("暂停")
                onClicked: { actions.close(); downloads.pauseMany([actions.file.key],!actions.file.paused) }
            }
            FileOption {
                objectName: "cancelDownload"
                offered: !!actions.file.running
                text: qsTr("取消下载")
                onClicked: { actions.close(); downloads.cancel(actions.file.key) }
            }
        }
    }
}
