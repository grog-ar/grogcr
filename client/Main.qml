import QtQuick

Window {
    width: 300
    height: 200
    visible: true
    title: "Hello QML"

    Text {
        anchors.centerIn: parent
        text: "Привет, мир!"
        font.pixelSize: 20
    }
}