"""Backend for the Miyu WL dashboard: Waydroid + miyu-wl control via sockets."""
import json
import os
import shutil
import socket
import subprocess
import sys
import time

from PySide6.QtCore import QObject, Property, Signal, Slot, QTimer

from pathlib import Path


def _run_dir():
    return os.environ.get("XDG_RUNTIME_DIR", "/tmp")


def _config_dir():
    base = os.environ.get("XDG_CONFIG_HOME")
    if base:
        return Path(base) / "miyu-wl"
    return Path.home() / ".config" / "miyu-wl"


class Backend(QObject):
    changed = Signal()
    logChanged = Signal()

    def __init__(self, compositor_path=None, keymap_dir=None):
        super().__init__()
        self._compositor = Path(compositor_path or os.environ.get(
            "MIYU_WL", "/usr/bin/miyu-wl"))
        self._keymap_dir = Path(keymap_dir or os.environ.get(
            "MIYU_WL_KEYMAPS", _config_dir() / "keymaps"))
        self._log = Path(os.environ.get("MIYU_WL_LOG", "/tmp/miyu-wl.log"))
        self._socket = Path(_run_dir()) / "wayland-0"
        self._ctl = Path(_run_dir()) / "miyu-wl.ctl"
        self._width, self._height = 1280, 720
        self._scheme = ""
        self._apps = []
        self._bindings = []
        self._schemes = []
        self._hud = False
        self._tiling = True
        self._props = []
        self._ext_catalog = []
        self._ext_installed = {}
        self._shared = []
        self._scripts = []
        self._ctl_bin = os.environ.get("MIYU_WL_CTL", "/usr/local/bin/miyu-wl-ctl")
        self._proc = None
        self._waydroid_proc = None
        self._log_text = ""
        self._timer = QTimer(self)
        self._timer.setInterval(2000)
        self._timer.timeout.connect(self.refreshStatus)
        self._timer.start()

    # ---- helpers ----

    def _env(self, display=None):
        env = dict(os.environ)
        env["XDG_RUNTIME_DIR"] = _run_dir()
        env["WAYLAND_DISPLAY"] = display or self._socket.name
        env.pop("DISPLAY", None)
        return env

    def _ctl_send(self, line):
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
                s.settimeout(1.0)
                s.connect(str(self._ctl))
                s.sendall((line + "\n").encode())
            return True
        except OSError:
            return False

    def _waydroid(self, *args, timeout=20):
        try:
            r = subprocess.run(["waydroid", *args], env=self._env(),
                               capture_output=True, text=True, timeout=timeout)
            return r.returncode, (r.stdout or "") + (r.stderr or "")
        except Exception as exc:  # noqa: BLE001
            return 1, str(exc)

    # ---- properties ----

    def _live(self):
        """True when a miyu-wl instance is serving our socket: either the one
        this console started, or one started by miyu-wl-waydroid/miyu-wl-app."""
        if self._proc is not None and self._proc.poll() is None:
            return True
        if self._socket.exists() and self._ctl.exists():
            try:
                with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
                    s.settimeout(0.4)
                    s.connect(str(self._ctl))
                return True
            except OSError:
                return False
        return False

    @Property(bool, notify=changed)
    def running(self):
        return self._live()

    @Property(str, notify=changed)
    def compositorStatus(self):
        return "运行中" if self.running else "未运行"

    @Property(str, notify=changed)
    def waydroidStatus(self):
        rc, out = self._waydroid("status", timeout=4)
        if rc != 0:
            return "不可用"
        for line in out.splitlines():
            if line.startswith("Container:"):
                return line.split(":", 1)[1].strip()
        return "未知"

    @Property("QVariantList", notify=changed)
    def apps(self):
        return self._apps

    @Property("QVariantList", notify=changed)
    def bindings(self):
        return self._bindings

    @Property("QVariantList", notify=changed)
    def schemes(self):
        return self._schemes

    @Property(str, notify=changed)
    def keymapDir(self):
        return str(self._keymap_dir)

    @Property(bool, notify=changed)
    def hudVisible(self):
        return self._hud

    @Property(str, notify=changed)
    def logPath(self):
        return str(self._log)

    @Property(str, notify=logChanged)
    def logText(self):
        return self._log_text

    # ---- actions ----

    @Slot()
    def refreshAll(self):
        self.refreshApps()
        self.refreshSchemes()
        self.refreshBindings()
        self.refreshStatus()

    @Slot(int)
    def switchPage(self, page):
        if page == 2:
            self.refreshProps()
        elif page == 3:
            self.refreshExtensions()
        elif page == 4:
            self.refreshShared()
        elif page == 5:
            self.refreshScripts()
        elif page == 6:
            self.readLog()

    @Slot()
    def refreshStatus(self):
        if self._proc is not None and self._proc.poll() is not None:
            self._proc = None
        if self._scheme == "" and self._schemes:
            # deterministic default character scheme (prefer 牛杰 when present)
            self._scheme = "牛杰" if "牛杰" in self._schemes else self._schemes[0]
            self._ctl_send("scheme " + self._scheme)
        self.changed.emit()

    @Slot()
    def startCompositor(self):
        if self._live():
            return
        self._socket.unlink(missing_ok=True)
        args = [str(self._compositor), "--width", str(self._width),
                "--height", str(self._height), "--keymap-dir",
                str(self._keymap_dir), "--socket", self._socket.name,
                "--control-socket", str(self._ctl), "--log-level", "info"]
        if self._scheme:
            args += ["--scheme", self._scheme]
        if self._tiling:
            args += ["--tiling"]
        host_display = os.environ.get("WAYLAND_DISPLAY", "wayland-1")
        env = self._env(display=host_display)
        self._log.parent.mkdir(parents=True, exist_ok=True)
        logf = open(self._log, "ab")
        self._proc = subprocess.Popen(args, env=env, stdout=logf,
                                      stderr=subprocess.STDOUT,
                                      start_new_session=True)
        time.sleep(0.6)
        self.changed.emit()

    @Slot()
    def stopCompositor(self):
        self._ctl_send("quit")
        if self._proc is not None:
            try:
                self._proc.terminate()
            except OSError:
                pass
            self._proc = None
        self.changed.emit()

    @Slot(int, int)
    def restartWithResolution(self, w, h):
        self._width, self._height = int(w), int(h)
        if self._live():
            self.stopCompositor()
            time.sleep(0.3)
            self.startCompositor()

    @Slot()
    def startWaydroid(self):
        self._waydroid("session", "stop", timeout=5)
        # session start stays in the foreground while the session lives;
        # detach it so the console does not block.
        try:
            subprocess.Popen(["waydroid", "session", "start"],
                             env=self._env(), stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL,
                             start_new_session=True)
        except OSError:
            pass
        self.refreshStatus()

    @Slot()
    def stopWaydroid(self):
        self._waydroid("session", "stop", timeout=10)

    @Slot()
    def showFullUI(self):
        if self.running:
            subprocess.Popen(["waydroid", "show-full-ui"], env=self._env())

    @Slot()
    def refreshApps(self):
        rc, out = self._waydroid("app", "list", timeout=15)
        apps = []
        name = None
        for line in out.splitlines():
            if line.startswith("Name:"):
                name = line[5:].strip()
            elif line.startswith("packageName:") and name:
                apps.append({"name": name, "package": line[12:].strip()})
                name = None
        self._apps = apps
        self.changed.emit()

    @Slot(str)
    def launchApp(self, package):
        if not package:
            return
        if self.running:
            self._waydroid("app", "launch", package, timeout=30)

    @Slot(str, str, result="QVariantList")
    def editableBindings(self, app, scheme):
        data = self._read_profile(app, scheme)
        out = []
        for b in data.get("bindings", []):
            out.append({
                "key": b.get("key", ""),
                "type": b.get("type", "tap"),
                "x": float(b.get("x", 0.5)),
                "y": float(b.get("y", 0.5)),
                "x2": float(b.get("x2", b.get("x", 0.5))),
                "y2": float(b.get("y2", b.get("y", 0.5))),
                "ms": int(b.get("ms", 140)),
                "hold": int(b.get("hold", 0)),
            })
        return out

    def _profile_path(self, app, scheme):
        safe_app = app or "default"
        safe_scheme = scheme or "default"
        return self._keymap_dir / safe_app / (safe_scheme + ".json")

    def _read_profile(self, app, scheme):
        p = self._profile_path(app, scheme)
        if p.exists():
            try:
                return json.loads(p.read_text(encoding="utf-8"))
            except Exception:  # noqa: BLE001
                return {}
        # fall back to a matching schema-less or MuMu profile to seed the editor
        if self._keymap_dir.is_dir():
            candidates = []
            for f in self._keymap_dir.glob("*.json"):
                if f.stem.endswith("-" + (scheme or "")) or f.stem == (app or ""):
                    candidates.append(f)
            for f in candidates:
                try:
                    raw = json.loads(f.read_text(encoding="utf-8"))
                except Exception:  # noqa: BLE001
                    continue
                if "keymaps" in raw:
                    out = {"app": app, "scheme": scheme, "bindings": []}
                    for k in raw["keymaps"]:
                        pos = k.get("rel_work_position") or {}
                        key = (k.get("key") or {}).get("text", "")
                        t = k.get("type", "")
                        if t == "Click":
                            out["bindings"].append({"key": key, "type": "tap",
                                "x": pos.get("rel_x", 0.5), "y": pos.get("rel_y", 0.5)})
                        elif t == "BunchClick":
                            out["bindings"].append({"key": key, "type": "bunch",
                                "x": pos.get("rel_x", 0.5), "y": pos.get("rel_y", 0.5)})
                        elif t == "Observe":
                            out["bindings"].append({"key": key, "type": "look",
                                "x": pos.get("rel_x", 0.5), "y": pos.get("rel_y", 0.5)})
                        elif t == "Macro":
                            out["bindings"].append({"key": key, "type": "macro",
                                "x": pos.get("rel_x", 0.5), "y": pos.get("rel_y", 0.5)})
                    return out
        return {"app": app, "scheme": scheme, "bindings": []}

    @Slot(str, str, str)
    def saveBindings(self, app, scheme, bindingsJson):
        try:
            bindings = json.loads(bindingsJson)
        except Exception:  # noqa: BLE001
            return
        p = self._profile_path(app, scheme)
        p.parent.mkdir(parents=True, exist_ok=True)
        profile = {"app": app or "default", "scheme": scheme or "default",
                   "bindings": []}
        for b in bindings:
            item = {"type": b.get("type", "tap"),
                    "key": b.get("key", "KEY_A"),
                    "x": round(float(b.get("x", 0.5)), 4),
                    "y": round(float(b.get("y", 0.5)), 4)}
            t = item["type"]
            if t == "swipe":
                item["from"] = [item["x"], item["y"]]
                item["to"] = [round(float(b.get("x2", 0.5)), 4),
                              round(float(b.get("y2", 0.5)), 4)]
                item["ms"] = max(20, int(b.get("ms", 140)))
                item.pop("x"); item.pop("y")
            elif t == "tap" or t == "bunch":
                item["hold"] = int(b.get("hold", 0))
            elif t == "look":
                item["sensitivity"] = 1.0
            elif t == "macro":
                pass
            profile["bindings"].append(item)
        p.write_text(json.dumps(profile, ensure_ascii=False, indent=2), encoding="utf-8")
        self._ctl_send("reload")
        self.refreshBindings()

    @Slot(str, result=str)
    def captureBackground(self, app):
        """Grab the current compositor output into a PNG for the keymap editor."""
        target = Path(_run_dir()) / "miyu-wl-bg.png"
        try:
            subprocess.run(["grim", str(target)], env=self._env(), timeout=10)
        except Exception:  # noqa: BLE001
            return ""
        return target.as_uri() + "?t=" + str(int(time.time() * 1000))

    @Slot(str)
    def importKeymap(self, path):
        self._ctl_send("import " + path)
        self.refreshSchemes()
        self.refreshBindings()

    @Slot(str)
    def installApk(self, path):
        if path:
            self._waydroid("app", "install", path, timeout=180)

    # ---- privileged helper (miyu-wl-ctl via pkexec) ----

    def _helper(self, *args, timeout=120):
        exe = shutil.which("miyu-wl-ctl") or self._ctl_bin
        env = dict(os.environ)
        proxy = os.environ.get("https_proxy") or os.environ.get("HTTPS_PROXY")
        # pkexec drops the environment, so the proxy travels as an option
        argv = [exe]
        if proxy:
            argv += ["--proxy", proxy]
        argv += list(args)
        if os.geteuid() != 0:
            argv = ["pkexec", *argv]
        env["WAYLAND_DISPLAY"] = os.environ.get("WAYLAND_DISPLAY", "")
        try:
            r = subprocess.run(argv, capture_output=True, text=True,
                               timeout=timeout, env=env)
            return r.returncode, r.stdout, r.stderr
        except Exception as exc:  # noqa: BLE001
            return 1, "", str(exc)

    def _helper_json(self, *args, timeout=120):
        rc, out, err = self._helper(*args, timeout=timeout)
        if rc != 0:
            raise RuntimeError((err or out).strip() or f"helper failed ({rc})")
        try:
            return json.loads(out)
        except Exception:  # noqa: BLE001
            return None

    @Property("QVariantList", notify=changed)
    def props(self):
        return self._props

    @Slot()
    def refreshProps(self):
        try:
            data = self._helper_json("props", "list", timeout=60) or {}
            flat = []
            for cat, label in (("persist", "Persist（运行中可改，重启会话生效）"),
                               ("privileged", "Privileged（写入 waydroid.cfg）"),
                               ("cfg", "Waydroid 配置")):
                for p in data.get(cat, []):
                    item = dict(p)
                    item["category"] = label
                    flat.append(item)
            self._props = flat
        except Exception:  # noqa: BLE001
            self._props = []
        self.changed.emit()

    @Slot(str, str)
    def setProp(self, nick, value):
        self._helper("props", "set", nick, value)
        self.refreshProps()

    @Slot()
    def resetProps(self):
        self._helper("props", "reset")
        self.refreshProps()

    @Property("QVariantList", notify=changed)
    def extCatalog(self):
        return self._ext_catalog

    @Property("QVariantMap", notify=changed)
    def extInstalled(self):
        return self._ext_installed

    @Slot()
    def refreshExtensions(self, force=False):
        try:
            cat = self._helper_json("ext", "refresh" if force else "list", timeout=120)
            self._ext_catalog = (cat or {}).get("extensions", [])
            inst = self._helper_json("ext", "installed", timeout=30)
            self._ext_installed = inst or {}
        except Exception:  # noqa: BLE001
            pass
        self.changed.emit()

    @Slot(str, str, str)
    def installExtension(self, eid, variant, android):
        args = ["ext", "install", eid]
        if variant:
            args += ["--variant", variant]
        if android:
            args += ["--android", android]
        self._helper(*args, timeout=3600)
        self.refreshExtensions()

    @Slot(str)
    def removeExtension(self, eid):
        self._helper("ext", "remove", eid)
        self.refreshExtensions()

    @Slot(str)
    def waydroidAction(self, action):
        rc, out, err = self._helper("waydroid", action, timeout=900)
        self.refreshStatus()

    @Property("QVariantList", notify=changed)
    def sharedFolders(self):
        return self._shared

    @Slot()
    def refreshShared(self):
        try:
            self._shared = self._helper_json("shared", "list", timeout=30) or []
        except Exception:  # noqa: BLE001
            self._shared = []
        self.changed.emit()

    @Slot(str, str)
    def addShared(self, source, target):
        self._helper("shared", "add", source, target or "")
        self.refreshShared()

    @Slot(str)
    def removeShared(self, target):
        self._helper("shared", "remove", target)
        self.refreshShared()

    @Property("QVariantList", notify=changed)
    def scripts(self):
        return self._scripts

    @Slot()
    def refreshScripts(self):
        try:
            self._scripts = self._helper_json("scripts", "list", timeout=30) or []
        except Exception:  # noqa: BLE001
            self._scripts = []
        self.changed.emit()

    @Slot(str)
    def runScript(self, sid):
        self._helper("scripts", "run", sid, timeout=600)

    @Slot()
    def refreshSchemes(self):
        schemes = set()
        try:
            r = subprocess.run([str(self._compositor), "--list-schemes",
                                "--keymap-dir", str(self._keymap_dir)],
                               capture_output=True, text=True, timeout=5)
            for line in r.stdout.splitlines():
                parts = line.split("\t")
                if len(parts) >= 2 and parts[0] in ("com.netease.tom", "default") or len(parts) >= 2:
                    schemes.add(parts[1])
        except Exception:
            pass
        if schemes:
            self._schemes = sorted(schemes)
            self.changed.emit()
            return
        if self._keymap_dir.is_dir():
            for p in self._keymap_dir.glob("*.json"):
                stem = p.stem
                if "-" in stem:
                    schemes.add(stem.split("-", 1)[1])
            for sub in self._keymap_dir.iterdir():
                if sub.is_dir():
                    for p in sub.glob("*.json"):
                        if sub.name not in ("default",):
                            schemes.add(p.stem)
        self._schemes = sorted(s for s in schemes if s) or ["default"]
        self.changed.emit()

    @Slot(str)
    def setScheme(self, scheme):
        self._scheme = scheme
        self._ctl_send("scheme " + scheme)
        self.refreshBindings()

    @Slot()
    def reloadKeymaps(self):
        self._ctl_send("reload")
        self.refreshBindings()

    @Property(bool, notify=changed)
    def tilingEnabled(self):
        return self._tiling

    @Slot()
    def toggleTiling(self):
        self._tiling = not self._tiling
        self._ctl_send("tiling on" if self._tiling else "tiling off")
        self.changed.emit()

    @Slot()
    def toggleHud(self):
        self._hud = not self._hud
        self._ctl_send("hud on" if self._hud else "hud off")
        self.changed.emit()

    @Slot()
    def refreshBindings(self):
        # Read the profile for the selected scheme straight from files for the list,
        # but ask the compositor if possible (it knows the merged result).
        bindings = []
        if self._keymap_dir.is_dir():
            want = self._scheme
            files = sorted(self._keymap_dir.glob("*.json"))
            for sub in self._keymap_dir.iterdir():
                if sub.is_dir():
                    files += sorted(sub.glob("*.json"))
            for p in files:
                stem = p.stem
                sch = stem.split("-", 1)[1] if "-" in stem else "default"
                if want and sch != want and sch != "default":
                    continue
                try:
                    import json
                    data = json.load(open(p, encoding="utf-8"))
                except Exception:
                    continue
                if "keymaps" in data:
                    stats = {"Click": "tap", "BunchClick": "bunch",
                             "Observe": "look", "Macro": "macro"}
                    for k in data["keymaps"]:
                        pos = k.get("rel_work_position") or {}
                        key = (k.get("key") or {}).get("text", "")
                        bindings.append({
                            "key": key, "type": stats.get(k.get("type"), k.get("type", "")),
                            "x": float(pos.get("rel_x", 0.5)),
                            "y": float(pos.get("rel_y", 0.5)),
                        })
                elif "bindings" in data:
                    for b in data["bindings"]:
                        bindings.append({
                            "key": b.get("key", ""), "type": b.get("type", ""),
                            "x": float(b.get("x", 0.5)), "y": float(b.get("y", 0.5)),
                        })
        self._bindings = bindings
        self.changed.emit()

    @Slot()
    def readLog(self):
        try:
            if self._log.exists():
                text = self._log.read_text(errors="replace")[-200000:]
            else:
                text = "(日志不存在)"
        except OSError as exc:
            text = str(exc)
        self._log_text = text
        self.logChanged.emit()

    @Slot()
    def openLog(self):
        subprocess.Popen(["xdg-open", str(self._log)])

    @Slot()
    def screenshot(self):
        out = Path(os.environ.get("XDG_PICTURES_DIR", str(Path.home() / "Pictures")))
        out.mkdir(parents=True, exist_ok=True)
        target = out / time.strftime("miyu-wl-%Y%m%d-%H%M%S.png")
        try:
            subprocess.run(["grim", str(target)], env=self._env(), timeout=10)
        except Exception:
            pass


def main():
    from PySide6.QtGui import QGuiApplication
    from PySide6.QtQml import QQmlApplicationEngine
    from PySide6.QtCore import QUrl

    app = QGuiApplication(sys.argv)
    engine = QQmlApplicationEngine()
    backend = Backend()
    engine.rootContext().setContextProperty("backend", backend)
    qml = Path(__file__).with_name("Main.qml")
    engine.load(QUrl.fromLocalFile(str(qml)))
    if not engine.rootObjects():
        return 1
    return app.exec()


if __name__ == "__main__":
    sys.exit(main())
