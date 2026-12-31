import QtQuick
import org.kde.plasma.plasmoid
import io.github.ovilli.fluidwall as Fluid

WallpaperItem {
    id: root

    // Still picture underneath: visible until the fluid runs, and if it cannot.
    Image {
        anchors.fill: parent
        source: fluid.imageUrl
        sourceSize: Qt.size(width, height)
        fillMode: Image.PreserveAspectCrop
        asynchronous: true
        visible: !fluid.running
    }
    Fluid.FluidItem {
        id: fluid
        anchors.fill: parent
        image: root.configuration.Image
        preset: root.configuration.Preset
    }
}
