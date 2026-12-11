// The pointing hand over anything that can be clicked, so a button or link shows it is
// one before it's pressed. Put it inside the clickable item: HandCursor {}
import QtQuick

HoverHandler {
    cursorShape: parent && parent.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
}
