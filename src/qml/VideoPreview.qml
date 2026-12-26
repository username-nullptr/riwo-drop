import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtMultimedia

ColumnLayout {
    id: video
    objectName: "videoPreview"
    required property url mediaUrl
    spacing: 8
    readonly property bool playing: player.playbackState===MediaPlayer.PlayingState
    readonly property bool failed: player.error!==MediaPlayer.NoError || player.mediaStatus===MediaPlayer.InvalidMedia
    function toggle() {
        if (playing) player.pause()
        else {
            if (player.mediaStatus===MediaPlayer.EndOfMedia) player.position = 0
            player.play()
        }
    }
    function time(ms) {
        const s = Math.floor(ms/1000)
        const two = n => String(n).padStart(2,"0")
        return (s>=3600 ? Math.floor(s/3600)+":" : "")+two(Math.floor(s/60)%60)+":"+two(s%60)
    }
    MediaPlayer {
        id: player
        objectName: "videoPlayer"
        videoOutput: screen
        audioOutput: AudioOutput { id: audio; volume: 0.8 }
    }
    Component.onCompleted: {
        player.source = mediaUrl
        player.play()
    }
    Component.onDestruction: {
        player.stop()
        player.source = ""
    }
    Shortcut { sequence: "Space"; enabled: video.visible && !video.failed; onActivated: video.toggle() }
    Rectangle {
        Layout.fillWidth: true; Layout.fillHeight: true
        color: "#0b0c10"
        VideoOutput {
            id: screen
            objectName: "videoOutput"
            anchors.fill: parent
            fillMode: VideoOutput.PreserveAspectFit
        }
        HoverHandler { enabled: !video.failed; cursorShape: Qt.PointingHandCursor }
        TapHandler { enabled: !video.failed; onTapped: video.toggle() }
        UiText {
            anchors.centerIn: parent
            width: parent.width-40
            horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
            color: "white"
            text: video.failed ? qsTr("无法播放视频，请检查分享是否有效或设备是否支持该格式") :
                  player.mediaStatus===MediaPlayer.LoadingMedia || player.mediaStatus===MediaPlayer.StalledMedia ?
                      qsTr("正在缓冲…") : ""
        }
    }
    component VideoSlider: Slider {
        id: slider
        leftPadding: 8; rightPadding: 8
        background: Rectangle {
            x: slider.leftPadding; y: (slider.height-height)/2
            width: slider.availableWidth; height: 5; radius: 3
            color: Theme.line
            Rectangle { width: parent.width*slider.visualPosition; height: 5; radius: 3; color: Theme.brand }
        }
        handle: Rectangle {
            x: slider.leftPadding+slider.visualPosition*slider.availableWidth-width/2
            y: (slider.height-height)/2
            implicitWidth: 14; implicitHeight: 14; radius: 7
            color: Theme.brand
        }
    }
    RowLayout {
        spacing: 10
        enabled: !video.failed
        AppButton {
            objectName: "videoToggle"
            kind: "pale"; glyph: video.playing ? "Pause" : "Start"
            tip: video.playing ? qsTranslate("FilePane","暂停") : qsTr("播放")
            onClicked: video.toggle()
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
            live: false
            Binding on value { when: !seek.pressed; value: player.position; restoreMode: Binding.RestoreNone }
            onPressedChanged: if (!pressed && enabled) player.position = Math.round(value)
            onMoved: if (!pressed) player.position = Math.round(value)
        }
        AppButton {
            visible: player.hasAudio
            text: audio.muted ? qsTr("取消静音") : qsTr("静音")
            onClicked: audio.muted = !audio.muted
        }
        VideoSlider {
            visible: player.hasAudio
            Layout.preferredWidth: 96
            Accessible.name: qsTr("音量")
            value: audio.muted ? 0 : audio.volume
            onMoved: { audio.volume = value; audio.muted = false }
        }
    }
}
