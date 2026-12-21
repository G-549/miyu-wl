import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Visual keymap editor: drag controls on a screenshot of the running
// compositor, pick a type, save to <keymap-dir>/<app>/<scheme>.json.
Window {
    id: editor
    width: 900
    height: 620
    visible: false
    title: "miyu-wl 键位编辑器"

    property string appId: "com.netease.tom"
    property string scheme: ""
    property string bgSource: ""
    property var bindings: []
    property int selected: -1
    property string status: ""

    function load() {
        bindings = backend.editableBindings(appId, scheme)
        bgSource = backend.captureBackground(appId)
    }

    function save() {
        backend.saveBindings(appId, scheme, JSON.stringify(bindings))
        status = "已保存"
    }

    onVisibilityChanged: if (visible) load()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 6

        RowLayout {
            spacing: 8
            Label { text: "应用" }
            TextField { id: appField; text: editor.appId; Layout.preferredWidth: 180; onEditingFinished: editor.appId = text }
            Label { text: "方案" }
            TextField { id: schemeField; text: editor.scheme; Layout.preferredWidth: 120; onEditingFinished: editor.scheme = text }
            Button { text: "重新加载"; onClicked: editor.load() }
            Item { Layout.fillWidth: true }
            Label { text: editor.status }
            Button { text: "保存"; onClicked: editor.save() }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8

            // Canvas area: background + draggable markers
            Rectangle {
                id: canvasArea
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: "#222"
                clip: true
                Image {
                    id: bg
                    anchors.fill: parent
                    fillMode: Image.PreserveAspectFit
                    source: editor.bgSource
                }
                Item {
                    id: stage
                    anchors.fill: parent
                    // Repeater of key markers; positions are fractions of the virtual screen
                    Repeater {
                        model: editor.bindings
                        delegate: Rectangle {
                            width: 54; height: 32; radius: 6
                            color: editor.selected === index ? "#3daee9" : "#cc151a22"
                            border.color: "#fff"
                            x: modelData.x * stage.width - width / 2
                            y: modelData.y * stage.height - height / 2
                            Text { anchors.centerIn: parent; text: modelData.key; color: "#fff" }
                            MouseArea {
                                anchors.fill: parent
                                drag.target: parent
                                drag.axis: Drag.XAndYAxis
                                onPressed: editor.selected = index
                                onPositionChanged: {
                                    if (drag.active) {
                                        var b = editor.bindings
                                        var x = Math.max(0, Math.min(1, (parent.x + 27) / stage.width))
                                        var y = Math.max(0, Math.min(1, (parent.y + 16) / stage.height))
                                        b[index].x = x
                                        b[index].y = y
                                        editor.bindings = b
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Inspector
            Frame {
                Layout.preferredWidth: 230
                Layout.fillHeight: true
                ColumnLayout {
                    anchors.fill: parent
                    spacing: 6
                    Label { text: "已选键位"; font.bold: true }
                    ComboBox {
                        id: selBox
                        Layout.fillWidth: true
                        model: editor.bindings.map(function(b, i) { return i + ": " + b.key + " (" + b.type + ")" })
                        currentIndex: editor.selected
                        onActivated: editor.selected = currentIndex
                    }
                    GridLayout {
                        columns: 2
                        Label { text: "按键" }
                        TextField {
                            text: editor.selected >= 0 ? editor.bindings[editor.selected].key : ""
                            onEditingFinished: if (editor.selected >= 0) { editor.bindings[editor.selected].key = text; editor.bindings = editor.bindings; }
                        }
                        Label { text: "类型" }
                        ComboBox {
                            model: ["tap", "swipe", "bunch", "look", "macro", "joystick"]
                            currentIndex: editor.selected >= 0
                                ? Math.max(0, ["tap", "swipe", "bunch", "look", "macro", "joystick"].indexOf(editor.bindings[editor.selected].type)) : 0
                            onActivated: if (editor.selected >= 0) { editor.bindings[editor.selected].type = currentText; editor.bindings = editor.bindings; }
                        }
                        Label { text: "X (0-1)" }
                        SpinBox {
                            from: 0; to: 1000; stepSize: 5; editable: true
                            value: editor.selected >= 0 ? Math.round(editor.bindings[editor.selected].x * 100) : 50
                            onValueModified: if (editor.selected >= 0) { editor.bindings[editor.selected].x = value / 100; editor.bindings = editor.bindings; }
                        }
                        Label { text: "Y (0-1)" }
                        SpinBox {
                            from: 0; to: 1000; stepSize: 5; editable: true
                            value: editor.selected >= 0 ? Math.round(editor.bindings[editor.selected].y * 100) : 50
                            onValueModified: if (editor.selected >= 0) { editor.bindings[editor.selected].y = value / 100; editor.bindings = editor.bindings; }
                        }
                    }
                    RowLayout {
                        Button { text: "添加"; onClicked: {
                            var b = editor.bindings
                            b.push({ key: "KEY_A", type: "tap", x: 0.5, y: 0.5, x2: 0.5, y2: 0.4, ms: 140, hold: 0 })
                            editor.bindings = b; editor.selected = b.length - 1
                        } }
                        Button { text: "删除"; enabled: editor.selected >= 0; onClicked: {
                            var b = editor.bindings; b.splice(editor.selected, 1)
                            editor.bindings = b; editor.selected = -1
                        } }
                    }
                    Item { Layout.fillHeight: true }
                    Label { text: "提示：拖拽方块到目标位置，数值用比例存储。"; wrapMode: Text.Wrap }
                }
            }
        }
    }
}
