import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: window

    width: 1000
    height: 640
    visible: true
    title: "Grogar"
    color: "#1b1d21"

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 12

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "#0e0f11"
            radius: 8
            clip: true

            VideoSurface {
                id: surface
                anchors.fill: parent
            }

            Text {
                anchors.centerIn: parent
                width: parent.width - 48
                visible: !videoPipeline.active
                text: videoPipeline.error.length > 0
                      ? videoPipeline.error
                      : videoPipeline.pending
                        ? videoPipeline.pendingMessage
                        : "Источник не выбран"
                color: "#8a8f98"
                font.pixelSize: 16
                wrapMode: Text.WordWrap
                horizontalAlignment: Text.AlignHCenter
            }
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 12

            Button {
                text: "Источник видео"
                onClicked: picker.open()
            }

            CheckBox {
                text: "Через кодек"
                checked: videoPipeline.codecEnabled
                onToggled: videoPipeline.codecEnabled = checked
            }

            ComboBox {
                Layout.preferredWidth: 250
                enabled: videoPipeline.codecEnabled
                model: videoPipeline.encoderOptions
                textRole: "label"
                valueRole: "id"
                currentIndex: indexOfValue(videoPipeline.encoderChoice)
                onActivated: videoPipeline.encoderChoice = currentValue
            }

            Label {
                Layout.fillWidth: true
                text: !videoPipeline.active
                      ? ""
                      : videoPipeline.codecChain.length > 0
                        ? videoPipeline.currentSource + "  ·  " + videoPipeline.codecChain
                        : videoPipeline.currentSource
                color: "#c8ccd2"
                elide: Text.ElideRight
            }

            Button {
                text: "Стоп"
                enabled: videoPipeline.active
                onClicked: videoPipeline.stop()
            }
        }
    }

    SourcePicker {
        id: picker
        parent: Overlay.overlay
        x: Math.round((window.width - width) / 2)
        y: Math.round(window.height - height - 24)
        onSelected: function (row) {
            videoPipeline.select(row)
        }
    }

    Component.onCompleted: videoPipeline.videoItem = surface
}
