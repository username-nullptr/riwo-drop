import QtQuick
import QtQuick.Dialogs
import "../controls"

Item {
    id: root
    required property var sourceWindow
    Connections {
        target: root.sourceWindow
        function onSaveRequested(suggestedFile) {
            dialog.selectedFile = suggestedFile
            dialog.open()
        }
    }
    FileDialog {
        id: dialog
        title: qsTranslate("drop::Screenshot","另存为")
        fileMode: FileDialog.SaveFile
        nameFilters: ["PNG (*.png)"]
        defaultSuffix: "png"
        onAccepted: if (!root.sourceWindow.saveImage(selectedFile)) failure.open()
    }
    MessageDialog {
        id: failure
        title: qsTranslate("drop::Screenshot","截图")
        text: qsTranslate("drop::Screenshot","保存失败，请检查目标路径。")
    }
}
