import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Popup {
    id: root

    signal selected(int row)

    modal: true
    focus: true
    width: 380
    padding: 12
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    contentItem: ColumnLayout {
        spacing: 10

        Label {
            text: "Источники видео"
            font.pixelSize: 16
            font.bold: true
        }

        ListView {
            id: list

            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 320)
            clip: true
            model: sourceModel
            boundsBehavior: Flickable.StopAtBounds

            delegate: ItemDelegate {
                required property int index
                required property string name
                required property string kind

                width: ListView.view.width
                text: name + "  ·  " + kind
                onClicked: {
                    root.selected(index)
                    root.close()
                }
            }

            Label {
                anchors.centerIn: parent
                visible: list.count === 0
                text: "Источники не найдены"
                color: "#8a8f98"
            }
        }

        Button {
            Layout.fillWidth: true
            text: "Обновить список"
            onClicked: sourceModel.refresh()
        }
    }
}
