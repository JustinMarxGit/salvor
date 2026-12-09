// Salvor's mark: a dial with one accent quarter.
import QtQuick
import QtQuick.Shapes
import Salvor

Item {
    id: logo
    property real size: 22
    implicitWidth: size
    implicitHeight: size
    Accessible.ignored: true

    Shape {
        width: 22
        height: 22
        transform: Scale { xScale: logo.size / 22; yScale: logo.size / 22 }
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeWidth: 0
            fillColor: Theme.accent
            startX: 11; startY: 1.5
            PathArc { x: 20.5; y: 11; radiusX: 9.5; radiusY: 9.5 }
            PathLine { x: 11; y: 11 }
            PathLine { x: 11; y: 1.5 }
        }
        ShapePath {
            strokeWidth: 1.5
            strokeColor: Theme.text
            fillColor: "transparent"
            PathAngleArc { centerX: 11; centerY: 11; radiusX: 9.5; radiusY: 9.5; startAngle: 0; sweepAngle: 360 }
        }
        ShapePath {
            strokeWidth: 0
            fillColor: Theme.text
            PathAngleArc { centerX: 11; centerY: 11; radiusX: 2.2; radiusY: 2.2; startAngle: 0; sweepAngle: 360 }
        }
    }
}
