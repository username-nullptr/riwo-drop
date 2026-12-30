import QtQuick
import QtQuick.Dialogs
import "../controls"

Item {
    id: root
    required property var sourceWindow
    readonly property bool opened: dialog.visible || failure.visible
    Connections {
        target: root.sourceWindow
        function onSaveRequested(suggestedFile) {
            dialog.selectedFile = suggestedFile
            dialog.open()
        }
    }
    FileDialog {
        id: dialog
        objectName: "pictureSaveDialog"
        parentWindow: root.sourceWindow
        title: qsTranslate("drop::Screenshot","另存为")
        fileMode: FileDialog.SaveFile
        nameFilters: ["PNG (*.png)"]
        defaultSuffix: "png"
        onAccepted: if (!root.sourceWindow.saveImage(selectedFile)) failure.open()
    }
    MessageDialog {
        id: failure
        parentWindow: root.sourceWindow
        title: qsTranslate("drop::Screenshot","截图")
        text: qsTranslate("drop::Screenshot","保存失败，请检查目标路径。")
    }
}
