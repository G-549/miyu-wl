"""Miyu WL console: a Qt Widgets front end in the Breeze style."""
import json
import math
import os
import sys
from pathlib import Path

from PySide6.QtCore import QSize, Qt, QTimer, Signal
from PySide6.QtGui import (
    QAction, QIcon, QPainter, QPalette, QPixmap, QColor,
)
from PySide6.QtWidgets import (
    QApplication, QComboBox, QDialog, QDialogButtonBox, QDoubleSpinBox,
    QFileDialog, QFormLayout, QFrame, QGridLayout, QGroupBox, QHBoxLayout,
    QLabel, QLineEdit, QListWidget, QListWidgetItem, QMainWindow, QMenu,
    QMessageBox, QPlainTextEdit, QPushButton, QSizePolicy, QSpinBox,
    QSplitter, QStackedWidget, QStyleFactory, QTableWidget,
    QTableWidgetItem, QToolBar, QVBoxLayout, QWidget, QAbstractItemView,
)

from backend import Backend

ICON_SIZE = QSize(22, 22)


def _icon(name, fallback=""):
    icon = QIcon.fromTheme(name)
    if icon.isNull() and fallback:
        icon = QIcon.fromTheme(fallback)
    return icon


def _button(text, icon=None, slot=None):
    b = QPushButton(text)
    if icon:
        b.setIcon(_icon(icon))
    if slot:
        b.clicked.connect(slot)
    return b


def _table(headers):
    t = QTableWidget(0, len(headers))
    t.setHorizontalHeaderLabels(headers)
    t.setSelectionBehavior(QAbstractItemView.SelectRows)
    t.setSelectionMode(QAbstractItemView.SingleSelection)
    t.setEditTriggers(QAbstractItemView.NoEditTriggers)
    t.verticalHeader().setVisible(False)
    t.setAlternatingRowColors(True)
    t.horizontalHeader().setStretchLastSection(True)
    return t


# --------------------------------------------------------------------------
# Keymap editor
# --------------------------------------------------------------------------

class KeymapCanvas(QWidget):
    selectedChanged = Signal(int)
    moved = Signal()

    def __init__(self, parent=None):
        super().__init__(parent)
        self.bindings = []
        self.pixmap = QPixmap()
        self.selected = -1
        self.dragging = -1
        self.setMinimumSize(480, 270)
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)
        self.setFocusPolicy(Qt.StrongFocus)

    def set_bindings(self, bindings):
        self.bindings = bindings
        self.update()

    def set_pixmap(self, pixmap):
        self.pixmap = pixmap
        self.update()

    def _content_rect(self):
        area = self.rect()
        if self.pixmap.isNull() or self.pixmap.width() <= 0:
            return area
        pw, ph = self.pixmap.width(), self.pixmap.height()
        w, h = area.width(), area.height()
        scale = min(w / pw, h / ph)
        cw, ch = int(pw * scale), int(ph * scale)
        return area.x() + (w - cw) // 2, area.y() + (h - ch) // 2, cw, ch

    def _marker_rect(self, b):
        x, y, w, h = self._content_rect()
        if w <= 0 or h <= 0:
            return None
        cx = x + b["x"] * w
        cy = y + b["y"] * h
        label = b.get("key", "") or "?"
        width = max(34, 10 + 8 * len(label))
        return int(cx - width / 2), int(cy - 16), width, 32

    def paintEvent(self, event):
        p = QPainter(self)
        p.fillRect(self.rect(), QColor("#1b1e24"))
        if not self.pixmap.isNull():
            x, y, w, h = self._content_rect()
            p.drawPixmap(x, y, w, h, self.pixmap)
        for i, b in enumerate(self.bindings):
            r = self._marker_rect(b)
            if r is None:
                continue
            x, y, w, h = r
            if b.get("type") == "swipe":
                ex = self._content_rect()[0] + b.get("x2", 0.5) * self._content_rect()[2]
                ey = self._content_rect()[1] + b.get("y2", 0.5) * self._content_rect()[3]
                p.setPen(QColor(255, 255, 255, 120))
                p.drawLine(x + w // 2, y + h // 2, int(ex), int(ey))
            selected = i == self.selected
            p.setRenderHint(QPainter.Antialiasing)
            p.setBrush(QColor("#3daee9" if selected else "#292e38"))
            p.setPen(QColor("#fcfcfc"))
            p.drawRoundedRect(x, y, w, h, 6, 6)
            p.drawText(x, y, w, h, Qt.AlignCenter, b.get("key", "") or "?")
        p.end()

    def _hit(self, pos):
        for i in reversed(range(len(self.bindings))):
            r = self._marker_rect(self.bindings[i])
            if r is None:
                continue
            x, y, w, h = r
            if x <= pos.x() <= x + w and y <= pos.y() <= y + h:
                return i
        return -1

    def mousePressEvent(self, event):
        if event.button() == Qt.LeftButton:
            i = self._hit(event.position().toPoint())
            if i >= 0:
                self.selected = i
                self.dragging = i
                self.selectedChanged.emit(i)
                self.update()

    def mouseMoveEvent(self, event):
        if self.dragging < 0:
            return
        x, y, w, h = self._content_rect()
        if w <= 0 or h <= 0:
            return
        pos = event.position()
        b = self.bindings[self.dragging]
        b["x"] = max(0.0, min(1.0, (pos.x() - x) / w))
        b["y"] = max(0.0, min(1.0, (pos.y() - y) / h))
        self.moved.emit()
        self.update()

    def mouseReleaseEvent(self, event):
        self.dragging = -1


class KeymapEditor(QDialog):
    def __init__(self, backend, app="com.netease.tom", scheme="", parent=None):
        super().__init__(parent)
        self.backend = backend
        self.app = app
        self.scheme = scheme
        self.bindings = []
        self.setWindowTitle("miyu-wl 键位编辑器")
        self.resize(980, 640)
        self.setWindowIcon(_icon("input-gaming", "games-config-board"))

        layout = QVBoxLayout(self)

        top = QHBoxLayout()
        top.addWidget(QLabel("应用"))
        self.app_edit = QLineEdit(self.app)
        self.app_edit.setMinimumWidth(180)
        self.app_edit.editingFinished.connect(self._reload_from_fields)
        top.addWidget(self.app_edit)
        top.addWidget(QLabel("方案"))
        self.scheme_edit = QLineEdit(self.scheme or "default")
        self.scheme_edit.setMaximumWidth(140)
        self.scheme_edit.editingFinished.connect(self._reload_from_fields)
        top.addWidget(self.scheme_edit)
        top.addWidget(_button("重新加载", "view-refresh", self.reload))
        top.addStretch(1)
        self.status = QLabel("")
        top.addWidget(self.status)
        top.addWidget(_button("保存", "document-save", self.save))
        layout.addLayout(top)

        split = QSplitter(Qt.Horizontal)
        layout.addWidget(split, 1)

        self.canvas = KeymapCanvas()
        self.canvas.selectedChanged.connect(self._on_selected)
        self.canvas.moved.connect(self._on_moved)
        split.addWidget(self.canvas)

        side = QWidget()
        side_layout = QVBoxLayout(side)
        side_layout.setContentsMargins(0, 0, 0, 0)
        form = QFormLayout()
        self.key_edit = QLineEdit()
        self.key_edit.setPlaceholderText("KEY_A / 按键名")
        self.key_edit.textChanged.connect(self._on_key_text)
        form.addRow("按键", self.key_edit)
        self.type_combo = QComboBox()
        self.type_combo.addItems(["tap", "swipe", "bunch", "look", "macro", "joystick"])
        self.type_combo.currentTextChanged.connect(self._on_fields_changed)
        form.addRow("类型", self.type_combo)
        self.x_spin = QSpinBox()
        self.x_spin.setRange(0, 1000)
        self.y_spin = QSpinBox()
        self.y_spin.setRange(0, 1000)
        self.x_spin.valueChanged.connect(self._on_fields_changed)
        self.y_spin.valueChanged.connect(self._on_fields_changed)
        form.addRow("X (‰)", self.x_spin)
        form.addRow("Y (‰)", self.y_spin)
        self.hold_spin = QSpinBox()
        self.hold_spin.setRange(0, 5000)
        self.hold_spin.valueChanged.connect(self._on_fields_changed)
        form.addRow("按住 ms", self.hold_spin)
        side_layout.addLayout(form)

        row = QHBoxLayout()
        row.addWidget(_button("添加", "list-add", self.add_binding))
        row.addWidget(_button("删除", "list-remove", self.remove_binding))
        side_layout.addLayout(row)

        self.help = QLabel("直接拖拽方块到目标位置；点「保存」写入 profile，"
                           "之后在控制台点「重新加载」让合成器读取。\n"
                           "坐标按比例存储（0–1），与分辨率无关。")
        self.help.setWordWrap(True)
        self.help.setWordWrap(True)
        side_layout.addWidget(self.help)
        side_layout.addStretch(1)
        split.addWidget(side)
        split.setSizes([700, 260])

        self.reload()

    def _reload_from_fields(self):
        self.app = self.app_edit.text().strip() or "com.netease.tom"
        self.scheme = self.scheme_edit.text().strip() or "default"
        self.reload()

    def reload(self):
        self.bindings = self.backend.editableBindings(self.app, self.scheme)
        self.canvas.set_bindings(self.bindings)
        uri = self.backend.captureBackground(self.app)
        if uri:
            path = uri.split("?", 1)[0]
            path = path.replace("file://", "")
            pm = QPixmap(path)
            self.canvas.set_pixmap(pm)
        self._bindings_combo_fill()
        if self.bindings:
            self._select(0)
        else:
            self._select(-1)

    def _bindings_combo_fill(self):
        pass

    def _on_selected(self, index):
        self._select(index)

    def _select(self, index):
        self.canvas.selected = index
        self.canvas.update()
        enabled = 0 <= index < len(self.bindings)
        for w in (self.key_edit, self.type_combo, self.x_spin, self.y_spin, self.hold_spin):
            w.setEnabled(enabled)
        if not enabled:
            self.key_edit.setText("")
            return
        b = self.bindings[index]
        self.key_edit.blockSignals(True)
        self.type_combo.blockSignals(True)
        self.x_spin.blockSignals(True)
        self.y_spin.blockSignals(True)
        self.hold_spin.blockSignals(True)
        self.key_edit.setText(b.get("key", ""))
        t = b.get("type", "tap")
        idx = self.type_combo.findText(t)
        self.type_combo.setCurrentIndex(idx if idx >= 0 else 0)
        self.x_spin.setValue(round(float(b.get("x", 0.5)) * 1000))
        self.y_spin.setValue(round(float(b.get("y", 0.5)) * 1000))
        self.hold_spin.setValue(int(b.get("hold", 0)))
        self.hold_spin.setEnabled(t in ("tap", "bunch"))
        self.key_edit.blockSignals(False)
        self.type_combo.blockSignals(False)
        self.x_spin.blockSignals(False)
        self.y_spin.blockSignals(False)
        self.hold_spin.blockSignals(False)

    def _on_key_text(self, text):
        i = self.canvas.selected
        if 0 <= i < len(self.bindings):
            self.bindings[i]["key"] = text.strip()
            self.canvas.update()

    def _on_fields_changed(self):
        i = self.canvas.selected
        if not 0 <= i < len(self.bindings):
            return
        b = self.bindings[i]
        b["type"] = self.type_combo.currentText()
        b["x"] = self.x_spin.value() / 1000
        b["y"] = self.y_spin.value() / 1000
        b["hold"] = self.hold_spin.value()
        self.canvas.update()

    def _on_moved(self):
        i = self.canvas.selected
        if 0 <= i < len(self.bindings):
            b = self.bindings[i]
            self.x_spin.blockSignals(True)
            self.y_spin.blockSignals(True)
            self.x_spin.setValue(round(b["x"] * 1000))
            self.y_spin.setValue(round(b["y"] * 1000))
            self.x_spin.blockSignals(False)
            self.y_spin.blockSignals(False)

    def add_binding(self):
        self.bindings.append({
            "key": "KEY_A", "type": "tap", "x": 0.5, "y": 0.5,
            "x2": 0.5, "y2": 0.4, "ms": 140, "hold": 0,
        })
        self.canvas.set_bindings(self.bindings)
        self._select(len(self.bindings) - 1)

    def remove_binding(self):
        i = self.canvas.selected
        if 0 <= i < len(self.bindings):
            self.bindings.pop(i)
            self.canvas.set_bindings(self.bindings)
            self._select(min(i, len(self.bindings) - 1))

    def save(self):
        self.backend.saveBindings(self.app, self.scheme, json.dumps(self.bindings, ensure_ascii=False))
        self.status.setText("已保存")


# --------------------------------------------------------------------------
# Main window
# --------------------------------------------------------------------------

class MainWindow(QMainWindow):
    def __init__(self, backend):
        super().__init__()
        self.backend = backend
        self.setWindowTitle("Miyu WL 控制台")
        self.resize(1180, 760)
        self.setWindowIcon(_icon("preferences-desktop-virtual", "games-config-board"))

        self._updating = False
        self._header_timer = QTimer(self)
        self._header_timer.setInterval(3000)
        self._header_timer.timeout.connect(self.update_header)

        self._build_toolbar()
        self._build_body()

        self.backend.changed.connect(self.on_backend_changed)
        self.backend.logChanged.connect(self.on_log_changed)
        self.select_page(0)
        self._header_timer.start()
        self.update_header()
        QTimer.singleShot(50, self.backend.refreshAll)

    # ---- chrome ----

    def _build_toolbar(self):
        tb = QToolBar()
        tb.setMovable(False)
        tb.setIconSize(ICON_SIZE)
        tb.setToolButtonStyle(Qt.ToolButtonTextBesideIcon)
        self.addToolBar(tb)

        self.title_label = QLabel(" miyu-wl 控制台 ")
        f = self.title_label.font()
        f.setBold(True)
        self.title_label.setFont(f)
        tb.addWidget(self.title_label)
        tb.addSeparator()

        self.compositor_label = QLabel()
        self.waydroid_label = QLabel()
        tb.addWidget(self.compositor_label)
        tb.addWidget(self.waydroid_label)
        spacer = QWidget()
        spacer.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Preferred)
        tb.addWidget(spacer)

        act = QAction(_icon("media-playback-start"), "启动合成器", self)
        act.triggered.connect(self.backend.startCompositor)
        tb.addAction(act)
        self.start_action = act
        act = QAction(_icon("media-playback-stop"), "停止", self)
        act.triggered.connect(self.backend.stopCompositor)
        tb.addAction(act)
        self.stop_action = act
        act = QAction(_icon("camera-photo"), "截图", self)
        act.triggered.connect(self.backend.screenshot)
        tb.addAction(act)
        act = QAction(_icon("view-refresh"), "刷新", self)
        act.triggered.connect(self.refresh_current_page)
        tb.addAction(act)

    def _build_body(self):
        central = QWidget()
        self.setCentralWidget(central)
        layout = QHBoxLayout(central)
        layout.setContentsMargins(0, 0, 0, 0)
        layout.setSpacing(0)

        self.sidebar = QListWidget()
        self.sidebar.setIconSize(QSize(22, 22))
        self.sidebar.setMaximumWidth(200)
        self.sidebar.setMinimumWidth(180)
        self.sidebar.setFrameShape(QFrame.NoFrame)
        pages = [
            ("设备与应用", "application-menu", "preferences-system"),
            ("键位", "input-gaming", "games-config-board"),
            ("属性", "preferences-desktop-virtual", "settings-configure"),
            ("扩展", "applications-system", "system-run"),
            ("共享文件夹", "folder", "folder-symbolic"),
            ("脚本", "text-x-script", "utilities-terminal"),
            ("日志", "text-x-generic", "utilities-terminal"),
        ]
        for text, icon, fallback in pages:
            item = QListWidgetItem(_icon(icon, fallback), " " + text)
            item.setSizeHint(QSize(160, 34))
            self.sidebar.addItem(item)
        layout.addWidget(self.sidebar)

        self.stack = QStackedWidget()
        layout.addWidget(self.stack, 1)

        self.stack.addWidget(self._page_device())
        self.stack.addWidget(self._page_keymap())
        self.stack.addWidget(self._page_props())
        self.stack.addWidget(self._page_extensions())
        self.stack.addWidget(self._page_shared())
        self.stack.addWidget(self._page_scripts())
        self.stack.addWidget(self._page_log())

        self.sidebar.currentRowChanged.connect(self.select_page)

    # ---- pages -----------------------------------------------------------

    def _page_device(self):
        page = QWidget()
        layout = QHBoxLayout(page)
        layout.setContentsMargins(10, 10, 10, 10)

        left = QVBoxLayout()
        head = QHBoxLayout()
        lab = QLabel("应用")
        f = lab.font(); f.setBold(True); lab.setFont(f)
        head.addWidget(lab)
        head.addStretch(1)
        head.addWidget(_button("刷新", "view-refresh", self.backend.refreshApps))
        left.addLayout(head)
        self.app_list = QListWidget()
        self.app_list.itemActivated.connect(self._launch_selected_app)
        self.app_list.itemDoubleClicked.connect(self._launch_selected_app)
        left.addWidget(self.app_list, 1)
        row = QHBoxLayout()
        row.addWidget(_button("安装 APK…", "document-open", self._pick_apk))
        row.addWidget(_button("导入键位…", "document-import", self._pick_keymap))
        left.addLayout(row)

        last_row = QHBoxLayout()
        last_row.addWidget(_button("启动所选应用", "media-playback-start", self._launch_selected_app))
        left.addLayout(last_row)

        left_widget = QWidget()
        left_widget.setLayout(left)
        left_widget.setMaximumWidth(330)
        layout.addWidget(left_widget)

        right = QVBoxLayout()

        box = QGroupBox("Waydroid")
        h = QHBoxLayout(box)
        h.addWidget(_button("启动会话", "media-playback-start", self.backend.startWaydroid))
        h.addWidget(_button("停止会话", "media-playback-stop", self.backend.stopWaydroid))
        h.addWidget(_button("完整界面", "view-fullscreen", self.backend.showFullUI))
        h.addWidget(_button("初始化", "system-run", lambda: self.backend.waydroidAction("init")))
        h.addWidget(_button("升级镜像", "arrow-up", lambda: self.backend.waydroidAction("upgrade")))
        h.addWidget(_button("重启容器", "view-refresh", lambda: self.backend.waydroidAction("restart")))
        right.addWidget(box)

        box = QGroupBox("合成器分辨率（应用后重启合成器）")
        h = QHBoxLayout(box)
        self.w_spin = QSpinBox(); self.w_spin.setRange(320, 4096); self.w_spin.setValue(1280)
        self.h_spin = QSpinBox(); self.h_spin.setRange(240, 4096); self.h_spin.setValue(720)
        h.addWidget(self.w_spin)
        h.addWidget(QLabel("×"))
        h.addWidget(self.h_spin)
        h.addWidget(_button("应用", "dialog-ok-apply", self._apply_resolution))
        h.addSpacing(12)
        for w, hh in ((1280, 720), (1920, 1080), (2560, 1440)):
            h.addWidget(_button(f"{w}×{hh}", None,
                                lambda _=False, w=w, hh=hh: self._set_resolution(w, hh)))
        h.addStretch(1)
        right.addWidget(box)

        box = QGroupBox("日志")
        v = QVBoxLayout(box)
        self.log_path_label = QLabel(str(self.backend.logPath))
        self.log_path_label.setTextInteractionFlags(Qt.TextSelectableByMouse)
        v.addWidget(self.log_path_label)
        v.addWidget(_button("打开日志", "document-open", self.backend.openLog))
        right.addWidget(box)
        right.addStretch(1)

        layout.addLayout(right, 1)
        return page

    def _page_keymap(self):
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(10, 10, 10, 10)

        top = QHBoxLayout()
        top.addWidget(QLabel("方案"))
        self.scheme_combo = QComboBox()
        self.scheme_combo.setMinimumWidth(160)
        self.scheme_combo.currentTextChanged.connect(self._scheme_changed)
        top.addWidget(self.scheme_combo)
        top.addWidget(QLabel("键位目录"))
        self.keymap_dir_label = QLabel(str(self.backend.keymapDir))
        self.keymap_dir_label.setTextInteractionFlags(Qt.TextSelectableByMouse)
        top.addWidget(self.keymap_dir_label, 1)
        top.addWidget(_button("刷新", "view-refresh", self.backend.refreshSchemes))
        top.addWidget(_button("重新加载", "view-refresh", self.backend.reloadKeymaps))
        top.addWidget(_button("编辑器…", "document-edit", self.open_editor))
        self.hud_button = _button("显示提示 (F12)", "configure", self.backend.toggleHud)
        top.addWidget(self.hud_button)
        self.tiling_button = _button("平铺：关", "view-grid", self.backend.toggleTiling)
        top.addWidget(self.tiling_button)
        layout.addLayout(top)

        self.bindings_table = _table(["按键", "类型", "X (比例)", "Y (比例)"])
        layout.addWidget(self.bindings_table, 1)
        note = QLabel("在游戏窗口里按 F12 切换键位提示；命中键位时对应提示会高亮。")
        note.setWordWrap(True)
        layout.addWidget(note)
        return page

    def _page_props(self):
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(10, 10, 10, 10)
        top = QHBoxLayout()
        lab = QLabel("Waydroid 属性（读写走 pkexec 提权）")
        f = lab.font(); f.setBold(True); lab.setFont(f)
        top.addWidget(lab)
        top.addStretch(1)
        top.addWidget(_button("刷新", "view-refresh", self.backend.refreshProps))
        top.addWidget(_button("恢复默认", "edit-undo", self.backend.resetProps))
        layout.addLayout(top)

        self.props_table = _table(["类别", "说明", "属性", "值", ""])
        self.props_table.horizontalHeader().setStretchLastSection(False)
        self.props_table.setColumnWidth(0, 260)
        self.props_table.setColumnWidth(1, 220)
        self.props_table.setColumnWidth(2, 230)
        self.props_table.horizontalHeader().setStretchLastSection(True)
        layout.addWidget(self.props_table, 1)
        return page

    def _page_extensions(self):
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(10, 10, 10, 10)
        top = QHBoxLayout()
        lab = QLabel("扩展（目录来自 waydroid-helper）")
        f = lab.font(); f.setBold(True); lab.setFont(f)
        top.addWidget(lab)
        top.addStretch(1)
        top.addWidget(_button("刷新目录", "view-refresh", lambda: self.backend.refreshExtensions(True)))
        layout.addLayout(top)
        self.ext_table = _table(["名称", "说明", "状态", ""])
        self.ext_table.setColumnWidth(0, 200)
        self.ext_table.setColumnWidth(2, 120)
        layout.addWidget(self.ext_table, 1)
        return page

    def _page_shared(self):
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(10, 10, 10, 10)
        top = QHBoxLayout()
        lab = QLabel("共享文件夹")
        f = lab.font(); f.setBold(True); lab.setFont(f)
        top.addWidget(lab)
        top.addStretch(1)
        top.addWidget(_button("刷新", "view-refresh", self.backend.refreshShared))
        layout.addLayout(top)
        row = QHBoxLayout()
        self.shared_src = QLineEdit()
        self.shared_src.setPlaceholderText("宿主机目录，例如 /home/FFN/Downloads")
        self.shared_dst = QLineEdit()
        self.shared_dst.setPlaceholderText("Android 目录名（默认同名）")
        self.shared_dst.setMaximumWidth(200)
        row.addWidget(self.shared_src, 1)
        row.addWidget(self.shared_dst)
        row.addWidget(_button("添加", "list-add", self._add_shared))
        layout.addLayout(row)
        self.shared_table = _table(["宿主机", "Android 目录", ""])
        self.shared_table.setColumnWidth(0, 500)
        layout.addWidget(self.shared_table, 1)
        return page

    def _page_scripts(self):
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(10, 10, 10, 10)
        top = QHBoxLayout()
        lab = QLabel("脚本")
        f = lab.font(); f.setBold(True); lab.setFont(f)
        top.addWidget(lab)
        top.addStretch(1)
        top.addWidget(_button("刷新", "view-refresh", self.backend.refreshScripts))
        layout.addLayout(top)
        self.scripts_table = _table(["名称", "说明", ""])
        self.scripts_table.setColumnWidth(0, 200)
        layout.addWidget(self.scripts_table, 1)
        return page

    def _page_log(self):
        page = QWidget()
        layout = QVBoxLayout(page)
        layout.setContentsMargins(10, 10, 10, 10)
        top = QHBoxLayout()
        lab = QLabel("日志")
        f = lab.font(); f.setBold(True); lab.setFont(f)
        top.addWidget(lab)
        top.addStretch(1)
        top.addWidget(_button("读取", "view-refresh", self.backend.readLog))
        top.addWidget(_button("打开文件", "document-open", self.backend.openLog))
        layout.addLayout(top)
        self.log_view = QPlainTextEdit()
        self.log_view.setReadOnly(True)
        self.log_view.setMaximumBlockCount(2000)
        layout.addWidget(self.log_view, 1)
        return page

    # ---- actions ---------------------------------------------------------

    def select_page(self, index):
        if index < 0:
            return
        self.stack.setCurrentIndex(index)
        self.sidebar.setCurrentRow(index)
        if index == 0:
            self.backend.refreshApps()
            self.update_header()
        elif index == 1:
            self.backend.refreshSchemes()
            self.backend.refreshBindings()
        elif index == 2:
            self.backend.refreshProps()
        elif index == 3:
            self.backend.refreshExtensions()
        elif index == 4:
            self.backend.refreshShared()
        elif index == 5:
            self.backend.refreshScripts()
        elif index == 6:
            self.backend.readLog()

    def refresh_current_page(self):
        self.select_page(self.stack.currentIndex())

    def update_header(self):
        running = bool(self.backend.running)
        self.compositor_label.setText("合成器：" + self.backend.compositorStatus)
        self.compositor_label.setStyleSheet("color: #2e9e5b;" if running else "color: #b54a4a;")
        self.start_action.setEnabled(not running)
        self.stop_action.setEnabled(running)
        if self.stack.currentIndex() == 0:
            self.waydroid_label.setText("Waydroid：" + self.backend.waydroidStatus)

    def on_backend_changed(self):
        if self._updating:
            return
        self._updating = True
        try:
            self._fill_apps()
            self._fill_schemes()
            self._fill_bindings()
            self._fill_props()
            self._fill_extensions()
            self._fill_shared()
            self._fill_scripts()
        finally:
            self._updating = False

    def on_log_changed(self):
        self.log_view.setPlainText(self.backend.logText)
        self.log_view.verticalScrollBar().setValue(
            self.log_view.verticalScrollBar().maximum())

    # ---- filling ----

    def _fill_apps(self):
        current = self.app_list.currentItem().text() if self.app_list.currentItem() else None
        self.app_list.clear()
        for app in self.backend.apps:
            item = QListWidgetItem(_icon("application-x-executable"), " " + app.get("name", ""))
            item.setToolTip(app.get("package", ""))
            item.setData(Qt.UserRole, app.get("package", ""))
            self.app_list.addItem(item)
            if current and app.get("name", "") == current.strip():
                self.app_list.setCurrentItem(item)

    def _fill_schemes(self):
        schemes = list(self.backend.schemes)
        self.scheme_combo.blockSignals(True)
        self.scheme_combo.clear()
        self.scheme_combo.addItems(schemes)
        self.scheme_combo.blockSignals(False)

    def _fill_bindings(self):
        rows = list(self.backend.bindings)
        t = self.bindings_table
        t.setRowCount(len(rows))
        for r, b in enumerate(rows):
            t.setItem(r, 0, QTableWidgetItem(str(b.get("key", ""))))
            t.setItem(r, 1, QTableWidgetItem(str(b.get("type", ""))))
            t.setItem(r, 2, QTableWidgetItem(f"{float(b.get('x', 0)):.2f}"))
            t.setItem(r, 3, QTableWidgetItem(f"{float(b.get('y', 0)):.2f}"))
        self.hud_button.setText("隐藏提示 (F12)" if self.backend.hudVisible else "显示提示 (F12)")
        self.tiling_button.setText("平铺：开" if self.backend.tilingEnabled else "平铺：关")

    def _fill_props(self):
        rows = list(self.backend.props)
        t = self.props_table
        t.setRowCount(len(rows))
        for r, p in enumerate(rows):
            t.setItem(r, 0, QTableWidgetItem(str(p.get("category", ""))))
            t.setItem(r, 1, QTableWidgetItem(str(p.get("desc", ""))))
            nick = QTableWidgetItem(str(p.get("nick", "")))
            t.setItem(r, 2, nick)
            edit = QLineEdit(str(p.get("value", "")))
            edit.editingFinished.connect(
                lambda _=False, e=edit, n=str(p.get("nick", "")): self.backend.setProp(n, e.text()))
            t.setCellWidget(r, 3, edit)
            btn = QPushButton("设置")
            btn.clicked.connect(
                lambda _=False, e=edit, n=str(p.get("nick", "")): self.backend.setProp(n, e.text()))
            t.setCellWidget(r, 4, btn)
            t.setRowHeight(r, 32)

    def _fill_extensions(self):
        cat = list(self.backend.extCatalog)
        inst = self.backend.extInstalled or {}
        t = self.ext_table
        t.setRowCount(len(cat))
        for r, e in enumerate(cat):
            eid = str(e.get("id", ""))
            t.setItem(r, 0, QTableWidgetItem(str(e.get("name", eid))))
            t.setItem(r, 1, QTableWidgetItem(str(e.get("summary", ""))))
            version = (inst.get(eid) or {}).get("version") if isinstance(inst.get(eid), dict) else None
            t.setItem(r, 2, QTableWidgetItem(f"已装 {version}" if version else ""))
            if version:
                btn = QPushButton("卸载")
                btn.clicked.connect(lambda _=False, x=eid: self.backend.removeExtension(x))
            else:
                btn = QPushButton("安装")
                btn.clicked.connect(lambda _=False, x=eid: self.backend.installExtension(x, "", "13"))
            t.setCellWidget(r, 3, btn)
            t.setRowHeight(r, 36)

    def _fill_shared(self):
        rows = list(self.backend.sharedFolders)
        t = self.shared_table
        t.setRowCount(len(rows))
        for r, s in enumerate(rows):
            t.setItem(r, 0, QTableWidgetItem(str(s.get("source", ""))))
            t.setItem(r, 1, QTableWidgetItem("/sdcard/" + str(s.get("target", ""))))
            btn = QPushButton("移除")
            btn.clicked.connect(lambda _=False, x=str(s.get("target", "")): self.backend.removeShared(x))
            t.setCellWidget(r, 2, btn)
            t.setRowHeight(r, 32)

    def _fill_scripts(self):
        rows = list(self.backend.scripts)
        t = self.scripts_table
        t.setRowCount(len(rows))
        for r, s in enumerate(rows):
            t.setItem(r, 0, QTableWidgetItem(str(s.get("name", ""))))
            t.setItem(r, 1, QTableWidgetItem(str(s.get("description", ""))))
            btn = QPushButton("运行")
            btn.clicked.connect(lambda _=False, x=str(s.get("id", "")): self.backend.runScript(x))
            t.setCellWidget(r, 2, btn)
            t.setRowHeight(r, 32)

    # ---- callbacks ----

    def _launch_selected_app(self):
        item = self.app_list.currentItem()
        if item:
            self.backend.launchApp(item.data(Qt.UserRole) or "")

    def _pick_apk(self):
        path, _ = QFileDialog.getOpenFileName(self, "选择 APK", str(Path.home()),
                                              "Android 应用 (*.apk *.apks *.xapk *.apkm)")
        if path:
            self.backend.installApk(path)

    def _pick_keymap(self):
        path, _ = QFileDialog.getOpenFileName(self, "选择 MuMu 键位文件", str(Path.home()),
                                              "键位文件 (*.json)")
        if path:
            self.backend.importKeymap(path)

    def _scheme_changed(self, scheme):
        if self._updating or not scheme:
            return
        self.backend.setScheme(scheme)

    def _apply_resolution(self):
        self.backend.restartWithResolution(self.w_spin.value(), self.h_spin.value())

    def _set_resolution(self, w, h):
        self.w_spin.setValue(w)
        self.h_spin.setValue(h)
        self.backend.restartWithResolution(w, h)

    def _add_shared(self):
        src = self.shared_src.text().strip()
        dst = self.shared_dst.text().strip()
        if src:
            self.backend.addShared(src, dst)
        self.shared_src.setText("")
        self.shared_dst.setText("")

    def open_editor(self):
        app = "com.netease.tom"
        for a in self.backend.apps:
            if "tom" in a.get("package", ""):
                app = a["package"]
                break
        scheme = self.scheme_combo.currentText() or "default"
        dlg = KeymapEditor(self.backend, app=app, scheme=scheme, parent=self)
        dlg.exec()


def main():
    app = QApplication(sys.argv)
    style = QStyleFactory.create("Breeze")
    if style is not None:
        app.setStyle(style)
    app.setApplicationName("miyu-wl-ui")
    app.setOrganizationDomain("miyu.wl")
    QIcon.setThemeName("breeze")
    QIcon.setFallbackThemeName("breeze")

    backend = Backend()
    window = MainWindow(backend)
    window.show()
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
