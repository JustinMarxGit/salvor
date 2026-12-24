// Line icons from the mockup, drawn rather than shipped as images.
import QtQuick
import QtQuick.Shapes
import Salvor

Item {
    id: glyph
    property string name: "chevron"
    property color color: Theme.text
    property real size: 16
    implicitWidth: size
    implicitHeight: size
    Accessible.ignored: true

    readonly property var paths: ({
        "search": { box: 16, d: "M11.5 7 A4.5 4.5 0 1 1 2.5 7 A4.5 4.5 0 1 1 11.5 7 M10.5 10.5 L14 14" },
        "chevron": { box: 14, d: "M5 3 L9 7 L5 11" },
        "plus": { box: 12, d: "M6 1 L6 11 M1 6 L11 6" },
        "info": { box: 16, d: "M14.5 8 A6.5 6.5 0 1 1 1.5 8 A6.5 6.5 0 1 1 14.5 8 M8 7 L8 11.5 M8 4.6 L8 4.7" },
        "close": { box: 14, d: "M3 3 L11 11 M11 3 L3 11" },
        "check": { box: 12, d: "M2.5 6.5 L5 9 L9.5 3.5" },
        "lock": { box: 16, d: "M5 7 L5 5 A3 3 0 0 1 11 5 L11 7 M3.5 7 L12.5 7 L12.5 14 L3.5 14 Z" }
    })
    readonly property var spec: paths[name] || paths["chevron"]

    Shape {
        width: glyph.spec.box
        height: glyph.spec.box
        preferredRendererType: Shape.CurveRenderer
        transform: Scale { xScale: glyph.size / glyph.spec.box; yScale: glyph.size / glyph.spec.box }
        ShapePath {
            strokeColor: glyph.color
            strokeWidth: 1.5
            fillColor: "transparent"
            capStyle: ShapePath.FlatCap
            PathSvg { path: glyph.spec.d }
        }
    }
}
