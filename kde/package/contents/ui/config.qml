import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Dialogs as Dialogs
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

Kirigami.FormLayout {
    id: root
    property var parentLayout
    property string cfg_Image
    property string cfg_Preset
    readonly property var presets: ["", "classic", "calm", "wild", "water", "honey", "ink", "lava", "glass", "battery"]

    RowLayout {
        Kirigami.FormData.label: i18n("Picture:")
        QQC2.TextField {
            Layout.preferredWidth: Kirigami.Units.gridUnit * 18
            placeholderText: i18n("Built-in picture")
            text: root.cfg_Image
            onTextEdited: root.cfg_Image = text
        }
        QQC2.Button {
            icon.name: "document-open"
            text: i18n("Choose…")
            onClicked: dialog.open()
        }
    }
    QQC2.ComboBox {
        Kirigami.FormData.label: i18n("Kind of paint:")
        model: root.presets.map(p => p === "" ? i18n("As in Fluid Wallpaper settings") : p)
        currentIndex: Math.max(0, root.presets.indexOf(root.cfg_Preset))
        onActivated: root.cfg_Preset = root.presets[currentIndex]
    }
    Dialogs.FileDialog {
        id: dialog
        nameFilters: [i18n("Pictures (*.png *.jpg *.jpeg *.webp *.svg)")]
        onAccepted: root.cfg_Image = selectedFile.toString()
    }
}
