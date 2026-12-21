import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1180
    height: 760
    visible: true
    title: "Miyu WL 控制台"

    color: palette.window
    SystemPalette { id: palette }

    header: ToolBar {
        RowLayout {
            spacing: 12
            Label { text: "miyu-wl"; font.bold: true; font.pointSize: 13 }
            Label { text: "合成器: " + backend.compositorStatus; color: backend.running ? "#2e9e5b" : "#b54a4a" }
            Label { text: "Waydroid: " + backend.waydroidStatus }
            Item { Layout.fillWidth: true }
            Button { text: "启动合成器"; enabled: !backend.running; onClicked: backend.startCompositor() }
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
            Layout.preferredWidth: 170
            Layout.fillHeight: true
            ColumnLayout {
                anchors.fill: parent
                spacing: 4
                Repeater {
                    model: [
                        { label: "设备与应用", page: 0 },
                        { label: "键位", page: 1 },
                        { label: "属性", page: 2 },
                        { label: "扩展", page: 3 },
                        { label: "共享文件夹", page: 4 },
                        { label: "脚本", page: 5 },
                        { label: "日志", page: 6 }
                    ]
                    delegate: Button {
                        Layout.fillWidth: true
                        text: modelData.label
                        checkable: true
                        checked: pageStack.currentIndex === modelData.page
                        onClicked: {
                            pageStack.currentIndex = modelData.page
                            backend.switchPage(modelData.page)
                        }
                    }
                }
                Item { Layout.fillHeight: true }
                Label {
                    text: "F12 切换键位提示"
                    wrapMode: Text.Wrap
                    font.pointSize: 9
                }
            }
        }

        StackLayout {
            id: pageStack
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: 0

            // ---------- 0: Apps & device ----------
            RowLayout {
                spacing: 8
                Frame {
                    Layout.preferredWidth: 300
                    Layout.fillHeight: true
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 6
                        RowLayout {
                            Label { text: "应用"; font.bold: true }
                            Item { Layout.fillWidth: true }
                            Button { text: "刷新"; flat: true; onClicked: backend.refreshApps() }
                        }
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
                        Button { text: "安装 APK…"; Layout.fillWidth: true; onClicked: apkDialog.open() }
                        Button { text: "导入键位…"; Layout.fillWidth: true; onClicked: keymapDialog.open() }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    spacing: 8
                    GroupBox {
                        title: "Waydroid"
                        Layout.fillWidth: true
                        RowLayout {
                            spacing: 8
                            Button { text: "启动会话"; onClicked: backend.startWaydroid() }
                            Button { text: "停止会话"; onClicked: backend.stopWaydroid() }
                            Button { text: "完整界面"; onClicked: backend.showFullUI() }
                            Button { text: "初始化"; onClicked: backend.waydroidAction("init") }
                            Button { text: "升级镜像"; onClicked: backend.waydroidAction("upgrade") }
                            Button { text: "重启容器"; onClicked: backend.waydroidAction("restart") }
                        }
                    }
                    GroupBox {
                        title: "合成器分辨率（重启生效）"
                        Layout.fillWidth: true
                        RowLayout {
                            spacing: 8
                            SpinBox { id: wSpin; from: 320; to: 4096; value: 1280; editable: true }
                            Label { text: "×" }
                            SpinBox { id: hSpin; from: 240; to: 4096; value: 720; editable: true }
                            Button { text: "应用"; onClicked: backend.restartWithResolution(wSpin.value, hSpin.value) }
                            Button { text: "1280×720"; onClicked: backend.restartWithResolution(1280, 720) }
                            Button { text: "1920×1080"; onClicked: backend.restartWithResolution(1920, 1080) }
                            Button { text: "2560×1440"; onClicked: backend.restartWithResolution(2560, 1440) }
                        }
                    }
                    GroupBox {
                        title: "日志"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        ColumnLayout {
                            anchors.fill: parent
                            Label { text: backend.logPath; elide: Text.ElideLeft; Layout.fillWidth: true }
                            Button { text: "打开日志"; onClicked: backend.openLog() }
                            Item { Layout.fillHeight: true }
                        }
                    }
                }
            }

            // ---------- 1: Keymap ----------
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
                    Label { text: "键位目录:" }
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
                        MouseArea { id: rowMouse; anchors.fill: parent; hoverEnabled: true }
                    }
                }
                Label { text: "提示: 在游戏窗口里按 F12 切换键位提示，命中键位时对应提示会高亮。"; wrapMode: Text.Wrap }
            }

            // ---------- 2: Properties ----------
            ColumnLayout {
                spacing: 8
                RowLayout {
                    spacing: 8
                    Label { text: "Waydroid 属性（需要 pkexec 提权）"; font.bold: true }
                    Item { Layout.fillWidth: true }
                    Button { text: "刷新"; onClicked: backend.refreshProps() }
                    Button { text: "恢复默认"; onClicked: backend.resetProps() }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.props
                    spacing: 4
                    section.property: "category"
                    section.delegate: Label { text: section; font.bold: true; topPadding: 8 }
                    delegate: Rectangle {
                        width: parent.width
                        height: 40
                        color: "transparent"
                        RowLayout {
                            anchors.fill: parent
                            spacing: 8
                            Label { text: modelData.desc; Layout.preferredWidth: 220; elide: Text.ElideRight }
                            Label { text: modelData.nick; Layout.preferredWidth: 260; elide: Text.ElideRight; font.family: "monospace"; font.pointSize: 9 }
                            TextField {
                                id: propField
                                Layout.fillWidth: true
                                text: modelData.value
                                onEditingFinished: backend.setProp(modelData.nick, text)
                            }
                            Button { text: "设置"; onClicked: backend.setProp(modelData.nick, propField.text) }
                        }
                    }
                    onVisibleChanged: if (visible) backend.refreshProps()
                }
            }

            // ---------- 3: Extensions ----------
            ColumnLayout {
                spacing: 8
                RowLayout {
                    spacing: 8
                    Label { text: "扩展（来自 waydroid-helper 目录）"; font.bold: true }
                    Item { Layout.fillWidth: true }
                    Button { text: "刷新目录"; onClicked: backend.refreshExtensions(true) }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.extCatalog
                    spacing: 4
                    delegate: Rectangle {
                        width: parent.width
                        height: 56
                        color: "transparent"
                        RowLayout {
                            anchors.fill: parent
                            spacing: 8
                            Label { text: modelData.name; font.bold: true; Layout.preferredWidth: 180 }
                            Label { text: (modelData.summary || ""); Layout.fillWidth: true; elide: Text.ElideRight }
                            Label {
                                text: backend.extInstalled[modelData.id] ? ("已装 " + backend.extInstalled[modelData.id].version) : ""
                                color: "#2e9e5b"
                            }
                            Button {
                                text: backend.extInstalled[modelData.id] ? "卸载" : "安装"
                                onClicked: backend.extInstalled[modelData.id]
                                    ? backend.removeExtension(modelData.id)
                                    : backend.installExtension(modelData.id, "", "13")
                            }
                        }
                    }
                    onVisibleChanged: if (visible) backend.refreshExtensions()
                }
            }

            // ---------- 4: Shared folders ----------
            ColumnLayout {
                spacing: 8
                RowLayout {
                    spacing: 8
                    Label { text: "共享文件夹"; font.bold: true }
                    Item { Layout.fillWidth: true }
                    Button { text: "刷新"; onClicked: backend.refreshShared() }
                }
                RowLayout {
                    spacing: 8
                    TextField { id: sharedSrc; placeholderText: "宿主机目录 e.g. /home/FFN/Downloads"; Layout.fillWidth: true }
                    TextField { id: sharedDst; placeholderText: "Android 目录名（默认同名）"; Layout.preferredWidth: 200 }
                    Button { text: "添加"; onClicked: { backend.addShared(sharedSrc.text, sharedDst.text); sharedSrc.text = ""; sharedDst.text = "" } }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.sharedFolders
                    delegate: RowLayout {
                        width: parent.width
                        spacing: 8
                        Label { text: modelData.source; Layout.fillWidth: true; elide: Text.ElideLeft }
                        Label { text: "/sdcard/" + modelData.target; Layout.preferredWidth: 200 }
                        Button { text: "移除"; onClicked: backend.removeShared(modelData.target) }
                    }
                    onVisibleChanged: if (visible) backend.refreshShared()
                }
            }

            // ---------- 5: Scripts ----------
            ColumnLayout {
                spacing: 8
                RowLayout {
                    spacing: 8
                    Label { text: "脚本"; font.bold: true }
                    Item { Layout.fillWidth: true }
                    Button { text: "刷新"; onClicked: backend.refreshScripts() }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: backend.scripts
                    spacing: 4
                    delegate: RowLayout {
                        width: parent.width
                        spacing: 8
                        Label { text: modelData.name; font.bold: true; Layout.preferredWidth: 200 }
                        Label { text: modelData.description || ""; Layout.fillWidth: true; elide: Text.ElideRight }
                        Button { text: "运行"; onClicked: backend.runScript(modelData.id) }
                    }
                    onVisibleChanged: if (visible) backend.refreshScripts()
                }
            }

            // ---------- 6: Log ----------
            ColumnLayout {
                RowLayout {
                    spacing: 8
                    Label { text: "日志"; font.bold: true }
                    Item { Layout.fillWidth: true }
                    Button { text: "读取"; onClicked: backend.readLog() }
                    Button { text: "打开文件"; onClicked: backend.openLog() }
                }
                ScrollView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    TextArea {
                        readOnly: true
                        text: backend.logText
                        wrapMode: TextArea.Wrap
                        font.family: "monospace"
                    }
                }
            }
        }
    }

    Dialog {
        id: apkDialog
        title: "安装 APK"
        standardButtons: Dialog.Ok | Dialog.Cancel
        TextField { id: apkPath; placeholderText: "/path/to/app.apk"; width: 420 }
        onAccepted: backend.installApk(apkPath.text)
    }

    Dialog {
        id: keymapDialog
        title: "导入键位"
        standardButtons: Dialog.Ok | Dialog.Cancel
        Label { text: "MuMu 键位 JSON 文件或目录路径" }
        TextField { id: keymapPath; placeholderText: "/path/to/com.netease.tom-牛杰.json"; width: 420 }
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
