import QtQuick

Item {
    id: hero
    objectName: "banner"
    implicitHeight: 88
    readonly property bool compact: width<640
    required property bool dragging
    signal choose()
    signal writeNote()
    Image {
        anchors.fill: parent
        readonly property int artWidth: Math.max(1,Math.round(hero.width-controls.x-controls.implicitWidth))
        source: "image://art/banner/"+Theme.mode+"/"+artWidth
        sourceSize: Qt.size(Math.max(1,width),Math.max(1,height))
        cache: false
        fillMode: Image.PreserveAspectFit
    }
    Rectangle {
        anchors.fill: parent
        color: Qt.alpha(Theme.focus,.10); radius: 18; border.width: 3; border.color: Theme.focus
        opacity: hero.dragging ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
    }
    Column {
        id: caption
        anchors { left: parent.left; leftMargin: hero.compact ? 16 : 22; verticalCenter: parent.verticalCenter }
        // Leave the right end of the banner clear for the illustration.
        width: Math.max(150,Math.min(218,hero.width-controls.implicitWidth-(hero.compact ? 146 : 184)))
        height: implicitHeight
        Behavior on height { NumberAnimation { duration: Theme.fadeInMs; easing.type: Easing.OutCubic } }
        spacing: 4
        UiText {
            width: parent.width
            text: qsTr("拖放文件到这里")
            font.pixelSize: hero.compact ? 17 : 19
            fontSizeMode: Text.HorizontalFit; minimumPixelSize: 14
            font.bold: true
            color: Theme.ink
            Behavior on color { Theme.Blend {} }
        }
        UiText {
            objectName: "dropHint"
            width: parent.width
            text: !bridge.session.running ? qsTr("开启局域网分享后，对方即可下载") :
                bridge.session.link ? qsTr("添加后，对方即可通过链接下载") :
                bridge.session.appCount ? qsTr("其他 App 仍可下载文件") : qsTr("网络恢复后，对方即可下载")
            font.pixelSize: hero.compact ? 12 : 13
            color: Theme.text
            wrapMode: Text.Wrap
            Behavior on color { Theme.Blend {} }
            Theme.FadeThrough on text {}
        }
    }
    Row {
        id: controls
        anchors { left: caption.right; leftMargin: hero.compact ? 12 : 22; verticalCenter: parent.verticalCenter }
        spacing: 8
        component HeroButton: AppButton {
            // Keep long translated labels at full size while leaving room for the artwork.
            implicitWidth: fullWidth - (hero.compact ? 8 : 0)
            textSize: hero.compact ? 13 : 14
            height: 38
        }
        HeroButton {
            objectName: "choose"
            text: qsTr("选择文件"); glyph: hero.compact ? "" : "Plus"; kind: "primary"; tip: text+"  Ctrl+O"
            onClicked: hero.choose()
        }
        HeroButton {
            objectName: "note"
            text: qsTr("文字便签"); glyph: hero.compact ? "" : "Note"; kind: "note"; tip: text+"  Ctrl+N"
            onClicked: hero.writeNote()
        }
    }
}
