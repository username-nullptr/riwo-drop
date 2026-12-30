import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtMultimedia
import "../controls"

ColumnLayout {
    id: video
    objectName: "videoPreview"
    required property url mediaUrl
    required property string mediaKey
    property bool audioOnly: false
    property string fileName: ""
    spacing: 8
    readonly property var player: videoPlayback
    readonly property bool playing: player.playing
    readonly property bool failed: player.failed
    readonly property bool buffering: !closing && !failed && (player.buffering || player.seeking)
    property bool closing: false
    property real volume: 0.8
    property bool muted: false
    function shutdown() {
        if (closing) return
        closing = true
        follow.stop()
        player.close()
    }
    function time(ms) {
        const s = Math.floor(ms/1000)
        const two = n => String(n).padStart(2,"0")
        // Keep the track width fixed when dragging across an hour boundary.
        return (player.duration>=3600000 ? Math.floor(s/3600)+":" : "")+two(Math.floor(s/60)%60)+":"+two(s%60)
    }
    Connections {
        target: video.player
        function onPositionChanged() {
            if (video.closing) return
            if (video.buffering && !video.player.seeking) bufferDelay.restart()
            if (seek.pressed) return
            follow.stop()
            const next = video.player.position
            if (video.playing && !video.buffering && next>seek.value && next-seek.value<300) {
                follow.to = next
                follow.start()
            } else seek.value = next
        }
    }
    NumberAnimation { id: follow; target: seek; property: "value"; duration: 95 }
    Timer {
        id: bufferDelay
        interval: 300
        running: video.buffering
    }
    Component.onCompleted: player.open(mediaUrl,screen.videoSink,audioOnly,mediaKey)
    Component.onDestruction: shutdown()
    Shortcut { sequence: "Space"; enabled: video.visible && !video.failed && !video.closing; onActivated: video.player.toggle() }
    Rectangle {
        Layout.fillWidth: true; Layout.fillHeight: true
        color: video.audioOnly ? Theme.field : "#0b0c10"
        Column {
            anchors.centerIn: parent
            width: parent.width-48
            spacing: 18
            visible: video.audioOnly && !video.failed
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(148,Math.max(56,video.height*.3)); height: width
                radius: width*.25; color: Theme.tint
                UiText {
                    anchors.centerIn: parent
                    text: "♫"; font.pixelSize: parent.width*.5; color: Theme.accent
                }
            }
            UiText {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: video.fileName.replace(/\.[^.]+$/, "")
                font.pixelSize: 18; font.weight: Font.DemiBold
                elide: Text.ElideMiddle
            }
        }
        VideoOutput {
            id: screen
            visible: !video.audioOnly
            objectName: "videoOutput"
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
            TapHandler {
                enabled: !video.failed && !video.closing
                onDoubleTapped: video.player.toggle()
            }
        }
        AbstractButton {
            id: resume
            objectName: "videoResume"
            anchors.centerIn: parent
            visible: !video.audioOnly && video.player.paused && !video.failed && !video.buffering && !video.closing
            Accessible.name: qsTr("播放")
            focusPolicy: Qt.NoFocus
            hoverEnabled: true
            width: Math.min(76,Math.round(Math.min(parent.width,parent.height)*.35))
            height: width
            padding: Math.round(width*.22)
            onClicked: video.player.resume()
            Theme.ButtonCursor {}
            background: Rectangle {
                radius: width/2
                color: resume.down ? "#c0080b10" : resume.hovered ? "#a6080b10" : "#86080b10"
                border.color: "#38ffffff"
                Behavior on color { ColorAnimation { duration: 120 } }
            }
            contentItem: Glyph {
                name: "PlayFilled"
                tint: "white"
                opacity: .9
            }
        }
        Rectangle {
            objectName: "previewBuffering"
            visible: video.buffering && !bufferDelay.running
            anchors { horizontalCenter: parent.horizontalCenter; top: parent.top; topMargin: 14 }
            color: "#d010161d"; radius: 18
            width: status.implicitWidth+28; height: 36
            Row {
                id: status
                anchors.centerIn: parent
                spacing: 8
                BusyIndicator {
                    running: visible
                    anchors.verticalCenter: parent.verticalCenter
                    padding: 0; width: 20; height: 20
                    palette.dark: "white"
                }
                UiText {
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr("正在缓冲…")
                    color: "white"; font.pixelSize: 13
                }
            }
        }
        UiText {
            anchors.centerIn: parent
            width: parent.width-40
            horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
            color: video.audioOnly ? Theme.muted : "white"
            text: video.failed ? qsTr("无法播放，请检查分享是否有效或设备是否支持该格式") : ""
        }
    }
    component VideoSlider: Slider {
        id: slider
        Theme.ButtonCursor {}
        leftPadding: 8; rightPadding: 8
        background: Rectangle {
            x: slider.leftPadding+slider.handle.width/2; y: (slider.height-height)/2
            width: slider.availableWidth-slider.handle.width; height: 5; radius: 3
            color: Theme.line
            Rectangle { width: parent.width*slider.visualPosition; height: 5; radius: 3; color: Theme.brand }
        }
        handle: Rectangle {
            x: slider.leftPadding+slider.visualPosition*(slider.availableWidth-width)
            y: (slider.height-height)/2
            implicitWidth: 14; implicitHeight: 14; radius: 7
            color: Theme.brand
        }
    }
    RowLayout {
        spacing: 10
        enabled: !video.failed
        AppButton {
            visible: video.audioOnly
            enabled: player.seekable
            text: "−10s"
            onClicked: player.seek(player.position-10000)
        }
        AppButton {
            objectName: "videoToggle"
            kind: "pale"; glyph: video.playing ? "Pause" : "Start"
            tip: video.playing ? qsTranslate("FilePane","暂停") : qsTr("播放")
            onClicked: video.player.toggle()
        }
        AppButton {
            visible: video.audioOnly
            enabled: player.seekable
            text: "+10s"
            onClicked: player.seek(player.position+10000)
        }
        UiText {
            text: video.time(seek.pressed ? seek.position*player.duration : player.position)+" / "+video.time(player.duration)
            font.family: "Consolas"; font.pixelSize: 13
        }
        VideoSlider {
            id: seek
            objectName: "videoSeek"
            Layout.fillWidth: true
            Accessible.name: qsTr("播放进度")
            enabled: player.seekable && player.duration>0
            to: Math.max(1,player.duration)
            // While pressed only the thumb and time label move. Commit the
            // final value once, before accepting the playback clock again.
            property bool dragged: false
            onMoved: {
                follow.stop()
                if (pressed) dragged = true
                else player.seek(Math.round(value))
            }
            onPressedChanged: {
                follow.stop()
                if (pressed) dragged = false
                else if (dragged && enabled && !video.closing) player.seek(Math.round(value))
            }
        }
        AppButton {
            visible: player.hasAudio
            text: video.muted ? qsTr("取消静音") : qsTr("静音")
            onClicked: {
                video.muted = !video.muted
                player.setAudio(video.volume,video.muted)
            }
        }
        VideoSlider {
            visible: player.hasAudio
            Layout.preferredWidth: 96
            Accessible.name: qsTr("音量")
            value: video.muted ? 0 : video.volume
            onMoved: {
                video.volume = value
                video.muted = false
                player.setAudio(value,false)
            }
        }
    }
}
