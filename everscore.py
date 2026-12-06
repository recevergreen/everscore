#!/usr/bin/env python3
"""
Virtual Scoreboard Client
--------------------------
Displays a virtual Daktronics-style basketball scoreboard in QML.
The operating mode is controlled entirely by the switches in the UI.
"""

from __future__ import annotations

import argparse
import json
import multiprocessing
import os
import os.path
import time
import platform
import signal
import socket
import subprocess
import sys
import threading
import uuid
from typing import Any

from fractions import Fraction

import serial.tools.list_ports
from consoles.sports import Basketball
from PySide6.QtCore import (
    Property,
    QMetaObject,
    QObject,
    QSettings,
    QSize,
    QTimer,
    QUrl,
    Signal,
    Slot,
)
from PySide6.QtGui import QCloseEvent, QGuiApplication, QImage, QScreen
from PySide6.QtQml import QQmlApplicationEngine, QQmlComponent
from PySide6.QtQuick import QQuickImageProvider, QQuickItem
from PySide6.QtQuickControls2 import QQuickStyle

try:
    from cyndilib.sender import Sender as NdiSender
    from cyndilib.video_frame import VideoSendFrame
    from cyndilib.wrapper.ndi_structs import FourCC
    NDI_AVAILABLE = True
except ImportError as e:
    NDI_AVAILABLE = False
    print(f"⚠️  NDI disabled: cyndilib not available ({e})", flush=True)


# Event to signal shutdown to background threads
_shutdown_event = threading.Event()
_main_window: QObject | None = None

# Global session variables for network resilience & security
_sender_session_id = str(uuid.uuid4())[:8]
_sender_seq = 0
_sender_seq_lock = threading.Lock()
_last_received_packets = {}  # maps ip_addr -> (session_id, last_seq, last_timestamp)


def prepare_packet(state: dict) -> bytes:
    """Prepares the packet by adding session_id, seq, and timestamp."""
    global _sender_seq
    packet = state.copy()
    
    with _sender_seq_lock:
        seq = _sender_seq
        _sender_seq += 1
        
    packet["session_id"] = _sender_session_id
    packet["seq"] = seq
    packet["timestamp"] = time.time()
    
    return json.dumps(packet).encode('utf-8')


# Multicast group sent to and listened on alongside the subnet broadcast, so
# everscores on different subnets of the campus network find each other
# without typing an address (broadcast stops at the router; this campus
# routes multicast). Organization-local scope.
MULTICAST_GROUP = "239.255.54.54"


def setup_multicast(sock: socket.socket) -> None:
    """Join the everscore group and send multicast out the main interface."""
    iface = socket.inet_aton(get_local_ip())
    try:
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_TTL, 16)
        sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, iface)
        sock.setsockopt(
            socket.IPPROTO_IP,
            socket.IP_ADD_MEMBERSHIP,
            socket.inet_aton(MULTICAST_GROUP) + iface,
        )
        print(f"📡 Joined multicast group {MULTICAST_GROUP}", flush=True)
    except OSError as e:
        print(f"⚠️  Multicast unavailable ({e}); same-subnet broadcast only", flush=True)


# Direct delivery. A listening everscore sends SUBSCRIBE_MESSAGE to the sender
# it follows every couple of seconds; the sender then also sends each update
# straight to it. Wi-Fi holds broadcast/multicast frames until the next beacon
# (~102 ms) and never resends them, which made the clock tick unevenly; unicast
# goes out immediately and is retried. It's a JSON list, which receivers
# expecting a game-state object ignore.
SUBSCRIBE_MESSAGE = json.dumps(["everscore-subscribe", 1]).encode()
SUBSCRIBE_EVERY_MS = 2000
SUBSCRIBER_TIMEOUT = 6.0  # seconds: three missed requests
MAX_SUBSCRIBERS = 32
_subscribers: dict[str, float] = {}  # receiver IP -> last request
_subscribers_lock = threading.Lock()
_last_sender_ip: str | None = None  # receiver side: who to ask


def is_subscribe(payload: bytes) -> bool:
    if not payload.lstrip().startswith(b"["):
        return False
    try:
        msg = json.loads(payload)
    except ValueError:
        return False
    return isinstance(msg, list) and bool(msg) and msg[0] == "everscore-subscribe"


def note_subscriber(ip: str) -> None:
    with _subscribers_lock:
        if ip not in _subscribers:
            if len(_subscribers) >= MAX_SUBSCRIBERS:
                return
            print(f"📡 Receiver {ip} asked for direct updates", flush=True)
        _subscribers[ip] = time.time()


def current_subscribers() -> list[str]:
    now = time.time()
    with _subscribers_lock:
        for ip in [ip for ip, t in _subscribers.items() if now - t > SUBSCRIBER_TIMEOUT]:
            del _subscribers[ip]
            print(f"📡 Receiver {ip} stopped asking for direct updates", flush=True)
        return list(_subscribers)


def send_everywhere(sock: socket.socket, payload: bytes, dest_addr) -> None:
    """Broadcast (or unicast) as before, plus a copy to the multicast group
    and one straight to each receiver that subscribed.

    Receivers that get several copies drop the extras by their session/seq.
    """
    sock.sendto(payload, dest_addr)
    try:
        sock.sendto(payload, (MULTICAST_GROUP, dest_addr[1]))
    except OSError:
        pass
    for ip in current_subscribers():
        try:
            sock.sendto(payload, (ip, dest_addr[1]))
        except OSError:
            pass


def no_op(*args, **kwargs):
    """A no-operation function to silence callbacks during shutdown."""
    pass


class ProjectionImageProvider(QQuickImageProvider):
    """Provides the captured viewport image to the projection window."""

    def __init__(self):
        super().__init__(QQuickImageProvider.Image)
        self.image: QImage | None = None

    def requestImage(self, id: str, size: QSize, requestedSize: QSize) -> QImage:
        if self.image:
            return self.image
        # Return a default blank image if none is available yet
        return QImage(32, 32, QImage.Format.Format_RGB32)


# --------------------------------------------------------------------- #
#  UI Mode Interrogation
# --------------------------------------------------------------------- #
def is_auto_mode() -> bool:
    """
    Interrogate the QML scene and return True when the “Automatic” switch
    is unchecked. If the switch or window is not yet available, falls back to True.
    """
    try:
        if not _main_window:
            return True
        sw: QObject | None = _main_window.findChild(QObject, "manualSwitch")
        if sw is None:
            print(
                "⚠️  is_auto_mode: Could not find 'manualSwitch' in QML. Defaulting to True (automatic mode)."
            )
            return True
        return not bool(sw.property("checked"))
    except Exception as e:
        print(f"❌ Error in is_auto_mode: {e}")
    return True  # Safest default


def is_send_mode() -> bool:
    """
    Interrogate the QML scene and return True when the “Send” switch
    is checked. If the switch or window is not yet available, falls back to False.
    """
    try:
        if not _main_window:
            return False
        sw: QObject | None = _main_window.findChild(QObject, "modeSwitch")
        if sw is None:
            print(
                "⚠️  is_send_mode: Could not find 'modeSwitch' in QML. Defaulting to False (receive mode)."
            )
            return False
        return bool(sw.property("checked"))
    except Exception as e:
        print(f"❌ Error in is_send_mode: {e}")
    return False


def _current_mode_flags() -> tuple[bool, bool]:
    """Return a tuple of (is_auto, is_send) for convenience."""
    return is_auto_mode(), is_send_mode()


def should_apply_serial_input() -> bool:
    """Serial input drives the UI only when in automatic+send mode."""
    is_auto, is_send = _current_mode_flags()
    return is_auto and is_send


def should_apply_udp_input() -> bool:
    """UDP input drives the UI only when in automatic+listen mode."""
    is_auto, is_send = _current_mode_flags()
    return is_auto and not is_send


def should_apply_manual_input() -> bool:
    """Manual input drives the UI (and outbound UDP) only when in manual+send mode."""
    is_auto, is_send = _current_mode_flags()
    return (not is_auto) and is_send


# --------------------------------------------------------------------- #
#  Helper: Get local IP address
# --------------------------------------------------------------------- #
def get_local_ip() -> str:
    """Get the local IP address of the machine."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))
        IP = s.getsockname()[0]
    except Exception:
        IP = "127.0.0.1"
    finally:
        s.close()
    return IP


def find_serial_port() -> str | None:
    """
    Scan serial ports and return the first Prolific PL2303 device, if any.
    This function is OS-aware.
    """
    system = platform.system()
    for port in serial.tools.list_ports.comports():
        if system == "Windows":
            if "prolific" in (port.description or "").lower():
                return port.device
        else:  # macOS or Linux
            if (
                "pl2303" in (port.description or "").lower()
                or "prolific" in (port.manufacturer or "").lower()
            ):
                return port.device
    return None


# --------------------------------------------------------------------------- #
# Qt signal bridges and controllers
# --------------------------------------------------------------------------- #
class ScoreUpdater(QObject):
    """Updates the main scoreboard GUI."""

    updateScore = Signal(dict)


class SerialDataManager(QObject):
    """Handles data coming from the serial thread."""

    data_received = Signal(dict)


class UdpDataManager(QObject):
    """Handles data coming from the UDP thread."""

    packet_received = Signal(str, str)  # payload, ip_address


class ProjectionController(QObject):
    """Controller for the external projection window."""

    projectionChanged = Signal()
    closeRequested = Signal()

    def __init__(
        self,
        engine: QQmlApplicationEngine,
        parent: QObject | None = None,
    ):
        super().__init__(parent)
        self._engine = engine
        self._projection_window: QObject | None = None
        self._is_projecting = False

    @Property(bool, notify=projectionChanged)
    def is_projecting(self) -> bool:
        return self._is_projecting

    def _find_external_screen(self) -> QScreen | None:
        """Find the first available screen that is not the primary screen."""
        screens = QGuiApplication.screens()
        primary_screen = QGuiApplication.primaryScreen()
        for screen in screens:
            if screen != primary_screen:
                return screen
        if len(screens) > 1:
            return screens[-1]
        return None

    @Slot()
    def _on_projection_window_destroyed(self):
        self._projection_window = None
        if self._is_projecting:
            self._is_projecting = False
            self.projectionChanged.emit()

    @Slot()
    def onProjectionWindowClosed(self):
        """Called by the projection window when the user closes it via the OS."""
        self._projection_window = None
        if self._is_projecting:
            self._is_projecting = False
            self.projectionChanged.emit()

    @Slot(bool)
    def toggleProjection(self, checked: bool):
        """Show or hide the projection window."""
        if checked:
            if self._projection_window:
                return

            if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS"):
                qml_file = os.path.join(sys._MEIPASS, "projection.qml")
            else:
                qml_file = "projection.qml"

            component = QQmlComponent(self._engine, QUrl.fromLocalFile(qml_file))
            if component.isError():
                for error in component.errors():
                    print(f"❌ QML Component Error: {error.toString()}")
                return

            self._projection_window = component.createWithInitialProperties(
                {"controller_prop": self}
            )

            if not self._projection_window:
                print("❌ Failed to create projection window from component.")
                return

            self._projection_window.destroyed.connect(
                self._on_projection_window_destroyed
            )

            external_screen = self._find_external_screen()
            if external_screen:
                geometry = external_screen.geometry()
                self._projection_window.setX(geometry.x())
                self._projection_window.setY(geometry.y())
                self._projection_window.showFullScreen()
            else:
                self._projection_window.show()

            self._is_projecting = True
            self.projectionChanged.emit()

        else:
            if not self._is_projecting:
                return

            self._is_projecting = False
            self.projectionChanged.emit()

            if self._projection_window:
                self.closeRequested.emit()
                self._projection_window = None


class NdiController(QObject):
    """Streams the scoreboard viewport as an NDI video source.

    Frames are grabbed from the 'viewportToStream' QML item on the GUI
    thread (grabToImage renders asynchronously via the scene graph), then
    handed to a worker thread that feeds the NDI sender, so SpeedHQ
    compression never blocks the UI.
    """

    ndiChanged = Signal()

    NDI_SOURCE_NAME = "Everscore"
    FRAME_WIDTH = 1920
    FRAME_HEIGHT = 1080
    FRAME_RATE = 30

    def __init__(self, parent: QObject | None = None):
        super().__init__(parent)
        self._is_streaming = False
        self._sender = None
        self._viewport: QQuickItem | None = None
        self._grab_result = None
        self._frame_ready = threading.Condition()
        self._pending_frame: bytearray | None = None
        self._worker: threading.Thread | None = None
        self._worker_stop = False
        self._send_error_logged = False

        self._capture_timer = QTimer(self)
        self._capture_timer.setInterval(1000 // self.FRAME_RATE)
        self._capture_timer.timeout.connect(self._capture_frame)

    @Property(bool, constant=True)
    def is_available(self) -> bool:
        return NDI_AVAILABLE

    @Property(bool, notify=ndiChanged)
    def is_streaming(self) -> bool:
        return self._is_streaming

    @Slot(bool)
    def toggleNdi(self, checked: bool):
        if checked:
            self._start()
        else:
            self._stop()

    def _start(self):
        if self._is_streaming:
            return

        if not NDI_AVAILABLE:
            print("⚠️  NDI streaming unavailable: cyndilib is not installed.")
            self.ndiChanged.emit()
            return

        viewport = None
        if _main_window:
            viewport = _main_window.findChild(QQuickItem, "viewportToStream")
        if viewport is None:
            print("❌ NDI: could not find 'viewportToStream' in QML.")
            self.ndiChanged.emit()
            return

        try:
            sender = NdiSender(self.NDI_SOURCE_NAME)
            frame = VideoSendFrame()
            frame.set_resolution(self.FRAME_WIDTH, self.FRAME_HEIGHT)
            frame.set_frame_rate(Fraction(self.FRAME_RATE, 1))
            frame.set_fourcc(FourCC.BGRX)
            sender.set_video_frame(frame)
            sender.open()
        except Exception as e:
            print(f"❌ NDI: failed to start sender: {e}")
            self.ndiChanged.emit()
            return

        self._sender = sender
        self._viewport = viewport
        self._pending_frame = None
        self._worker_stop = False
        self._send_error_logged = False
        self._worker = threading.Thread(target=self._send_loop, daemon=True)
        self._worker.start()
        self._capture_timer.start()

        self._is_streaming = True
        self.ndiChanged.emit()
        print(f"📺 NDI: streaming viewport as '{self.NDI_SOURCE_NAME}'")

    def _stop(self):
        if not self._is_streaming:
            return

        self._capture_timer.stop()
        self._is_streaming = False

        with self._frame_ready:
            self._worker_stop = True
            self._frame_ready.notify_all()
        if self._worker:
            self._worker.join(timeout=2.0)
            self._worker = None

        self._grab_result = None
        self._viewport = None
        if self._sender:
            try:
                self._sender.close()
            except Exception as e:
                print(f"⚠️  NDI: error closing sender: {e}")
            self._sender = None

        self.ndiChanged.emit()
        print("📺 NDI: streaming stopped")

    def _capture_frame(self):
        # Skip this tick if the previous grab hasn't completed yet.
        if self._grab_result is not None or self._viewport is None:
            return
        result = self._viewport.grabToImage(
            QSize(self.FRAME_WIDTH, self.FRAME_HEIGHT)
        )
        if result is None:
            return
        self._grab_result = result
        result.ready.connect(self._on_grab_ready)

    def _on_grab_ready(self):
        result = self._grab_result
        self._grab_result = None
        if result is None or not self._is_streaming:
            return

        image: QImage = result.image()
        if image.isNull():
            return

        # ARGB32 variants are B,G,R,A in memory on little-endian, matching
        # the BGRX FourCC. Alpha is ignored, so premultiplied is fine as-is.
        if image.format() not in (
            QImage.Format.Format_ARGB32,
            QImage.Format.Format_ARGB32_Premultiplied,
            QImage.Format.Format_RGB32,
        ):
            image = image.convertToFormat(QImage.Format.Format_ARGB32)
        if (
            image.width() != self.FRAME_WIDTH
            or image.height() != self.FRAME_HEIGHT
        ):
            image = image.scaled(self.FRAME_WIDTH, self.FRAME_HEIGHT)

        row_bytes = self.FRAME_WIDTH * 4
        buf = image.constBits()
        if image.bytesPerLine() == row_bytes:
            data = bytearray(buf[: row_bytes * self.FRAME_HEIGHT])
        else:
            stride = image.bytesPerLine()
            data = bytearray(
                b"".join(
                    buf[r * stride : r * stride + row_bytes]
                    for r in range(self.FRAME_HEIGHT)
                )
            )

        with self._frame_ready:
            self._pending_frame = data
            self._frame_ready.notify_all()

    def _send_loop(self):
        while True:
            with self._frame_ready:
                while self._pending_frame is None and not self._worker_stop:
                    self._frame_ready.wait()
                if self._worker_stop:
                    return
                frame = self._pending_frame
                self._pending_frame = None
            try:
                self._sender.write_video(frame)
            except Exception as e:
                if not self._send_error_logged:
                    self._send_error_logged = True
                    print(f"⚠️  NDI: failed to send frame: {e}")


class AppController(QObject):
    """Controller for handling UI events like quitting and manual updates."""

    def __init__(
        self,
        udp_sock: socket.socket,
        dest_addr: tuple[str, int],
        parent: QObject | None = None,
    ):
        super().__init__(parent)
        self._udp_sock = udp_sock
        self._dest_addr = dest_addr

        self.settings = QSettings("The Evergreen State College", "everscore")

        self._home_score_label = "Home Score"
        self._away_score_label = "Away Score"
        self._home_fouls_label = "Home Fouls"
        self._away_fouls_label = "Away Fouls"
        self._is_wrestling_mode = False
        self._update_labels_for_sport(self.background)

        self._is_connected = False
        self._last_packet_time = 0.0

        self._conn_timer = QTimer(self)
        self._conn_timer.setInterval(1000)  # Check every 1 second
        self._conn_timer.timeout.connect(self._check_connection_timeout)
        self._conn_timer.start()

    def _check_connection_timeout(self):
        if time.time() - self._last_packet_time > 3.0:
            if self._is_connected:
                self._is_connected = False
                self._isConnectedChanged.emit()

    def register_packet_received(self):
        self._last_packet_time = time.time()
        if not self._is_connected:
            self._is_connected = True
            self._isConnectedChanged.emit()

    # --- Settings Properties ---



    _isConnectedChanged = Signal()

    @Property(bool, notify=_isConnectedChanged)
    def isConnected(self):
        return self._is_connected

    _homeColorChanged = Signal()

    @Property(str, notify=_homeColorChanged)
    def homeColor(self):
        return self.settings.value("homeColor", "red")

    @homeColor.setter
    def homeColor(self, value):
        self.settings.setValue("homeColor", value)
        self._homeColorChanged.emit()

    _opponentColorChanged = Signal()

    @Property(str, notify=_opponentColorChanged)
    def opponentColor(self):
        return self.settings.value("opponentColor", "blue")

    @opponentColor.setter
    def opponentColor(self, value):
        self.settings.setValue("opponentColor", value)
        self._opponentColorChanged.emit()

    _opponentLogoChanged = Signal()

    @Property(str, notify=_opponentLogoChanged)
    def opponentLogo(self):
        return self.settings.value("opponentLogo", "")

    @opponentLogo.setter
    def opponentLogo(self, value):
        self.settings.setValue("opponentLogo", value)
        self._opponentLogoChanged.emit()

    _homeLogoChanged = Signal()

    @Property(str, notify=_homeLogoChanged)
    def homeLogo(self):
        return self.settings.value("homeLogo", "")

    @homeLogo.setter
    def homeLogo(self, value):
        self.settings.setValue("homeLogo", value)
        self._homeLogoChanged.emit()

    _homeNameChanged = Signal()

    @Property(str, notify=_homeNameChanged)
    def homeName(self):
        return self.settings.value("homeName", "HOME")

    @homeName.setter
    def homeName(self, value):
        self.settings.setValue("homeName", value)
        self._homeNameChanged.emit()

    _opponentNameChanged = Signal()

    @Property(str, notify=_opponentNameChanged)
    def opponentName(self):
        return self.settings.value("opponentName", "GUEST")

    @opponentName.setter
    def opponentName(self, value):
        self.settings.setValue("opponentName", value)
        self._opponentNameChanged.emit()

    _fontFamilyChanged = Signal()

    @Property(str, notify=_fontFamilyChanged)
    def fontFamily(self):
        return self.settings.value("fontFamily", "")

    @fontFamily.setter
    def fontFamily(self, value):
        self.settings.setValue("fontFamily", value)
        self._fontFamilyChanged.emit()

    weightClassChanged = Signal()

    @Property(str, notify=weightClassChanged)
    def weightClass(self):
        return self.settings.value("weightClass", "")

    @weightClass.setter
    def weightClass(self, value):
        self.settings.setValue("weightClass", value)
        self.weightClassChanged.emit()

    _shotClockChanged = Signal()

    @Property(bool, notify=_shotClockChanged)
    def shotClock(self):
        return self.settings.value("shotClock", True, type=bool)

    @shotClock.setter
    def shotClock(self, value):
        self.settings.setValue("shotClock", value)
        self._shotClockChanged.emit()

    _showFoulsChanged = Signal()

    @Property(bool, notify=_showFoulsChanged)
    def showFouls(self):
        return self.settings.value("showFouls", True, type=bool)

    @showFouls.setter
    def showFouls(self, value):
        self.settings.setValue("showFouls", value)
        self._showFoulsChanged.emit()

    _logoChanged = Signal()

    @Property(bool, notify=_logoChanged)
    def logo(self):
        return self.settings.value("logo", False, type=bool)

    @logo.setter
    def logo(self, value):
        self.settings.setValue("logo", value)
        self._logoChanged.emit()

    _localNamesChanged = Signal()

    @Property(bool, notify=_localNamesChanged)
    def localNames(self):
        return self.settings.value("localNames", True, type=bool)

    @localNames.setter
    def localNames(self, value):
        self.settings.setValue("localNames", value)
        self._localNamesChanged.emit()

    _backgroundChanged = Signal()

    @Property(int, notify=_backgroundChanged)
    def background(self):
        return self.settings.value("background", 1, type=int)

    @background.setter
    def background(self, value):
        self.settings.setValue("background", value)
        self._backgroundChanged.emit()
        self._update_labels_for_sport(value)

    _manualModeChanged = Signal()

    @Property(bool, notify=_manualModeChanged)
    def manualMode(self):
        return self.settings.value("manualMode", False, type=bool)

    @manualMode.setter
    def manualMode(self, value):
        self.settings.setValue("manualMode", value)
        self._manualModeChanged.emit()

    _sendModeChanged = Signal()

    @Property(bool, notify=_sendModeChanged)
    def sendMode(self):
        # Default to "send" on Windows, "listen" on other platforms
        default_value = sys.platform == "win32"
        return self.settings.value("sendMode", default_value, type=bool)

    @sendMode.setter
    def sendMode(self, value):
        self.settings.setValue("sendMode", value)
        self._sendModeChanged.emit()

    _sourceIpChanged = Signal()

    @Property(str, notify=_sourceIpChanged)
    def sourceIp(self):
        return self.settings.value("sourceIp", "")

    @sourceIp.setter
    def sourceIp(self, value):
        self.settings.setValue("sourceIp", value)
        self._sourceIpChanged.emit()

    homeScoreLabelChanged = Signal()
    awayScoreLabelChanged = Signal()
    homeFoulsLabelChanged = Signal()
    awayFoulsLabelChanged = Signal()
    isWrestlingModeChanged = Signal()

    @Property(str, notify=homeScoreLabelChanged)
    def homeScoreLabel(self):
        return self._home_score_label

    @Property(str, notify=awayScoreLabelChanged)
    def awayScoreLabel(self):
        return self._away_score_label

    @Property(str, notify=homeFoulsLabelChanged)
    def homeFoulsLabel(self):
        return self._home_fouls_label

    @Property(str, notify=awayFoulsLabelChanged)
    def awayFoulsLabel(self):
        return self._away_fouls_label

    @Property(bool, notify=isWrestlingModeChanged)
    def isWrestlingMode(self):
        return self._is_wrestling_mode

    def _update_labels_for_sport(self, sport_index):
        # sport_index corresponds to ["Volleyball", "Basketball", "Wrestling"]
        if sport_index == 0:  # Volleyball
            self._home_score_label = "Home Score"
            self._away_score_label = "Away Score"
            self._home_fouls_label = "Home Sets"
            self._away_fouls_label = "Away Sets"
            self._is_wrestling_mode = False
        elif sport_index == 1:  # Basketball
            self._home_score_label = "Home Score"
            self._away_score_label = "Away Score"
            self._home_fouls_label = "Home Fouls"
            self._away_fouls_label = "Away Fouls"
            self._is_wrestling_mode = False
        elif sport_index == 2:  # Wrestling
            self._home_score_label = "Home Match Score"
            self._away_score_label = "Away Match Score"
            self._home_fouls_label = "Home Team Score"
            self._away_fouls_label = "Away Team Score"
            self._is_wrestling_mode = True

        self.homeScoreLabelChanged.emit()
        self.awayScoreLabelChanged.emit()
        self.homeFoulsLabelChanged.emit()
        self.awayFoulsLabelChanged.emit()
        self.isWrestlingModeChanged.emit()

    @Slot()
    def clearGraphics(self):
        """Resets team names and logos to their default state."""
        self.homeName = "HOME"
        self.opponentName = "GUEST"
        self.homeLogo = ""
        self.opponentLogo = ""

    @Slot()
    def prepareToQuit(self):
        """This slot is called from QML when the window is closing."""
        print("Shutdown sequence initiated. Arming process group termination.")
        _shutdown_event.set()

        def kill_process():
            print("Failsafe timer fired. Terminating process.")
            try:
                if platform.system() == "Windows":
                    subprocess.call(["taskkill", "/F", "/T", "/PID", str(os.getpid())])
                else:
                    os.killpg(os.getpgrp(), signal.SIGKILL)
            except Exception as e:
                print(f"Failed to kill process: {e}. Falling back to os._exit().")
                os._exit(1)

        threading.Timer(0.5, kill_process).start()

    @Slot()
    def sendManualUpdate(self):
        """Gathers state from QML and sends it over UDP if in manual+send mode."""
        if not should_apply_manual_input():
            return

        state = self._build_state_from_qml()
        if state and not _shutdown_event.is_set():
            try:
                payload = prepare_packet(state)
                send_everywhere(self._udp_sock, payload, self._dest_addr)
            except OSError as e:
                print(f"⚠️  Failed to send manual update: {e}")

    def _build_state_from_qml(self) -> dict:
        """Reconstructs the entire game state dictionary from QML properties."""
        state = {}
        try:
            if not _main_window:
                return {}
            basketballDigits = _main_window.findChild(QQuickItem, "basketballDigits")
            if not basketballDigits:
                return {}

            h = (
                basketballDigits.property("homeHundredsDigit") * 100
                + basketballDigits.property("homeTensDigit") * 10
                + basketballDigits.property("homeOnesDigit")
            )
            state["home_score"] = h

            v = (
                basketballDigits.property("awayHundredsDigit") * 100
                + basketballDigits.property("awayTensDigit") * 10
                + basketballDigits.property("awayOnesDigit")
            )
            state["visitor_score"] = v

            shot = basketballDigits.property(
                "shotTensDigit"
            ) * 10 + basketballDigits.property("shotOnesDigit")
            state["shot"] = shot

            hf = basketballDigits.property(
                "homeSmallTensDigit"
            ) * 10 + basketballDigits.property("homeSmallOnesDigit")
            state["home_fouls"] = hf

            vf = basketballDigits.property(
                "awaySmallTensDigit"
            ) * 10 + basketballDigits.property("awaySmallOnesDigit")
            state["visitor_fouls"] = vf

            state["period"] = basketballDigits.property("periodDigit")

            minuteTensItem = _main_window.findChild(QQuickItem, "minuteTens")
            fastTenthsItem = _main_window.findChild(QQuickItem, "fastTenths")

            if fastTenthsItem and fastTenthsItem.property("visible"):
                sec = basketballDigits.property(
                    "fastTensDigit"
                ) * 10 + basketballDigits.property("fastOnesDigit")
                tenths = basketballDigits.property("fastTenthsDigit")
                state["clock"] = f"{sec}.{tenths}"
            elif minuteTensItem:
                mins_val = 0
                if minuteTensItem.property("visible"):
                    mins_val += basketballDigits.property("minuteTensDigit") * 10
                mins_val += basketballDigits.property("minuteOnesDigit")
                secs_tens = basketballDigits.property("secondTensDigit")
                secs_ones = basketballDigits.property("secondOnesDigit")
                state["clock"] = f"{mins_val}:{secs_tens}{secs_ones}"
            else:
                state["clock"] = "0:00"
        except Exception as e:
            print(f"❌ Error building state from QML: {e}")
            return {}
        state["home_name"] = self.homeName
        state["opponent_name"] = self.opponentName
        state["weight_class"] = self.weightClass
        return state


# --------------------------------------------------------------------------- #
# Main application
# --------------------------------------------------------------------------- #
def main() -> None:
    # Disable App Nap on macOS using ctypes so we don't need pyobjc
    activity_value = None
    if sys.platform == "darwin":
        try:
            import ctypes
            import ctypes.util

            # Load Foundation
            foundation = ctypes.cdll.LoadLibrary(ctypes.util.find_library("Foundation"))

            # Setup objc_msgSend with basic signature
            objc_msgSend = foundation.objc_msgSend
            objc_msgSend.restype = ctypes.c_void_p
            objc_msgSend.argtypes = [ctypes.c_void_p, ctypes.c_void_p]

            # Setup sel_registerName
            sel_registerName = foundation.sel_registerName
            sel_registerName.restype = ctypes.c_void_p
            sel_registerName.argtypes = [ctypes.c_char_p]

            # Setup objc_getClass
            objc_getClass = foundation.objc_getClass
            objc_getClass.restype = ctypes.c_void_p
            objc_getClass.argtypes = [ctypes.c_char_p]

            # Get NSProcessInfo class
            NSProcessInfo = objc_getClass(b"NSProcessInfo")
            processInfo_sel = sel_registerName(b"processInfo")

            # Call [NSProcessInfo processInfo]
            process_info = objc_msgSend(NSProcessInfo, processInfo_sel)

            if process_info:
                # Call beginActivityWithOptions:reason:
                beginActivity_sel = sel_registerName(
                    b"beginActivityWithOptions:reason:"
                )

                # Create NSString for reason
                NSString = objc_getClass(b"NSString")
                stringWithUTF8String_sel = sel_registerName(b"stringWithUTF8String:")
                reason_str = b"Everscore is running a live scoreboard."

                # Cast msgSend for stringWithUTF8String
                objc_msgSend_string = ctypes.cast(
                    objc_msgSend,
                    ctypes.CFUNCTYPE(
                        ctypes.c_void_p,
                        ctypes.c_void_p,
                        ctypes.c_void_p,
                        ctypes.c_char_p,
                    ),
                )

                reason_nsstring = objc_msgSend_string(
                    NSString, stringWithUTF8String_sel, reason_str
                )

                # Combine UserInitiated and LatencyCritical flags
                NSActivityUserInitiated = 0x00FFFFFF
                NSActivityLatencyCritical = 0xFF00000000
                options = NSActivityUserInitiated | NSActivityLatencyCritical

                # Cast msgSend to accept uint64_t and id
                objc_msgSend_activity = ctypes.cast(
                    objc_msgSend,
                    ctypes.CFUNCTYPE(
                        ctypes.c_void_p,
                        ctypes.c_void_p,
                        ctypes.c_void_p,
                        ctypes.c_uint64,
                        ctypes.c_void_p,
                    ),
                )

                activity = objc_msgSend_activity(
                    ctypes.c_void_p(process_info),
                    beginActivity_sel,
                    options,
                    ctypes.c_void_p(reason_nsstring),
                )

                # beginActivityWithOptions:reason: returns an autoreleased object.
                # Without an explicit retain it is deallocated on the next run-loop
                # drain, which immediately re-enables App Nap and causes timer
                # coalescing (our 16 ms QTimer drops to ~1 Hz when the window is
                # occluded).  Call retain so the token lives for the app's lifetime.
                if activity:
                    retain_sel = sel_registerName(b"retain")
                    objc_msgSend(ctypes.c_void_p(activity), retain_sel)
                    activity_value = activity
                print("App Nap and CPU throttling disabled successfully via ctypes.")

        except Exception as e:
            print(f"An error occurred while trying to disable App Nap via ctypes: {e}")

    global _main_window
    # Suppress FFmpeg warnings
    os.environ["QT_LOGGING_RULES"] = "qt.multimedia.ffmpeg.warning=false"

    # --------------------------------------------------------------------- #
    # Parse CLI arguments
    # --------------------------------------------------------------------- #
    parser = argparse.ArgumentParser(description="Virtual Basketball Scoreboard")
    parser.add_argument(
        "--host",
        default="255.255.255.255",
        help="Broadcast destination for 'send' mode.",
    )
    parser.add_argument("--port", type=int, default=54545, help="UDP port.")
    args = parser.parse_args()

    # --------------------------------------------------------------------- #
    # Unified Networking Setup
    # --------------------------------------------------------------------- #
    udp_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp_sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    udp_sock.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)

    try:
        udp_sock.bind(("0.0.0.0", args.port))
        print(f"📡 Listening for scoreboard data on UDP 0.0.0.0:{args.port}")
        setup_multicast(udp_sock)
    except OSError as e:
        print(f"❌ Failed to bind UDP socket on 0.0.0.0:{args.port}: {e}")
        sys.exit(1)

    send_host = "<broadcast>" if args.host == "255.255.255.255" else args.host
    dest_addr = (send_host, args.port)

    # --------------------------------------------------------------------- #
    # Initialise Qt/QML scene
    # --------------------------------------------------------------------- #
    app = QGuiApplication(sys.argv)
    QQuickStyle.setStyle("Basic")
    if activity_value:
        # Keep the activity object alive for the duration of the app
        app.setProperty("appNapActivity", activity_value)
    app.setQuitOnLastWindowClosed(True)
    engine = QQmlApplicationEngine()

    app_controller = AppController(udp_sock, dest_addr)
    engine.rootContext().setContextProperty("appController", app_controller)

    projection_controller = ProjectionController(engine)
    engine.rootContext().setContextProperty(
        "projectionController", projection_controller
    )

    ndi_controller = NdiController()
    engine.rootContext().setContextProperty("ndiController", ndi_controller)
    print(f"📺 NDI support available: {NDI_AVAILABLE}", flush=True)

    # Resolve path to QML file for PyInstaller
    if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS"):
        # This is the path to the temporary folder where PyInstaller unpacks the app
        qml_file = os.path.join(sys._MEIPASS, "main.qml")
    else:
        # Running as a script
        qml_file = "main.qml"

    engine.load(QUrl.fromLocalFile(qml_file))

    if not engine.rootObjects():
        print("❌ Failed to load QML")
        sys.exit(1)
    _main_window = engine.rootObjects()[0]
    _main_window.setProperty("localIpAddress", get_local_ip())

    _control_panel = _main_window.findChild(QObject, "controlPanel")
    _basketball_digits = _main_window.findChild(QQuickItem, "basketballDigits")
    if _control_panel:
        engine.rootContext().setContextProperty("sharedControlPanel", _control_panel)
    if _basketball_digits:
        engine.rootContext().setContextProperty("sharedBasketballDigits", _basketball_digits)

    # --------------------------------------------------------------------- #
    # Get QML objects for diagnostics
    # --------------------------------------------------------------------- #
    basketballDigits = _main_window.findChild(QQuickItem, "basketballDigits")
    if not basketballDigits:
        print(
            "❌ Critical error: Could not find QML item with objectName 'basketballDigits'. UI will not update."
        )

    # --------------------------------------------------------------------- #
    # Signal handlers / slots
    # --------------------------------------------------------------------- #
    score_updater = ScoreUpdater()
    score_updater.updateScore.connect(
        lambda data: handle_score_update(data, basketballDigits, app_controller)
    )

    @Slot(dict)
    def handle_serial_data(data):
        if not should_apply_serial_input():
            return

        score_updater.updateScore.emit(data)

        if not _shutdown_event.is_set():
            try:
                payload = prepare_packet(data)
                send_everywhere(udp_sock, payload, dest_addr)
            except OSError as e:
                if not _shutdown_event.is_set():
                    print(f"⚠️  Failed to send UDP packet: {e}")

    @Slot(str, str)
    def handle_udp_packet(payload_str, ip_addr):
        if not should_apply_udp_input():
            return

        sourceIpInput = _main_window.findChild(QQuickItem, "sourceIpInput")
        target_ip = ""
        if sourceIpInput:
            target_ip = sourceIpInput.property("text")

        if target_ip and ip_addr != target_ip:
            return
        try:
            state = json.loads(payload_str)
            if not isinstance(state, dict):
                return

            # 1. Sequence / Ordering Verification for resilience (out-of-order & duplicate protection)
            session_id = state.get("session_id")
            seq = state.get("seq")

            if session_id is not None and seq is not None:
                last_session, last_seq, last_time = _last_received_packets.get(ip_addr, (None, -1, 0.0))
                if session_id == last_session:
                    if seq <= last_seq:
                        # Out-of-order or duplicate packet, silently discard
                        return
                else:
                    # Session restarted
                    print(f"🔌 Established session with sender at {ip_addr} (session: {session_id})")

                _last_received_packets[ip_addr] = (session_id, seq, time.time())
            global _last_sender_ip
            _last_sender_ip = ip_addr

            # 2. Mark packet as received for UI connection indicator
            app_controller.register_packet_received()

            # 3. Dispatch update
            score_updater.updateScore.emit(state)

        except json.JSONDecodeError:
            print("⚠️  Received invalid JSON packet, ignoring.")

    # --------------------------------------------------------------------- #
    # Always-on Worker Threads
    # --------------------------------------------------------------------- #
    serial_manager = SerialDataManager()
    serial_manager.data_received.connect(handle_serial_data)

    def serial_thread_target():
        while not _shutdown_event.is_set():
            port = find_serial_port()
            if not port:
                time.sleep(2.0)
                continue

            print(f"🔌 Attempting to open scoreboard serial port: {port}")
            try:
                basketball = Basketball(port)
                basketball.on_update = serial_manager.data_received.emit
                # Block and read from the serial port until shutdown or disconnection
                basketball.export()
            except Exception as e:
                if not _shutdown_event.is_set():
                    print(f"❌ Serial port disconnected or failed: {e}. Retrying in 2 seconds...")

            if not _shutdown_event.is_set():
                time.sleep(2.0)
        print("Serial thread finished.")

    threading.Thread(target=serial_thread_target, daemon=True).start()

    udp_manager = UdpDataManager()
    udp_manager.packet_received.connect(handle_udp_packet)

    def receive_loop():
        udp_sock.settimeout(1.0)
        while not _shutdown_event.is_set():
            try:
                payload, addr = udp_sock.recvfrom(8192)
                if is_subscribe(payload):
                    note_subscriber(addr[0])
                    continue
                try:
                    text = payload.decode()
                except UnicodeDecodeError:
                    continue  # not an everscore packet; don't let it end this thread
                udp_manager.packet_received.emit(text, addr[0])
            except socket.timeout:
                continue
            except OSError:
                if not _shutdown_event.is_set():
                    print("UDP socket error in receive loop.")
                return
        print("UDP receive thread finished.")

    threading.Thread(target=receive_loop, daemon=True).start()

    # Listening: ask the sender being shown (the Source IP, else the last one
    # heard) for direct updates, every couple of seconds.
    def request_direct_updates():
        if not should_apply_udp_input() or _shutdown_event.is_set():
            return
        target = (app_controller.sourceIp or "").strip() or _last_sender_ip
        if not target:
            return
        try:
            udp_sock.sendto(SUBSCRIBE_MESSAGE, (target, args.port))
        except OSError:
            pass

    subscribe_timer = QTimer()
    subscribe_timer.setInterval(SUBSCRIBE_EVERY_MS)
    subscribe_timer.timeout.connect(request_direct_updates)
    subscribe_timer.start()

    # --------------------------------------------------------------------- #
    # Final setup and execution
    # --------------------------------------------------------------------- #
    sys.exit(app.exec())


def handle_score_update(
    state: dict, basketballDigits: QQuickItem, app_controller: AppController
):
    """The actual GUI update logic."""
    if not basketballDigits:
        return

    def to_int(val, default=0):
        try:
            return int(val)
        except (TypeError, ValueError):
            return default

    root = basketballDigits.window()
    if not root:
        return

    controlPanel = root.findChild(QObject, "controlPanel")
    if not controlPanel:
        return

    h = to_int(state.get("home_score"))
    controlPanel.setScoreDigits("home", h)

    v = to_int(state.get("visitor_score"))
    controlPanel.setScoreDigits("visitor", v)

    shot = to_int(state.get("shot"))
    basketballDigits.setProperty("shotTensDigit", (shot // 10) % 10)
    basketballDigits.setProperty("shotOnesDigit", shot % 10)

    home_fouls = to_int(state.get("home_fouls"))
    controlPanel.setFoulDigits("home", home_fouls)

    visitor_fouls = to_int(state.get("visitor_fouls"))
    controlPanel.setFoulDigits("visitor", visitor_fouls)

    period_str = str(state.get("period", ""))
    period_num = next((int(ch) for ch in period_str if ch.isdigit()), 0)
    basketballDigits.setProperty("periodDigit", period_num)

    clock = state.get("clock", "0:00")

    if controlPanel:
        new_clock_time_in_tenths = 0
        if "." in clock:
            parts = clock.split(".", 1)
            sec = to_int(parts[0])
            tenths = to_int(parts[1][:1]) if len(parts) > 1 and parts[1] else 0
            new_clock_time_in_tenths = sec * 10 + tenths
        elif ":" in clock:
            parts = clock.split(":", 1)
            minutes = to_int(parts[0])
            seconds = to_int(parts[1]) if len(parts) > 1 else 0
            new_clock_time_in_tenths = (minutes * 60 + seconds) * 10

        # Ensure clock doesn't go negative
        if new_clock_time_in_tenths < 0:
            new_clock_time_in_tenths = 0

        auto_mode = is_auto_mode()
        if auto_mode:
            # Ensure the local timer is stopped so we don't double-count
            controlPanel.setProperty("clockRunning", False)
            # If the feed lands at 0.1 or below, clamp to 0 so the viewport reaches 00.0
            if new_clock_time_in_tenths <= 1:
                new_clock_time_in_tenths = 0

        controlPanel.setProperty("clockTimeInTenths", new_clock_time_in_tenths)
        try:
            QMetaObject.invokeMethod(controlPanel, "updateClockDisplay")
        except Exception:
            pass

    if not app_controller.localNames:
        if "home_name" in state:
            app_controller.homeName = state["home_name"]
        if "opponent_name" in state:
            app_controller.opponentName = state["opponent_name"]

    if "weight_class" in state:
        app_controller.weightClass = state["weight_class"]


if __name__ == "__main__":
    multiprocessing.freeze_support()
    main()
