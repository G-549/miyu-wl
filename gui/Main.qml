import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1080
    height: 700
    visible: true
    title: "Miyu WL 控制台"

    color: palette.window
    SystemPalette { id: palette }

    header: ToolBar {
        RowLayout {
            spacing: 12
            Label { text: "miyu-wl"; font.bold: true; font.pointSize: 13 }
            Label { text: backend.compositorStatus; color: backend.running ? "#2e9e5b" : "#b54a4a" }
            Item { Layout.fillWidth: true }
            Button { text: "启动"; enabled: !backend.running; onClicked: backend.startCompositor() }
            Button { text: "停止"; enabled: backend.running; onClicked: backend.stopCompositor() }
            Button { text: "截图"; onClicked: backend.screenshot() }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        // Sidebar
        Frame {
            Layout.preferredWidth: 200
            Layout.fillHeight: true
            ColumnLayout {
                anchors.fill: parent
                spacing: 6
                Label { text: "应用"; font.bold: true }
                ListView {
                    id: appList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.apps
                    delegate: ItemDelegate {
                        width: appList.width
                        text: modelData.name
                        ToolTip.visible: hovered
                        ToolTip.text: modelData.package
                        onClicked: backend.launchApp(modelData.package)
                    }
                }
                Button {
                    text: "刷新应用"
                    Layout.fillWidth: true
                    onClicked: backend.refreshApps()
                }
                Button {
                    text: "安装 APK…"
                    Layout.fillWidth: true
                    onClicked: apkDialog.open()
                }
                Button {
                    text: "导入键位…"
                    Layout.fillWidth: true
                    onClicked: keymapDialog.open()
                }
            }
        }

        // Main tabs
        TabBar {
            id: tabs
            Layout.fillHeight: true
            Layout.preferredWidth: 0
            visible: false
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8

            TabBar {
                id: tabBar
                Layout.fillWidth: true
                TabButton { text: "键位" }
                TabButton { text: "设备" }
                TabButton { text: "日志" }
            }

            StackLayout {
                currentIndex: tabBar.currentIndex
                Layout.fillWidth: true
                Layout.fillHeight: true

                // Keymap page
                ColumnLayout {
                    spacing: 8
                    RowLayout {
                        spacing: 8
                        Label { text: "方案" }
                        ComboBox {
                            id: schemeBox
                            Layout.preferredWidth: 180
                            model: backend.schemes
                            onActivated: backend.setScheme(currentText)
                        }
                        Label { text: "键位目录:"; }
                        Label { text: backend.keymapDir; elide: Text.ElideMiddle; Layout.fillWidth: true }
                        Button { text: "重新加载"; onClicked: backend.reloadKeymaps() }
                        Button { text: "编辑器…"; onClicked: editorWin.show() }
                        Button {
                            text: backend.hudVisible ? "隐藏提示 (F12)" : "显示提示 (F12)"
                            onClicked: backend.toggleHud()
                        }
                    }
                    ListView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: backend.bindings
                        header: RowLayout {
                            width: parent.width
                            Label { text: "按键"; Layout.preferredWidth: 120; font.bold: true }
                            Label { text: "类型"; Layout.preferredWidth: 110; font.bold: true }
                            Label { text: "位置 (比例)"; Layout.fillWidth: true; font.bold: true }
                        }
                        delegate: Rectangle {
                            width: parent.width
                            height: 32
                            color: rowMouse.containsMouse ? palette.highlight : "transparent"
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 8
                                Label { text: modelData.key; Layout.preferredWidth: 112 }
                                Label { text: modelData.type; Layout.preferredWidth: 102 }
                                Label { text: modelData.x.toFixed(2) + ", " + modelData.y.toFixed(2); Layout.fillWidth: true }
                            }
                            MouseArea {
                                id: rowMouse
                                anchors.fill: parent
                                hoverEnabled: true
                            }
                        }
                    }
                    Label { text: "提示: 在游戏窗口里按 F12 切换键位提示，命中键位时对应提示会高亮。" ; wrapMode: Text.Wrap }
                }

                // Device page
                ColumnLayout {
                    spacing: 8
                    RowLayout {
                        Label { text: "分辨率" }
                        SpinBox { id: wSpin; from: 320; to: 4096; value: 1280; editable: true }
                        Label { text: "×" }
                        SpinBox { id: hSpin; from: 240; to: 4096; value: 720; editable: true }
                        Button { text: "应用（重启合成器）"; onClicked: backend.restartWithResolution(wSpin.value, hSpin.value) }
                    }
                    RowLayout {
                        Label { text: "分辨率"; }
                        Button { text: "1280×720"; onClicked: backend.restartWithResolution(1280, 720) }
                        Button { text: "1920×1080"; onClicked: backend.restartWithResolution(1920, 1080) }
                        Button { text: "2560×1440"; onClicked: backend.restartWithResolution(2560, 1440) }
                    }
                    RowLayout {
                        Label { text: "Waydroid: " + backend.waydroidStatus }
                        Item { Layout.fillWidth: true }
                        Button { text: "启动 Waydroid"; onClicked: backend.startWaydroid() }
                        Button { text: "停止 Waydroid"; onClicked: backend.stopWaydroid() }
                        Button { text: "打开完整界面"; onClicked: backend.showFullUI() }
                    }
                    RowLayout {
                        Label { text: "日志文件" }
                        Label { text: backend.logPath; Layout.fillWidth: true; elide: Text.ElideLeft }
                        Button { text: "打开"; onClicked: backend.openLog() }
                    }
                    Item { Layout.fillHeight: true }
                }

                // Log page
                ScrollView {
                    TextArea {
                        id: logArea
                        readOnly: true
                        text: backend.logText
                        wrapMode: TextArea.Wrap
                        font.family: "monospace"
                    }
                    onVisibleChanged: if (visible) backend.readLog()
                }
            }
        }
    }

    Dialog {
        id: apkDialog
        title: "安装 APK"
        standardButtons: Dialog.Ok | Dialog.Cancel
        TextField {
            id: apkPath
            placeholderText: "/path/to/app.apk"
            width: 420
        }
        onAccepted: backend.installApk(apkPath.text)
    }

    Dialog {
        id: keymapDialog
        title: "导入键位"
        standardButtons: Dialog.Ok | Dialog.Cancel
        Label { text: "MuMu 键位 JSON 文件或目录路径" }
        TextField {
            id: keymapPath
            placeholderText: "/path/to/com.netease.tom-牛杰.json"
            width: 420
        }
        onAccepted: backend.importKeymap(keymapPath.text)
    }

    KeymapEditor {
        id: editorWin
        appId: "com.netease.tom"
        scheme: schemeBox.currentText
    }

    function refreshAll() { backend.refreshAll() }
    Component.onCompleted: backend.refreshAll()
}
