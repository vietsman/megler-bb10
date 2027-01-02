// What every control of Cascades' has that the pages set.
import QtQuick 2.9

Item {
    property var horizontalAlignment
    property var verticalAlignment
    property var preferredWidth
    property var preferredHeight
    property var layoutProperties
    property real topMargin
    property real bottomMargin
    property var gestureHandlers
    property list<QtObject> attachedObjects
    signal creationCompleted()
    Component.onCompleted: creationCompleted()
}
