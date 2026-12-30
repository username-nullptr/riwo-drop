import QtQuick
import QtQuick.Shapes
import "../controls"

Item {
    id: hero
    objectName: "banner"
    implicitHeight: 88
    readonly property bool compact: width<640
    required property bool dragging
    signal choose()
    signal writeNote()
    signal captureRequested()
    Image {
        anchors.fill: parent
        readonly property int artWidth: Math.max(1,Math.round(flight.width))
        source: "image://art/banner/"+Theme.mode+"/"+artWidth
        sourceSize: Qt.size(Math.max(1,width),Math.max(1,height))
        cache: false
        fillMode: Image.PreserveAspectFit
    }
    Item {
        id: flight
        x: controls.x + controls.implicitWidth
        width: Math.max(0,hero.width-x); height: hero.height
        // Leave the landmarks visible when translated buttons take up most of the banner.
        opacity: Math.max(0,Math.min(1,(width-146)/24))
        visible: opacity>0
        readonly property real planeX: Math.max(14,width-188)
        readonly property bool fitsHint: planeX>=hint.implicitWidth+32
        property real lift: hero.dragging ? 1 : 0
        readonly property real reveal: fitsHint ? lift : 0
        Behavior on lift { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
        Glyph {
            id: file
            name: "File"; tint: Theme.accent; extent: 24
            x: 26; y: 42; rotation: -13
            opacity: Math.max(0,Math.min(1,(flight.planeX-64)/36)) * (1-flight.reveal)
        }
        Shape {
            id: trail
            x: 12 + 43*file.opacity + flight.planeX*.34*flight.reveal
            width: plane.x + plane.width*.35 - x; height: flight.height
            layer.enabled: GraphicsInfo.api !== GraphicsInfo.Software
            layer.samples: 4
            // Lower the path under the hint. A short path becomes a simple arc.
            readonly property real startHeight: 72-19*file.opacity
            readonly property real loopX: width*(.4+.33*flight.reveal)
            readonly property real bend: Math.max(0,Math.min(1,(width-80)/70))*(1-.5*flight.reveal)
            readonly property real loopY: 60-(18+6*bend)*file.opacity+7*flight.reveal
            readonly property real tangent: Math.min(14,width*.18)
            property real phase: 0
            NumberAnimation on phase {
                running: hero.dragging && flight.visible
                from: 0; to: -6; duration: Theme.ms; loops: Animation.Infinite
            }
            ShapePath {
                fillColor: "transparent"; strokeColor: Qt.alpha(Theme.accent,.85)
                strokeWidth: 1.25; capStyle: ShapePath.RoundCap
                strokeStyle: ShapePath.DashLine; dashPattern: [2.4,3.6]
                dashOffset: hero.dragging ? trail.phase : 0
                startX: 0; startY: trail.startHeight
                PathCubic {
                    control1X: trail.loopX*.34; control1Y: trail.startHeight
                    control2X: trail.loopX-Math.max(trail.tangent,37*trail.bend)
                    control2Y: trail.loopY-27*trail.bend
                    x: trail.loopX; y: trail.loopY
                }
                PathCubic {
                    control1X: trail.loopX+37*trail.bend; control1Y: trail.loopY+27*trail.bend
                    control2X: trail.loopX-13*trail.bend; control2Y: trail.loopY+30*trail.bend
                    x: trail.loopX-trail.bend; y: trail.loopY+8*trail.bend
                }
                PathCubic {
                    control1X: trail.loopX+Math.max(trail.tangent,17*trail.bend)
                    control1Y: trail.loopY-24*trail.bend
                    control2X: trail.width*.77; control2Y: 56+33*(file.opacity+flight.reveal)
                    x: trail.width; y: plane.y+plane.height*.74
                }
            }
        }
        Image {
            id: plane
            objectName: "paperPlane"
            source: "image://art/plane/"+Theme.mode
            width: Math.max(24,Math.min(64,flight.width-128)); height: width*.625
            x: flight.planeX+5*flight.lift; y: 37-height/2-4*flight.lift
            smooth: true
        }
        UiText {
            id: hint
            objectName: "dropHint"
            text: qsTr("松开即可添加文件")
            font.weight: Font.DemiBold
            x: (flight.planeX-width)/2; anchors.verticalCenter: parent.verticalCenter
            opacity: flight.reveal
            visible: opacity>0
        }
    }
    Rectangle {
        anchors.fill: parent
        color: Qt.alpha(Theme.focus,.10); radius: 18; border.width: 3; border.color: Theme.focus
        opacity: hero.dragging ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Theme.ms; easing.type: Easing.OutCubic } }
    }
    Row {
        id: controls
        anchors { left: parent.left; leftMargin: hero.compact ? 16 : 22; verticalCenter: parent.verticalCenter }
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
        HeroButton {
            objectName: "captureScreen"
            text: qsTr("截图"); glyph: hero.compact ? "" : "SelectArea"; kind: "note"
            tip: screenshot.available ? text+"  "+screenshot.shortcut : text
            onClicked: hero.captureRequested()
        }
    }
}
