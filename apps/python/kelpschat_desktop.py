#!/usr/bin/env python3
"""KelpsChat Desktop — cliente Windows/Linux (PySide6/Qt6).

Layout e features espelham o app nativo macOS:
- Sidebar 240px: header, form de conexão, árvore de canais, DMs, barra de voz
- Área principal: cabeçalho, painel de voz, mensagens (bubbles iMessage-style),
  indicador de digitação, compositor
- Mensagens diretas (DMs): painel separado, histórico persistente em arquivo,
  menu de contexto nos usuários
"""

from __future__ import annotations

import math, os, platform, queue, socket, struct, sys, threading, time, traceback
from dataclasses import dataclass, field
from pathlib import Path
from typing import Callable, Optional

from PySide6.QtCore import QObject, Qt, QTimer, Signal, QPoint
from PySide6.QtGui import QAction, QColor, QFont, QIcon, QPainter, QPainterPath, QPixmap
from PySide6.QtWidgets import (
    QApplication, QFrame, QHBoxLayout, QLabel,
    QLineEdit, QMainWindow, QMenu, QMessageBox, QPushButton,
    QScrollArea, QSizePolicy, QSystemTrayIcon, QVBoxLayout, QWidget,
)

# ── Constants ─────────────────────────────────────────────────────────────────
APP_NAME          = "KelpsChat"
DEFAULT_HOST      = "127.0.0.1"
DEFAULT_PORT      = 5555
MAX_NICK          = 32
VOICE_MAGIC       = "KCVOICE"
VOICE_SAMPLE_RATE = 16_000
VOICE_BLOCK_FRAMES = 320
VOICE_PACKET_BYTES = VOICE_BLOCK_FRAMES * 2
VOICE_RMS_THRESHOLD = 380
LOG_PATH = Path.home() / "KelpsChat.log"

try:
    import sounddevice as sd  # type: ignore
except Exception:
    sd = None

# ── Colors (matching macOS dark theme) ───────────────────────────────────────
C_BG_WIN    = "#191a1d"
C_BG_SIDE   = "#18191c"
C_BG_MAIN   = "#1c1c1d"
C_BG_HDR    = "#1c1c1d"
C_DIVIDER   = "#2e3035"
C_ACCENT    = "#0A84FF"
C_PURPLE    = "#BF5AF2"
C_GREEN     = "#23c552"
C_TEXT      = "#f0f2f5"
C_TEXT_DIM  = "#9da3ad"
C_SECONDARY = "#8c8f95"
C_BUBBLE_L  = "#0A84FF"    # local message
C_BUBBLE_R  = "#303136"    # remote message
C_DM_L      = "#BF5AF2"    # local DM
C_DM_R      = "#5A3A73"    # remote DM
C_HOVER     = "rgba(255,255,255,0.06)"

# ── Stylesheet ────────────────────────────────────────────────────────────────
QSS = f"""
* {{
    font-family: "Segoe UI", "SF Pro Text", "Noto Sans", sans-serif;
    color: {C_TEXT};
    font-size: 13px;
}}
QMainWindow, #root {{ background: {C_BG_WIN}; }}
#sidebar {{ background: {C_BG_SIDE}; border-right: 1px solid {C_DIVIDER}; }}
#mainPanel {{ background: {C_BG_MAIN}; }}
#channelHeader, #dmHeader {{ background: {C_BG_HDR}; border-bottom: 1px solid {C_DIVIDER}; }}
#composerBar {{ background: {C_BG_HDR}; border-top: 1px solid {C_DIVIDER}; }}
#voicePanel {{ background: rgba(10,132,255,0.05); border-bottom: 1px solid {C_DIVIDER}; }}
#sidebarHeader {{ background: rgba(255,255,255,0.03); border-bottom: 1px solid {C_DIVIDER}; }}
#sectionLabel {{
    color: {C_SECONDARY};
    font-size: 10px;
    font-weight: 700;
    letter-spacing: 0.5px;
}}
QScrollArea {{ border: 0; background: transparent; }}
QScrollBar:vertical {{ background: transparent; width: 8px; margin: 0; }}
QScrollBar::handle:vertical {{
    background: #44474e;
    border-radius: 4px;
    min-height: 32px;
}}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {{ height: 0; }}
QScrollBar:horizontal {{ height: 0; }}
QLineEdit {{
    background: rgba(0,0,0,0.2);
    border: 1px solid rgba(255,255,255,0.09);
    border-radius: 9px;
    padding: 7px 10px;
    color: {C_TEXT};
    selection-background-color: {C_ACCENT};
}}
QLineEdit:focus {{ border-color: {C_ACCENT}; }}
QPushButton {{
    background: rgba(255,255,255,0.07);
    border: 0;
    border-radius: 7px;
    padding: 6px 10px;
    color: {C_TEXT};
    font-weight: 600;
}}
QPushButton:hover {{ background: rgba(255,255,255,0.12); }}
QPushButton#primary {{ background: {C_ACCENT}; color: white; }}
QPushButton#primary:hover {{ background: #1977f3; }}
QPushButton#danger {{ background: #f04444; color: white; }}
QPushButton#sendBtn {{ background: {C_ACCENT}; color: white; border-radius: 8px; }}
QPushButton#sendBtn:hover {{ background: #1977f3; }}
QPushButton#sendBtnDM {{ background: {C_PURPLE}; color: white; border-radius: 8px; }}
QPushButton#sendBtnDM:hover {{ background: #6d28d9; }}
QPushButton:disabled {{ opacity: 0.4; }}
QMenu {{
    background: #2b2d32;
    border: 1px solid {C_DIVIDER};
    border-radius: 8px;
    padding: 4px;
}}
QMenu::item {{ padding: 6px 14px; border-radius: 5px; }}
QMenu::item:selected {{ background: {C_ACCENT}; }}
"""

# ── Data classes ──────────────────────────────────────────────────────────────

@dataclass
class Message:
    text:       str
    is_notice:  bool = False
    is_local:   bool = False
    is_private: bool = False
    sender:     str  = ""
    target:     str  = ""
    room:       str  = ""
    is_history: bool = False
    is_separator: bool = False

@dataclass
class DMConversation:
    partner:    str
    messages:   list = field(default_factory=list)  # list[Message]
    has_unread: bool = False

# ── Helpers ───────────────────────────────────────────────────────────────────

def resource_path(*parts: str) -> Path:
    base = getattr(sys, "_MEIPASS", None)
    if base:
        return Path(base, *parts)
    return Path(__file__).resolve().parents[2].joinpath(*parts)

def dm_base_dir(host: str, port: int) -> Path:
    key = f"{host}_{port}".replace(":", "_").replace("/", "_")
    if platform.system() == "Windows":
        base = Path(os.environ.get("APPDATA", Path.home()))
    elif platform.system() == "Darwin":
        base = Path.home() / "Library" / "Application Support"
    else:
        base = Path.home() / ".local" / "share"
    d = base / "KelpsChat" / "dms" / key
    d.mkdir(parents=True, exist_ok=True)
    return d

def rms_int16(payload: bytes) -> float:
    if len(payload) < 2:
        return 0.0
    count = len(payload) // 2
    values = struct.unpack("<" + "h" * count, payload[:count * 2])
    return math.sqrt(sum(v * v for v in values) / count)

def parse_private(line: str):
    """Parse '[privado] sender -> voce: body' → (sender, body)"""
    rest = line[len("[privado] "):]
    if " -> " in rest and ":" in rest:
        arrow = rest.index(" -> ")
        sender = rest[:arrow].strip()
        after = rest[arrow + 4:]
        colon = after.index(":")
        body = after[colon + 1:].strip()
        return sender, body
    if ":" in rest:
        colon = rest.index(":")
        return rest[:colon].strip(), rest[colon + 1:].strip()
    return "", rest

def parse_room_message(line: str, fallback_room: str):
    """Parse '[room] sender: body' → (room, sender, body)."""
    if line.startswith("[") and not line.startswith("[servidor]"):
        end = line.find("]")
        colon = line.find(":")
        if 0 < end < colon:
            room = line[1:end].strip() or fallback_room
            sender = line[end + 1:colon].strip()
            body = line[colon + 1:].strip()
            if sender:
                return room, sender, body
    return fallback_room, "", line

# ── Transport classes ─────────────────────────────────────────────────────────

class ChatTransport:
    def __init__(self, on_line: Callable, on_state: Callable, on_error: Callable) -> None:
        self.on_line  = on_line
        self.on_state = on_state
        self.on_error = on_error
        self.host     = DEFAULT_HOST
        self.port     = DEFAULT_PORT
        self.nickname = ""
        self._sock: Optional[socket.socket] = None
        self._running = threading.Event()
        self._lock    = threading.Lock()

    def connect(self, host: str, port: int, nickname: str) -> None:
        self.disconnect(notify=False)
        self.host = host; self.port = port; self.nickname = nickname
        self._running.set()
        self.on_state("connecting")
        threading.Thread(target=self._worker, daemon=True).start()

    def _worker(self) -> None:
        try:
            sock = socket.create_connection((self.host, self.port), timeout=7)
            sock.settimeout(0.5)
            self._sock = sock
            self.on_state("connected")
            self.send_line(self.nickname)
            buffer = b""
            while self._running.is_set():
                try:
                    chunk = sock.recv(4096)
                except socket.timeout:
                    continue
                except OSError as e:
                    if self._running.is_set():
                        self.on_error(f"Conexão encerrada: {e}")
                    break
                if not chunk:
                    if self._running.is_set():
                        self.on_error("Conexão encerrada pelo servidor.")
                    break
                buffer += chunk
                while b"\n" in buffer:
                    raw, buffer = buffer.split(b"\n", 1)
                    line = raw.decode("utf-8", errors="replace").strip()
                    if line and line != "Digite seu nickname:":
                        self.on_line(line)
        except OSError as e:
            self.on_error(f"Não foi possível conectar: {e}")
        self._running.clear()
        self._close()
        self.on_state("disconnected")

    def send_line(self, line: str) -> bool:
        s = self._sock
        if not s:
            return False
        try:
            with self._lock:
                s.sendall((line.rstrip("\n") + "\n").encode("utf-8"))
            return True
        except OSError as e:
            self.on_error(f"Falha ao enviar: {e}")
            self.disconnect()
            return False

    def disconnect(self, notify: bool = True) -> None:
        self._running.clear()
        self._close()
        if notify:
            self.on_state("disconnected")

    def _close(self) -> None:
        s = self._sock; self._sock = None
        if s:
            try: s.shutdown(socket.SHUT_RDWR)
            except OSError: pass
            try: s.close()
            except OSError: pass


class VoiceTransport:
    def __init__(self, get_peer: Callable, on_notice: Callable,
                 on_remote_speaking: Callable, on_local_speaking: Callable) -> None:
        self.get_peer          = get_peer
        self.on_notice         = on_notice
        self.on_remote_speaking = on_remote_speaking
        self.on_local_speaking  = on_local_speaking
        self._sock: Optional[socket.socket] = None
        self._running          = threading.Event()
        self._in_stream        = None
        self._out_stream       = None
        self._q: queue.Queue   = queue.Queue(maxsize=80)
        self._muted            = False
        self._last_state       = False
        self._last_change      = 0.0

    @property
    def active(self) -> bool: return self._running.is_set()

    @property
    def available(self) -> bool: return sd is not None

    def set_muted(self, muted: bool) -> None:
        self._muted = muted
        if muted: self.on_local_speaking(False)

    def start(self) -> bool:
        if self.active: return True
        if sd is None:
            self.on_notice("Módulo de voz indisponível. Instale: pip install sounddevice")
            return False
        host, port, nick = self.get_peer()
        try:
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.connect((host, port))
            s.settimeout(0.4)
            s.sendall(f"{VOICE_MAGIC} {nick}".encode())
            self._sock = s
            self._running.set()
            threading.Thread(target=self._recv_loop, daemon=True).start()
            self._start_audio()
            self.on_notice("Voz ativada.")
            return True
        except Exception as e:
            self.stop()
            self.on_notice(f"Não foi possível iniciar a voz: {e}")
            return False

    def stop(self) -> None:
        self._running.clear()
        for st in (self._in_stream, self._out_stream):
            if st:
                try: st.stop(); st.close()
                except Exception: pass
        self._in_stream = self._out_stream = None
        s = self._sock; self._sock = None
        if s:
            try: s.close()
            except OSError: pass
        self.on_local_speaking(False)

    def _start_audio(self) -> None:
        assert sd is not None

        def cb_in(indata, frames, _t, status) -> None:
            if status or self._muted or not self._running.is_set():
                self._update_local(False); return
            payload = bytes(indata)
            speaking = rms_int16(payload) >= VOICE_RMS_THRESHOLD
            self._update_local(speaking)
            if speaking and self._sock:
                try: self._sock.sendall(payload[:VOICE_PACKET_BYTES])
                except OSError: pass

        def cb_out(outdata, frames, _t, _s) -> None:
            needed = frames * 2; chunks = bytearray()
            while len(chunks) < needed:
                try: chunks.extend(self._q.get_nowait())
                except queue.Empty: break
            if len(chunks) < needed:
                chunks.extend(b"\x00" * (needed - len(chunks)))
            outdata[:] = bytes(chunks[:needed])

        self._out_stream = sd.RawOutputStream(
            samplerate=VOICE_SAMPLE_RATE, channels=1, dtype="int16",
            blocksize=VOICE_BLOCK_FRAMES, callback=cb_out)
        self._in_stream = sd.RawInputStream(
            samplerate=VOICE_SAMPLE_RATE, channels=1, dtype="int16",
            blocksize=VOICE_BLOCK_FRAMES, callback=cb_in)
        self._out_stream.start(); self._in_stream.start()

    def _update_local(self, speaking: bool) -> None:
        now = time.monotonic()
        if speaking != self._last_state and now - self._last_change > 0.18:
            self._last_state = speaking; self._last_change = now
            self.on_local_speaking(speaking)

    def _recv_loop(self) -> None:
        while self._running.is_set():
            try:
                pkt = self._sock.recv(1500) if self._sock else b""
            except socket.timeout: continue
            except OSError: break
            if len(pkt) <= MAX_NICK: continue
            nick_b = pkt[:MAX_NICK].split(b"\x00", 1)[0]
            nick = nick_b.decode("utf-8", errors="replace")
            audio = pkt[MAX_NICK:]
            if nick: self.on_remote_speaking(nick)
            try:
                self._q.put_nowait(audio)
            except queue.Full:
                try: self._q.get_nowait(); self._q.put_nowait(audio)
                except queue.Empty: pass


# ── Qt Bridge (cross-thread signals) ─────────────────────────────────────────

class Bridge(QObject):
    line           = Signal(str)
    state          = Signal(str)
    notice         = Signal(str)
    speaking       = Signal(str)
    local_speaking = Signal(bool)


# ── UI Widgets ────────────────────────────────────────────────────────────────

class AvatarLabel(QLabel):
    """Circular avatar with letter initial."""
    def __init__(self, letter: str, size: int = 28,
                 color: str = "#44474e", parent=None):
        super().__init__(parent)
        self.setFixedSize(size, size)
        self.setText(letter[:1].upper())
        self.setAlignment(Qt.AlignCenter)
        self.setStyleSheet(f"""
            background: {color};
            border-radius: {size // 2}px;
            font-size: {max(8, size // 3)}px;
            font-weight: 800;
            color: white;
        """)


class BubbleWidget(QFrame):
    """iMessage-style message bubble with asymmetric corners."""

    def __init__(self, text: str, is_local: bool,
                 is_dm: bool = False, is_history: bool = False):
        super().__init__()
        if is_dm:
            bg = C_DM_L if is_local else C_DM_R
        else:
            bg = C_BUBBLE_L if is_local else C_BUBBLE_R

        opacity = "0.7" if is_history else "1.0"

        if is_local:
            radius = "border-top-left-radius:16px; border-top-right-radius:16px; border-bottom-left-radius:16px; border-bottom-right-radius:4px;"
        else:
            radius = "border-top-left-radius:16px; border-top-right-radius:16px; border-bottom-left-radius:4px; border-bottom-right-radius:16px;"

        self.setStyleSheet(f"""
            QFrame {{
                background: {bg};
                {radius}
                opacity: {opacity};
            }}
        """)
        layout = QVBoxLayout(self)
        layout.setContentsMargins(12, 8, 12, 8)
        layout.setSpacing(0)

        lbl = QLabel(text)
        lbl.setWordWrap(True)
        lbl.setTextInteractionFlags(Qt.TextSelectableByMouse)
        lbl.setStyleSheet(f"color: {C_TEXT}; background: transparent; font-size: 13px;")
        lbl.setMaximumWidth(420)
        layout.addWidget(lbl)

        self.setSizePolicy(QSizePolicy.Maximum, QSizePolicy.Preferred)


class MessageRow(QFrame):
    """One chat message row — bubble + avatar, aligned like iMessage."""

    def __init__(self, msg: Message, my_nick: str, parent=None):
        super().__init__(parent)
        self.setFrameShape(QFrame.NoFrame)
        outer = QHBoxLayout(self)
        outer.setContentsMargins(12, 3, 12, 3)
        outer.setSpacing(0)

        # ── Separator ───────────────────────────────────────────────────────
        if msg.is_separator:
            line1 = QFrame(); line1.setFrameShape(QFrame.HLine)
            line1.setStyleSheet("background: rgba(255,255,255,0.1); border:0;")
            lbl = QLabel(msg.text)
            lbl.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 11px; font-weight: 700; padding: 0 8px;")
            lbl.setAlignment(Qt.AlignCenter)
            line2 = QFrame(); line2.setFrameShape(QFrame.HLine)
            line2.setStyleSheet("background: rgba(255,255,255,0.1); border:0;")
            outer.addWidget(line1, 1)
            outer.addWidget(lbl)
            outer.addWidget(line2, 1)
            return

        # ── Notice ──────────────────────────────────────────────────────────
        if msg.is_notice:
            icon = QLabel("ⓘ")
            icon.setStyleSheet(f"color: {C_TEXT_DIM}; background: transparent;")
            text = QLabel(msg.text)
            text.setWordWrap(True)
            text.setTextInteractionFlags(Qt.TextSelectableByMouse)
            text.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 12px; background: transparent;")
            outer.addWidget(icon)
            outer.addSpacing(6)
            outer.addWidget(text, 1)
            return

        is_local = msg.is_local or msg.sender == my_nick
        sender   = msg.sender or ("Você" if is_local else "?")
        bubble   = BubbleWidget(msg.text, is_local, is_dm=msg.is_private, is_history=msg.is_history)

        avatar_color = C_DM_L if (msg.is_private and is_local) else \
                       C_DM_R if msg.is_private else \
                       C_ACCENT if is_local else "#44474e"
        avatar = AvatarLabel(sender[:1], size=28, color=avatar_color)

        inner = QVBoxLayout()
        inner.setSpacing(3)
        inner.setContentsMargins(0, 0, 0, 0)

        if not is_local and sender:
            name_lbl = QLabel(sender)
            color = C_PURPLE if msg.is_private else C_TEXT_DIM
            name_lbl.setStyleSheet(f"color: {color}; font-size: 11px; font-weight: 700; background: transparent; padding: 0 4px;")
            inner.addWidget(name_lbl, 0, Qt.AlignLeft)

        if is_local:
            inner.addWidget(bubble, 0, Qt.AlignRight)
            outer.addStretch(1)
            outer.addLayout(inner)
            outer.addSpacing(8)
            outer.addWidget(avatar, 0, Qt.AlignBottom)
        else:
            inner.addWidget(bubble, 0, Qt.AlignLeft)
            outer.addWidget(avatar, 0, Qt.AlignBottom)
            outer.addSpacing(8)
            outer.addLayout(inner)
            outer.addStretch(1)


class TypingIndicatorWidget(QLabel):
    """Shows 'X está digitando...' below the message list."""

    def __init__(self, parent=None):
        super().__init__(parent)
        self.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 11px; padding: 4px 16px; background: transparent;")
        self.setVisible(False)
        self._timers: dict[str, QTimer] = {}
        self._users: set[str] = set()

    def add_user(self, nick: str) -> None:
        if nick in self._timers:
            self._timers[nick].stop()
        else:
            self._users.add(nick)
            self._refresh()
        t = QTimer(self); t.setSingleShot(True)
        t.timeout.connect(lambda: self._remove(nick))
        t.start(3000)
        self._timers[nick] = t

    def remove_user(self, nick: str) -> None:
        if nick in self._timers:
            self._timers[nick].stop()
        self._remove(nick)

    def clear_all(self) -> None:
        for t in self._timers.values(): t.stop()
        self._timers.clear(); self._users.clear()
        self.setVisible(False)

    def _remove(self, nick: str) -> None:
        self._users.discard(nick); self._timers.pop(nick, None)
        self._refresh()

    def _refresh(self) -> None:
        users = list(self._users)
        if not users:
            self.setVisible(False); return
        if len(users) == 1:
            t = f"● {users[0]} está digitando..."
        elif len(users) == 2:
            t = f"● {users[0]} e {users[1]} estão digitando..."
        else:
            t = "● Várias pessoas estão digitando..."
        self.setText(t); self.setVisible(True)


class EmptyStateWidget(QFrame):
    """Centered empty state matching the macOS room/DM screens."""

    def __init__(self, title: str, subtitle: str, badge: str,
                 accent: str, parent=None):
        super().__init__(parent)
        self.setFrameShape(QFrame.NoFrame)
        outer = QVBoxLayout(self)
        outer.setContentsMargins(24, 24, 24, 24)
        outer.setSpacing(18)
        outer.addStretch(1)

        badge_lbl = QLabel(badge[:2].upper())
        badge_lbl.setFixedSize(86, 86)
        badge_lbl.setAlignment(Qt.AlignCenter)
        badge_lbl.setStyleSheet(f"""
            background: rgba(255,255,255,0.08);
            border: 1px solid rgba(255,255,255,0.10);
            border-radius: 43px;
            color: {accent};
            font-size: 28px;
            font-weight: 800;
        """)
        outer.addWidget(badge_lbl, 0, Qt.AlignCenter)

        title_lbl = QLabel(title)
        title_lbl.setAlignment(Qt.AlignCenter)
        title_lbl.setWordWrap(True)
        title_lbl.setStyleSheet("color: #ffffff; font-size: 22px; font-weight: 800; background: transparent;")
        outer.addWidget(title_lbl)

        sub_lbl = QLabel(subtitle)
        sub_lbl.setAlignment(Qt.AlignCenter)
        sub_lbl.setWordWrap(True)
        sub_lbl.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 14px; background: transparent;")
        outer.addWidget(sub_lbl)

        outer.addStretch(1)


class UserListItem(QFrame):
    """One user row in the channel user list, with click/secondary-click menu."""

    def __init__(self, nick: str, is_me: bool, is_speaking: bool,
                 on_open_dm: Optional[Callable] = None, parent=None):
        super().__init__(parent)
        self.nick       = nick
        self.on_open_dm = on_open_dm
        self.setCursor(Qt.PointingHandCursor if on_open_dm else Qt.ArrowCursor)
        self.setContextMenuPolicy(Qt.CustomContextMenu)
        self.customContextMenuRequested.connect(self._context_menu)

        layout = QHBoxLayout(self)
        layout.setContentsMargins(6, 4, 6, 4)
        layout.setSpacing(7)

        ring_color = C_GREEN if is_speaking else "transparent"
        border = f"border: 1.5px solid {ring_color};" if is_speaking else "border: 1.5px solid transparent;"
        avatar_color = C_ACCENT if is_me else "#44474e"
        avatar = QLabel(nick[:1].upper())
        avatar.setFixedSize(20, 20)
        avatar.setAlignment(Qt.AlignCenter)
        avatar.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        avatar.setStyleSheet(f"""
            background: {avatar_color};
            border-radius: 10px;
            {border}
            font-size: 8px;
            font-weight: 800;
            color: white;
        """)
        layout.addWidget(avatar)

        label = QLabel(nick + (" (eu)" if is_me else ""))
        label.setAttribute(Qt.WA_TransparentForMouseEvents, True)
        label.setStyleSheet(f"""
            color: {'#f0f2f5' if is_me else C_TEXT_DIM};
            font-size: 11px;
            font-weight: {'700' if is_me else '500'};
            background: transparent;
        """)
        layout.addWidget(label)
        layout.addStretch()

    def mousePressEvent(self, event) -> None:
        if event.button() == Qt.LeftButton and self.on_open_dm:
            self._show_options(self.rect().bottomLeft())
            event.accept()
            return
        super().mousePressEvent(event)

    def _context_menu(self, pos: QPoint) -> None:
        if not self.on_open_dm:
            return
        self._show_options(pos)

    def _show_options(self, pos: QPoint) -> None:
        menu = QMenu(self)
        act = menu.addAction("Mensagem direta")
        act.triggered.connect(self.on_open_dm)
        menu.exec(self.mapToGlobal(pos))


class ChannelRowWidget(QFrame):
    """One room row (+ its user list) in the sidebar channel tree."""

    def __init__(self, name: str, count: int, is_current: bool, parent=None):
        super().__init__(parent)
        self._name    = name
        self._current = is_current
        self._layout  = QVBoxLayout(self)
        self._layout.setContentsMargins(0, 0, 0, 0)
        self._layout.setSpacing(0)
        self._build_row(name, count, is_current)

    def _build_row(self, name: str, count: int, is_current: bool):
        row = QFrame()
        row.setCursor(Qt.PointingHandCursor)
        hl = QHBoxLayout(row)
        hl.setContentsMargins(9, 6, 9, 6)
        hl.setSpacing(7)

        icon = QLabel("🔊" if is_current else "🔈")
        icon.setFixedWidth(18)
        color = C_ACCENT if is_current else C_SECONDARY
        icon.setStyleSheet(f"color: {color}; font-size: 11px; background: transparent;")
        hl.addWidget(icon)

        lbl = QLabel(name)
        lbl.setStyleSheet(f"""
            color: {'#f0f2f5' if is_current else C_TEXT_DIM};
            font-size: 12px;
            font-weight: {'700' if is_current else '500'};
            background: transparent;
        """)
        hl.addWidget(lbl, 1)

        if not is_current and count > 0:
            badge = QLabel(str(count))
            badge.setStyleSheet(f"""
                color: {C_SECONDARY};
                font-size: 10px;
                font-weight: 700;
                background: rgba(255,255,255,0.1);
                border-radius: 8px;
                padding: 1px 5px;
            """)
            hl.addWidget(badge)

        bg = C_ACCENT + "26" if is_current else "transparent"
        row.setStyleSheet(f"QFrame {{ background: {bg}; border-radius: 7px; }}")
        self._layout.addWidget(row)
        self._row_frame = row

    def add_users(self, users: list, my_nick: str, speaking: set,
                  on_open_dm: Callable) -> None:
        for user in users:
            item = UserListItem(
                nick=user, is_me=(user == my_nick),
                is_speaking=(user in speaking),
                on_open_dm=None if user == my_nick else lambda u=user: on_open_dm(u)
            )
            container = QFrame()
            cl = QHBoxLayout(container)
            cl.setContentsMargins(24, 0, 0, 0)
            cl.addWidget(item)
            self._layout.addWidget(container)


class DMSidebarRow(QFrame):
    """One DM partner row in the sidebar."""

    def __init__(self, partner: str, has_unread: bool, is_active: bool,
                 on_click: Callable, parent=None):
        super().__init__(parent)
        self.setCursor(Qt.PointingHandCursor)
        hl = QHBoxLayout(self)
        hl.setContentsMargins(9, 6, 9, 6)
        hl.setSpacing(7)

        avatar = AvatarLabel(partner[:1], size=22, color=C_PURPLE)
        hl.addWidget(avatar)

        lbl = QLabel(partner)
        weight = "800" if has_unread else "500"
        color  = C_TEXT if has_unread else C_TEXT_DIM
        lbl.setStyleSheet(f"color: {color}; font-size: 12px; font-weight: {weight}; background: transparent;")
        hl.addWidget(lbl, 1)

        if has_unread:
            dot = QLabel("●")
            dot.setStyleSheet(f"color: {C_ACCENT}; font-size: 7px; background: transparent;")
            hl.addWidget(dot)

        bg = C_PURPLE + "2e" if is_active else "transparent"
        self.setStyleSheet(f"QFrame {{ background: {bg}; border-radius: 7px; }}")

        self.mousePressEvent = lambda _: on_click()


class VoiceParticipantCard(QFrame):
    """One avatar card in the voice participants panel."""

    def __init__(self, nick: str, is_me: bool, is_speaking: bool, parent=None):
        super().__init__(parent)
        vl = QVBoxLayout(self)
        vl.setContentsMargins(4, 4, 4, 4)
        vl.setSpacing(5)
        vl.setAlignment(Qt.AlignCenter)
        self.setFixedWidth(64)

        border_color = C_GREEN if is_speaking else "transparent"
        bg_color = C_ACCENT if is_me else "#44474e"
        av = QLabel(nick[:2].upper())
        av.setFixedSize(44, 44)
        av.setAlignment(Qt.AlignCenter)
        av.setStyleSheet(f"""
            background: {bg_color};
            border-radius: 22px;
            border: 2.5px solid {border_color};
            font-size: 14px;
            font-weight: 900;
            color: white;
        """)
        vl.addWidget(av, 0, Qt.AlignCenter)

        name_lbl = QLabel((nick + " (eu)") if is_me else nick)
        name_color = C_GREEN if is_speaking else C_TEXT_DIM
        name_lbl.setStyleSheet(f"color: {name_color}; font-size: 10px; font-weight: 600; background: transparent;")
        name_lbl.setAlignment(Qt.AlignCenter)
        name_lbl.setMaximumWidth(64)
        vl.addWidget(name_lbl)


# ── Main Window ───────────────────────────────────────────────────────────────

class KelpsChatWindow(QMainWindow):

    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle(APP_NAME)
        self.resize(1180, 720)
        self.setMinimumSize(920, 560)

        icon_path = resource_path("apps", "macos", "KelpsChatMac",
                                  "Resources", "Assets", "KelpsChatIcon.png")
        self._app_icon = QIcon(str(icon_path)) if icon_path.exists() else QIcon()
        if icon_path.exists():
            self.setWindowIcon(self._app_icon)
        self._tray: Optional[QSystemTrayIcon] = None
        if QSystemTrayIcon.isSystemTrayAvailable():
            self._tray = QSystemTrayIcon(self._app_icon, self)
            self._tray.setToolTip(APP_NAME)
            self._tray.show()

        # ── App state ────────────────────────────────────────────────────────
        self.rooms:         list[str]         = ["Lobby"]
        self.room_counts:   dict[str, int]    = {"Lobby": 0}
        self.current_room:  str               = "Lobby"
        self.room_users:    list[str]         = []
        self.voice_users:   list[str]         = []
        self.speaking_users: set[str]         = set()
        self.speaking_until: dict[str, float] = {}
        self.connected:     bool              = False
        self.connection_state: str            = "disconnected"
        self.voice_enabled: bool              = False
        self.muted:         bool              = False

        # DM state
        self.dm_convs:      dict[str, list]   = {}  # partner → list[Message]
        self.active_dm:     Optional[str]      = None
        self.unread_dms:    set[str]           = set()
        self._create_channel_expanded: bool    = False

        # Typing
        self.typing_users:  list[str]         = []
        self._typing_timers: dict[str, QTimer] = {}
        self._last_typing_sent: float         = 0.0

        # History receive tracking
        self._recv_history = False
        self._scroll_pending = False

        # Bridge + transports
        self.bridge = Bridge()
        self.bridge.line.connect(self._on_line)
        self.bridge.state.connect(self._on_state)
        self.bridge.notice.connect(self._add_notice)
        self.bridge.speaking.connect(self._mark_speaking_remote)
        self.bridge.local_speaking.connect(lambda flag: self._mark_speaking_local(flag))

        self.transport = ChatTransport(
            on_line=self.bridge.line.emit,
            on_state=self.bridge.state.emit,
            on_error=self.bridge.notice.emit,
        )
        self.voice = VoiceTransport(
            get_peer=self._voice_peer,
            on_notice=self.bridge.notice.emit,
            on_remote_speaking=self.bridge.speaking.emit,
            on_local_speaking=self.bridge.local_speaking.emit,
        )

        # Sync timer
        self._sync_timer = QTimer(self)
        self._sync_timer.timeout.connect(self._auto_refresh)

        # Speaking expiry timer
        self._speak_timer = QTimer(self)
        self._speak_timer.timeout.connect(self._tick_speaking)
        self._speak_timer.start(400)

        self._build_ui()
        self._refresh_all()

    # ── Build UI ──────────────────────────────────────────────────────────────

    def _build_ui(self) -> None:
        root = QWidget(); root.setObjectName("root")
        self.setCentralWidget(root)
        main = QHBoxLayout(root)
        main.setContentsMargins(0, 0, 0, 0)
        main.setSpacing(0)

        sidebar = self._build_sidebar()
        sidebar.setObjectName("sidebar")
        sidebar.setFixedWidth(240)
        main.addWidget(sidebar)

        divider = QFrame(); divider.setFrameShape(QFrame.VLine)
        divider.setStyleSheet(f"background: {C_DIVIDER}; border: 0;")
        divider.setFixedWidth(1)
        main.addWidget(divider)

        right = self._build_main_panel()
        right.setObjectName("mainPanel")
        main.addWidget(right, 1)

    def _build_sidebar(self) -> QFrame:
        sidebar = QFrame()
        vl = QVBoxLayout(sidebar)
        vl.setContentsMargins(0, 0, 0, 0)
        vl.setSpacing(0)

        # ── Header ──────────────────────────────────────────────────────────
        header = QFrame(); header.setObjectName("sidebarHeader")
        header.setFixedHeight(56)
        hl = QHBoxLayout(header)
        hl.setContentsMargins(12, 0, 12, 0)
        hl.setSpacing(10)

        icon_path = resource_path("apps", "macos", "KelpsChatMac",
                                  "Resources", "Assets", "KelpsChatIcon.png")
        logo = QLabel()
        logo.setFixedSize(34, 34)
        if icon_path.exists():
            pix = QPixmap(str(icon_path)).scaled(34, 34, Qt.KeepAspectRatio, Qt.SmoothTransformation)
            logo.setPixmap(pix)
        else:
            logo.setText("K")
            logo.setAlignment(Qt.AlignCenter)
            logo.setStyleSheet("background: #0b0e13; border-radius: 8px; font-size: 16px; font-weight: 900; color: white;")
        hl.addWidget(logo)

        title_box = QVBoxLayout(); title_box.setSpacing(0)
        title = QLabel(APP_NAME)
        title.setStyleSheet("font-weight: 900; font-size: 13px; color: #ffffff; background: transparent;")
        subtitle = QLabel("Voice Rooms")
        subtitle.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 10px; background: transparent;")
        title_box.addWidget(title); title_box.addWidget(subtitle)
        hl.addLayout(title_box, 1)

        self._conn_dot = QLabel("●")
        self._conn_dot.setStyleSheet(f"color: {C_SECONDARY}; font-size: 10px;")
        hl.addWidget(self._conn_dot)
        vl.addWidget(header)

        div1 = QFrame(); div1.setFrameShape(QFrame.HLine)
        div1.setStyleSheet(f"background: {C_DIVIDER}; border: 0;"); div1.setFixedHeight(1)
        vl.addWidget(div1)

        # ── Connection form ──────────────────────────────────────────────────
        self._conn_panel = QFrame()
        cl = QVBoxLayout(self._conn_panel)
        cl.setContentsMargins(10, 10, 10, 10)
        cl.setSpacing(7)

        self.host_input = QLineEdit(DEFAULT_HOST)
        self.host_input.setPlaceholderText("IP do servidor")
        cl.addWidget(self.host_input)

        self.port_input = QLineEdit(str(DEFAULT_PORT))
        self.port_input.setPlaceholderText("Porta")
        self.port_input.setVisible(False)
        self.nick_input = QLineEdit(os.environ.get("USERNAME") or os.environ.get("USER") or "Kelps")
        self.nick_input.setPlaceholderText("Nickname")
        cl.addWidget(self.nick_input)

        button_row = QHBoxLayout(); button_row.setSpacing(7)
        self._connect_btn = QPushButton("Conectar")
        self._connect_btn.setObjectName("primary")
        self._connect_btn.clicked.connect(self._toggle_connection)
        button_row.addWidget(self._connect_btn, 1)

        self._conn_disc_btn = QPushButton("⏻")
        self._conn_disc_btn.setToolTip("Desconectar")
        self._conn_disc_btn.setFixedWidth(36)
        self._conn_disc_btn.setEnabled(False)
        self._conn_disc_btn.clicked.connect(self._disconnect)
        button_row.addWidget(self._conn_disc_btn)
        cl.addLayout(button_row)
        vl.addWidget(self._conn_panel)

        div2 = QFrame(); div2.setFrameShape(QFrame.HLine)
        div2.setStyleSheet(f"background: {C_DIVIDER}; border: 0;"); div2.setFixedHeight(1)
        vl.addWidget(div2)

        # ── Channel tree scroll area ─────────────────────────────────────────
        self._tree_scroll = QScrollArea()
        self._tree_scroll.setWidgetResizable(True)
        self._tree_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        self._tree_content = QWidget()
        self._tree_layout  = QVBoxLayout(self._tree_content)
        self._tree_layout.setContentsMargins(8, 8, 8, 8)
        self._tree_layout.setSpacing(1)
        self._tree_layout.addStretch()
        self._tree_scroll.setWidget(self._tree_content)
        vl.addWidget(self._tree_scroll, 1)

        div3 = QFrame(); div3.setFrameShape(QFrame.HLine)
        div3.setStyleSheet(f"background: {C_DIVIDER}; border: 0;"); div3.setFixedHeight(1)
        vl.addWidget(div3)

        # ── Voice status bar ─────────────────────────────────────────────────
        self._voice_bar = self._build_voice_bar()
        vl.addWidget(self._voice_bar)

        return sidebar

    def _build_voice_bar(self) -> QFrame:
        bar = QFrame(); bar.setFixedHeight(58)
        hl = QHBoxLayout(bar)
        hl.setContentsMargins(8, 8, 8, 8)
        hl.setSpacing(8)

        self._bar_avatar = AvatarLabel("K", size=30, color=C_SECONDARY + "77")
        hl.addWidget(self._bar_avatar)

        info = QVBoxLayout(); info.setSpacing(0)
        self._bar_nick = QLabel("—")
        self._bar_nick.setStyleSheet("font-weight: 700; font-size: 12px; color: #f0f2f5; background: transparent;")
        self._bar_state = QLabel("Desconectado")
        self._bar_state.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 10px; background: transparent;")
        info.addWidget(self._bar_nick); info.addWidget(self._bar_state)
        hl.addLayout(info, 1)

        def icon_btn(icon_text: str, tooltip: str) -> QPushButton:
            b = QPushButton(icon_text)
            b.setFixedSize(28, 26)
            b.setToolTip(tooltip)
            b.setStyleSheet("background: rgba(255,255,255,0.08); border-radius: 6px; font-size: 12px;")
            return b

        self._mute_btn  = icon_btn("🎙", "Mutar / Desmutar")
        self._voice_btn = icon_btn("◉", "Entrar / Sair da voz")
        self._disc_btn  = icon_btn("↪", "Desconectar")
        self._mute_btn.clicked.connect(self._toggle_mute)
        self._voice_btn.clicked.connect(self._toggle_voice)
        self._disc_btn.clicked.connect(self._disconnect)
        hl.addWidget(self._mute_btn)
        hl.addWidget(self._voice_btn)
        hl.addWidget(self._disc_btn)

        return bar

    def _build_main_panel(self) -> QFrame:
        panel = QFrame()
        vl = QVBoxLayout(panel)
        vl.setContentsMargins(0, 0, 0, 0)
        vl.setSpacing(0)

        # ── Channel / DM header ──────────────────────────────────────────────
        self._header_stack = QWidget()
        hs = QVBoxLayout(self._header_stack)
        hs.setContentsMargins(0, 0, 0, 0)
        hs.setSpacing(0)

        self._room_header = self._build_room_header()
        self._dm_header   = self._build_dm_header()
        hs.addWidget(self._room_header)
        hs.addWidget(self._dm_header)
        vl.addWidget(self._header_stack)

        # ── Voice panel (horizontal card scroll) ─────────────────────────────
        self._voice_panel = QFrame(); self._voice_panel.setObjectName("voicePanel")
        self._voice_panel.setFixedHeight(110)
        vp_hl = QHBoxLayout(self._voice_panel)
        vp_hl.setContentsMargins(14, 0, 14, 0)
        vp_hl.setSpacing(0)

        vp_label_box = QVBoxLayout(); vp_label_box.setSpacing(2)
        vp_lbl = QLabel("Participantes de voz")
        vp_lbl.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 11px; font-weight: 700; background: transparent;")
        vp_icon = QLabel("〜")
        vp_icon.setStyleSheet(f"color: {C_ACCENT}; font-size: 14px; background: transparent;")
        vp_label_box.addStretch()
        vp_label_box.addWidget(vp_icon)
        vp_label_box.addWidget(vp_lbl)
        vp_label_box.addStretch()
        vp_hl.addLayout(vp_label_box)
        vp_hl.addSpacing(12)

        self._vp_scroll = QScrollArea()
        self._vp_scroll.setWidgetResizable(True)
        self._vp_scroll.setVerticalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        self._vp_content = QWidget()
        self._vp_layout  = QHBoxLayout(self._vp_content)
        self._vp_layout.setContentsMargins(0, 10, 0, 10)
        self._vp_layout.setSpacing(10)
        self._vp_layout.addStretch()
        self._vp_scroll.setWidget(self._vp_content)
        self._vp_scroll.setStyleSheet("background: transparent; border: 0;")
        vp_hl.addWidget(self._vp_scroll, 1)
        self._voice_panel.setVisible(False)
        vl.addWidget(self._voice_panel)

        # ── Messages scroll area ──────────────────────────────────────────────
        self._msg_scroll = QScrollArea()
        self._msg_scroll.setWidgetResizable(True)
        self._msg_scroll.setHorizontalScrollBarPolicy(Qt.ScrollBarAlwaysOff)
        self._msg_content = QWidget()
        self._msg_content.setStyleSheet(f"background: {C_BG_MAIN};")
        self._msg_layout  = QVBoxLayout(self._msg_content)
        self._msg_layout.setContentsMargins(0, 16, 0, 16)
        self._msg_layout.setSpacing(2)
        self._msg_layout.addStretch()
        self._msg_scroll.setWidget(self._msg_content)
        self._msg_scroll.verticalScrollBar().rangeChanged.connect(
            lambda _min, _max: self._scroll_bottom() if self._scroll_pending else None
        )
        vl.addWidget(self._msg_scroll, 1)

        # ── Typing indicator ──────────────────────────────────────────────────
        self._typing_widget = TypingIndicatorWidget()
        vl.addWidget(self._typing_widget)

        # ── Composer ─────────────────────────────────────────────────────────
        composer = QFrame(); composer.setObjectName("composerBar")
        composer.setFixedHeight(58)
        cl = QHBoxLayout(composer)
        cl.setContentsMargins(14, 10, 14, 10)
        cl.setSpacing(10)

        self._composer_icon = QLabel("💬")
        self._composer_icon.setStyleSheet("font-size: 14px; background: transparent;")
        cl.addWidget(self._composer_icon)

        self.msg_input = QLineEdit()
        self.msg_input.setPlaceholderText("Mensagem ou comando (/ajuda)")
        self.msg_input.returnPressed.connect(self._send)
        self.msg_input.textChanged.connect(self._on_input_changed)
        self.msg_input.setStyleSheet("""
            QLineEdit {
                background: rgba(0,0,0,0.2);
                border: 1px solid rgba(255,255,255,0.09);
                border-radius: 20px;
                padding: 7px 14px;
                font-size: 13px;
            }
            QLineEdit:focus { border-color: #0A84FF; }
        """)
        cl.addWidget(self.msg_input, 1)

        self._send_btn = QPushButton("➤")
        self._send_btn.setObjectName("sendBtn")
        self._send_btn.setFixedSize(40, 36)
        self._send_btn.clicked.connect(self._send)
        cl.addWidget(self._send_btn)

        vl.addWidget(composer)
        return panel

    def _build_room_header(self) -> QFrame:
        hdr = QFrame(); hdr.setObjectName("channelHeader"); hdr.setFixedHeight(58)
        hl = QHBoxLayout(hdr); hl.setContentsMargins(16, 0, 16, 0); hl.setSpacing(10)

        self._hdr_icon = QLabel("🔊")
        self._hdr_icon.setStyleSheet(f"color: {C_ACCENT}; font-size: 18px; font-weight: 900; background: transparent;")
        hl.addWidget(self._hdr_icon)

        info = QVBoxLayout(); info.setSpacing(0)
        self._hdr_title = QLabel("Lobby")
        self._hdr_title.setStyleSheet("font-size: 15px; font-weight: 900; color: #ffffff; background: transparent;")
        self._hdr_sub = QLabel("Aguardando conexão")
        self._hdr_sub.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 11px; background: transparent;")
        info.addWidget(self._hdr_title); info.addWidget(self._hdr_sub)
        hl.addLayout(info, 1)

        self._hdr_users = QLabel("0 usuários")
        self._hdr_users.setStyleSheet(f"""
            background: rgba(255,255,255,0.08);
            color: {C_TEXT_DIM};
            border-radius: 12px;
            padding: 5px 10px;
            font-size: 11px;
            font-weight: 700;
        """)
        hl.addWidget(self._hdr_users)

        btn_stats = QPushButton("📊")
        btn_stats.setFixedSize(30, 28)
        btn_stats.setToolTip("Status do servidor (/stats)")
        btn_stats.clicked.connect(lambda: self.transport.send_line("/stats"))
        btn_stats.setStyleSheet("background: transparent; border: 0; font-size: 14px;")
        hl.addWidget(btn_stats)
        self._hdr_stats_btn = btn_stats

        btn_leave = QPushButton("←")
        btn_leave.setFixedSize(30, 28)
        btn_leave.setToolTip("Voltar ao Lobby")
        btn_leave.clicked.connect(lambda: self.transport.send_line("/sair-sala"))
        btn_leave.setStyleSheet(f"background: transparent; border: 0; color: {C_TEXT_DIM}; font-size: 16px;")
        hl.addWidget(btn_leave)
        self._hdr_leave_btn = btn_leave

        return hdr

    def _build_dm_header(self) -> QFrame:
        hdr = QFrame(); hdr.setObjectName("dmHeader"); hdr.setFixedHeight(58)
        hl = QHBoxLayout(hdr); hl.setContentsMargins(16, 0, 16, 0); hl.setSpacing(10)

        btn_back = QPushButton("‹")
        btn_back.setFixedSize(28, 26)
        btn_back.setToolTip("Voltar")
        btn_back.clicked.connect(self._close_dm)
        btn_back.setStyleSheet(f"background: transparent; border: 0; color: {C_TEXT_DIM}; font-size: 18px; font-weight: 900;")
        hl.addWidget(btn_back)

        self._dm_hdr_avatar = AvatarLabel("?", size=30, color=C_PURPLE)
        hl.addWidget(self._dm_hdr_avatar)

        info = QVBoxLayout(); info.setSpacing(0)
        self._dm_hdr_title = QLabel("?")
        self._dm_hdr_title.setStyleSheet("font-size: 15px; font-weight: 900; color: #ffffff; background: transparent;")
        sub = QLabel("Mensagem direta")
        sub.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 11px; background: transparent;")
        info.addWidget(self._dm_hdr_title); info.addWidget(sub)
        hl.addLayout(info, 1)

        lock = QLabel("🔒")
        lock.setStyleSheet(f"color: {C_PURPLE}; font-size: 12px; background: transparent;")
        hl.addWidget(lock)

        hdr.setVisible(False)
        return hdr

    # ── DM logic ──────────────────────────────────────────────────────────────

    def _dm_dir(self) -> Path:
        host = self.host_input.text().strip() or DEFAULT_HOST
        port = int(self.port_input.text().strip() or DEFAULT_PORT)
        return dm_base_dir(host, port)

    def _dm_file(self, partner: str) -> Path:
        return self._dm_dir() / f"{partner}.log"

    def _save_dm(self, partner: str, sender: str, body: str) -> None:
        line = f"{sender}: {body}\n"
        try:
            with open(self._dm_file(partner), "a", encoding="utf-8") as f:
                f.write(line)
        except OSError:
            pass

    def _load_dm_history(self, partner: str) -> list:
        f = self._dm_file(partner)
        if not f.exists():
            return []
        try:
            lines = f.read_text(encoding="utf-8").splitlines()
        except OSError:
            return []
        if not lines:
            return []
        my_nick = self.nick_input.text().strip()
        msgs = [Message(text="━━ Histórico ━━", is_separator=True)]
        for ln in lines:
            if ":" in ln:
                idx = ln.index(":")
                sender = ln[:idx].strip()
                body   = ln[idx+1:].strip()
                msgs.append(Message(text=body, sender=sender,
                                    is_local=(sender == my_nick),
                                    is_private=True, is_history=True))
        msgs.append(Message(text="━━ Hoje ━━", is_separator=True))
        return msgs

    def open_dm(self, partner: str) -> None:
        if partner not in self.dm_convs:
            self.dm_convs[partner] = self._load_dm_history(partner)
        self.active_dm = partner
        self.unread_dms.discard(partner)
        self._refresh_all()
        self.msg_input.setFocus()

    def _activate_dm(self, partner: str) -> None:
        """Switch the main view to a DM conversation, matching the macOS app."""
        if not partner:
            return
        if partner not in self.dm_convs:
            self.dm_convs[partner] = self._load_dm_history(partner)
        self.active_dm = partner
        self.unread_dms.discard(partner)
        self._typing_widget.clear_all()
        self._refresh_all()
        self.msg_input.setFocus()

    def _close_dm(self) -> None:
        self.active_dm = None
        self._refresh_all()

    def _append_dm(self, partner: str, msg: Message) -> None:
        if partner not in self.dm_convs:
            self.dm_convs[partner] = self._load_dm_history(partner)
        self.dm_convs[partner].append(msg)
        if self.active_dm == partner:
            self._refresh_messages()

    # ── Send logic ────────────────────────────────────────────────────────────

    def _send(self) -> None:
        text = self.msg_input.text().strip()
        if not text or not self.connected:
            return
        self.msg_input.clear()

        if self.active_dm:
            partner = self.active_dm
            self.transport.send_line(f"/msg {partner} {text}")
            msg = Message(text=text, sender=self.nick_input.text().strip(),
                          is_local=True, is_private=True)
            self._append_dm(partner, msg)
            self._save_dm(partner, msg.sender, text)
            self._activate_dm(partner)
            return

        if text == "/sair":
            self.transport.send_line(text)
            self._disconnect()
            return

        # Route /msg /pm /privado typed in room → abre painel DM automaticamente
        parts = text.split(None, 2)
        if len(parts) >= 3 and parts[0].lower() in ("/msg", "/pm", "/privado"):
            partner = parts[1]
            body    = parts[2]
            self.transport.send_line(text)
            msg = Message(text=body, sender=self.nick_input.text().strip(),
                          is_local=True, is_private=True)
            self._append_dm(partner, msg)
            self._save_dm(partner, msg.sender, body)
            # Abre o painel DM automaticamente para o remetente
            self._activate_dm(partner)
            return

        ok = self.transport.send_line(text)
        if ok and not text.startswith("/"):
            msg = Message(text=text, sender=self.nick_input.text().strip(),
                          is_local=True, room=self.current_room)
            self._append_room(msg)
            self._refresh_messages()

    def _on_input_changed(self, text: str) -> None:
        if text and self.connected and not self.active_dm:
            now = time.monotonic()
            if now - self._last_typing_sent > 2.0:
                self._last_typing_sent = now
                self.transport.send_line("/digitando")

    # ── Room message storage ───────────────────────────────────────────────────

    def _append_room(self, msg: Message) -> None:
        if not hasattr(self, "_room_store"):
            self._room_store: dict[str, list] = {}
        room = msg.room or self.current_room
        if room not in self._room_store:
            self._room_store[room] = []
        self._room_store[room].append(msg)
        if room == self.current_room and self.active_dm is None:
            if len(self._room_store[room]) == 1:
                self._refresh_messages()
            else:
                self._add_msg_widget(msg)

    def _get_room_msgs(self, room: str) -> list:
        if not hasattr(self, "_room_store"):
            self._room_store = {}
        return self._room_store.get(room, [])

    # ── Incoming line processing ───────────────────────────────────────────────

    def _on_line(self, line: str) -> None:
        # History markers
        if line == "[servidor] --- Historico da sala ---":
            self._recv_history = True; return
        if line == "[servidor] --- Fim do historico ---":
            self._recv_history = False
            if self._get_room_msgs(self.current_room):
                self._append_room(Message(text="━━ Hoje ━━", is_separator=True,
                                          room=self.current_room))
            return

        # Typing indicator
        if line.startswith("[servidor] Digitando:"):
            nick = line[len("[servidor] Digitando:"):].strip()
            if nick and nick != self.nick_input.text().strip():
                self._typing_widget.add_user(nick)
            return

        # Suppress DM send confirmation
        if line.startswith("[servidor] Privado enviado para "):
            return

        # Incoming DM → abre painel automaticamente para o receptor
        if line.startswith("[privado] "):
            sender, body = parse_private(line)
            if not sender:
                return
            msg = Message(text=body, sender=sender, is_private=True)
            self._append_dm(sender, msg)
            self._save_dm(sender, sender, body)
            if self.active_dm != sender:
                self.unread_dms.add(sender)
            self._activate_dm(sender)
            self._notify(f"Mensagem direta de {sender}", body)
            return

        # Erros de DM → mostra no painel DM se estiver aberto
        if self.active_dm and (
            line.startswith("[servidor] Usuario nao encontrado") or
            line.startswith("[servidor] Voce nao pode enviar mensagem privada") or
            line.startswith("[servidor] Uso: /msg")
        ):
            err_text = line.replace("[servidor] ", "", 1)
            err_msg = Message(text=err_text, sender="", is_notice=True)
            self._append_dm(self.active_dm, err_msg)
            self._refresh_messages()
            return

        # Room list
        if line.startswith("[servidor] Salas: "):
            self._parse_rooms(line); self._refresh_sidebar(); return

        # User list
        if line.startswith("[servidor] Usuarios em "):
            self._parse_users(line); self._refresh_sidebar(); return

        # Voice user list
        if line.startswith("[servidor] Voz em "):
            self._parse_voice(line); self._refresh_voice_panel(); return

        # Room events
        if line.startswith("[servidor] Voce entrou na sala "):
            room = line.replace("[servidor] Voce entrou na sala ", "").strip(" .")
            self._enter_room(room)
        elif line.startswith("[servidor] Sala criada: "):
            room = line.replace("[servidor] Sala criada: ", "").split(".")[0].strip()
            self._enter_room(room)
        elif (line.startswith("[servidor] Voce voltou para o Lobby") or
              line.startswith("[servidor] Voce ja esta no Lobby") or
              line == "[servidor] Voce entrou no Lobby. Use /ajuda para ver comandos."):
            self._enter_room("Lobby")

        # Peer join/leave — update typing / user list
        self._update_from_notice(line)

        if line.startswith("[servidor] Voz pronta no UDP"): return

        # Display in chat
        is_notice  = line.startswith("[servidor]")
        is_history = self._recv_history
        room, sender, body = parse_room_message(line, self.current_room)
        if sender:
            self._typing_widget.remove_user(sender)
        msg = Message(text=body, is_notice=is_notice, is_history=is_history,
                      room=room, sender=sender,
                      is_local=(sender == self.nick_input.text().strip()))
        self._append_room(msg)
        if not is_notice and sender and sender != self.nick_input.text().strip() and not self.isActiveWindow():
            self._notify(f"{sender} em #{room}", body)

    def _on_state(self, state: str) -> None:
        self.connection_state = state
        self.connected = (state == "connected")
        if state == "connected":
            self._connect_btn.setText("Desconectar")
            self._conn_disc_btn.setEnabled(True)
            self._conn_panel.setVisible(False)
            self._add_notice("Conectado. Digite /ajuda para ver comandos.")
            self._sync_timer.start(7000)
            QTimer.singleShot(400, self._auto_refresh)
        elif state == "connecting":
            self._connect_btn.setText("Conectando...")
            self._conn_disc_btn.setEnabled(False)
        else:
            self._connect_btn.setText("Conectar")
            self._conn_disc_btn.setEnabled(False)
            self._conn_panel.setVisible(True)
            self.voice_enabled = False
            self.voice_users   = []
            self.room_users    = []
            self.active_dm     = None
            self._recv_history = False
            self._sync_timer.stop()
            self._typing_widget.clear_all()
        self._refresh_all()

    def _add_notice(self, text: str) -> None:
        msg = Message(text=text, is_notice=True, room=self.current_room)
        self._append_room(msg)

    # ── Parsing helpers ────────────────────────────────────────────────────────

    def _parse_rooms(self, line: str) -> None:
        raw = line.replace("[servidor] Salas: ", "")
        rooms, counts = [], {}
        for token in raw.split():
            if "(" not in token or ")" not in token: continue
            name = token.split("(")[0]
            try: count = int(token.split("(")[1].split(")")[0])
            except ValueError: count = 0
            if name: rooms.append(name); counts[name] = count
        if rooms:
            self.rooms = rooms; self.room_counts = counts
        if self.current_room not in self.rooms:
            self.rooms.insert(0, self.current_room)

    def _parse_users(self, line: str) -> None:
        rest = line.replace("[servidor] Usuarios em ", "")
        if ":" in rest:
            room, users_str = rest.split(":", 1)
            self.current_room = room.strip() or self.current_room
            self.room_users   = [u for u in users_str.split() if u]

    def _parse_voice(self, line: str) -> None:
        rest = line.replace("[servidor] Voz em ", "")
        if ":" in rest:
            _, users_str = rest.split(":", 1)
            self.voice_users = [u for u in users_str.split() if u]

    def _enter_room(self, room: str) -> None:
        room = room.strip()
        if not room: return
        self.current_room = room
        self.room_users   = []
        self._recv_history = False
        if room not in self.rooms: self.rooms.append(room)
        self._typing_widget.clear_all()
        self._refresh_all()
        QTimer.singleShot(300, self._auto_refresh)

    def _update_from_notice(self, line: str) -> None:
        if not line.startswith("[servidor] "): return
        body = line[len("[servidor] "):]
        my_nick = self.nick_input.text().strip()
        for suffix in (" saiu da sala.", " saiu do chat."):
            if body.endswith(suffix):
                nick = body[:-len(suffix)].strip()
                self.room_users  = [u for u in self.room_users  if u != nick]
                self.voice_users = [u for u in self.voice_users if u != nick]
                self._typing_widget.remove_user(nick)
                return
        if body.endswith(" entrou na sala.") or body.endswith(" entrou no Lobby."):
            suffix = " entrou na sala." if body.endswith(" entrou na sala.") else " entrou no Lobby."
            nick = body[:-len(suffix)].strip()
            if nick and nick not in self.room_users:
                self.room_users.append(nick)
        if body.endswith(" entrou no chat de voz."):
            nick = body[:-len(" entrou no chat de voz.")].strip()
            if nick and nick not in self.voice_users: self.voice_users.append(nick)
        elif body.endswith(" saiu do chat de voz."):
            nick = body[:-len(" saiu do chat de voz.")].strip()
            self.voice_users = [u for u in self.voice_users if u != nick]

    # ── Speaking tracking ──────────────────────────────────────────────────────

    def _mark_speaking_remote(self, nick: str) -> None:
        was_speaking = nick in self.speaking_until
        was_listed = nick in self.voice_users
        self.speaking_until[nick] = time.monotonic() + 0.9
        if not was_listed:
            self.voice_users.append(nick)
        if not was_speaking or not was_listed:
            self._refresh_voice_panel()
            self._refresh_sidebar()

    def _mark_speaking_local(self, flag: bool) -> None:
        nick = self.nick_input.text().strip()
        was_speaking = nick in self.speaking_until
        if flag:
            self.speaking_until[nick] = time.monotonic() + 0.9
        else:
            self.speaking_until.pop(nick, None)
        if flag != was_speaking:
            self._refresh_voice_panel()
            self._refresh_sidebar()

    def _tick_speaking(self) -> None:
        now = time.monotonic()
        expired = [n for n, t in self.speaking_until.items() if t < now]
        for n in expired: self.speaking_until.pop(n, None)
        if expired:
            self._refresh_voice_panel()
            self._refresh_sidebar()

    # ── Connection controls ────────────────────────────────────────────────────

    def _toggle_connection(self) -> None:
        if self.connected:
            self._disconnect()
        else:
            host = self.host_input.text().strip() or DEFAULT_HOST
            nick = self.nick_input.text().strip()
            try: port = int(self.port_input.text().strip() or DEFAULT_PORT)
            except ValueError:
                QMessageBox.warning(self, APP_NAME, "Porta inválida."); return
            if not nick:
                QMessageBox.warning(self, APP_NAME, "Informe um nickname."); return
            self._add_notice(f"Conectando em {host}:{port}...")
            self.transport.connect(host, port, nick[:31])

    def _disconnect(self) -> None:
        if self.connected: self.transport.send_line("/sair")
        self.transport.disconnect()
        self.voice.stop()
        self.connected    = False
        self.voice_enabled = False
        self.current_room = "Lobby"
        self.room_users   = []
        self.voice_users  = []
        self.active_dm    = None
        self._refresh_all()

    def _toggle_voice(self) -> None:
        if not self.connected:
            self._add_notice("Conecte-se antes de ativar a voz."); return
        if self.voice_enabled:
            self.transport.send_line("/voz off")
            self.voice.stop()
            self.voice_enabled = False
            self.voice_users   = []
            self._add_notice("Voz desligada.")
        else:
            self.transport.send_line("/voz on")
            self.voice_enabled = self.voice.start()
            nick = self.nick_input.text().strip()
            if self.voice_enabled and nick not in self.voice_users:
                self.voice_users.append(nick)
        self._refresh_all()

    def _toggle_mute(self) -> None:
        self.muted = not self.muted
        self.voice.set_muted(self.muted)
        self._add_notice("Microfone mutado." if self.muted else "Microfone ativo.")
        self._refresh_voice_bar()

    def _voice_peer(self):
        return (self.host_input.text().strip() or DEFAULT_HOST,
                int(self.port_input.text().strip() or DEFAULT_PORT),
                self.nick_input.text().strip()[:31])

    def _auto_refresh(self) -> None:
        if self.connected:
            self.transport.send_line("/salas")
            self.transport.send_line("/usuarios")

    # ── UI Refresh ─────────────────────────────────────────────────────────────

    def _refresh_all(self) -> None:
        self._refresh_header()
        self._refresh_sidebar()
        self._refresh_messages()
        self._refresh_voice_panel()
        self._refresh_voice_bar()
        self._refresh_composer()

    def _refresh_header(self) -> None:
        if self.active_dm:
            self._room_header.setVisible(False)
            self._dm_header.setVisible(True)
            partner = self.active_dm
            self._dm_hdr_avatar.setText(partner[:1].upper())
            self._dm_hdr_title.setText(partner)
        else:
            self._dm_header.setVisible(False)
            self._room_header.setVisible(True)
            self._hdr_title.setText(self.current_room)
            if self.connected:
                host = self.host_input.text().strip()
                port = self.port_input.text().strip() or str(DEFAULT_PORT)
                self._hdr_sub.setText(f"Conectado em {host}:{port}")
            else:
                self._hdr_sub.setText("Aguardando conexão")
            n = max(len(self.room_users), 1 if self.connected else 0)
            self._hdr_users.setText(f"👥 {n}")
            self._hdr_leave_btn.setVisible(
                self.current_room != "Lobby" and self.connected)
            self._hdr_stats_btn.setVisible(self.connected)

    def _refresh_sidebar(self) -> None:
        nick = self.nick_input.text().strip()
        # Connection dot
        if self.connected:
            self._conn_dot.setStyleSheet(f"color: {C_GREEN}; font-size: 10px;")
        elif self.connection_state == "connecting":
            self._conn_dot.setStyleSheet("color: #ff9f0a; font-size: 10px;")
        else:
            self._conn_dot.setStyleSheet(f"color: {C_SECONDARY}; font-size: 10px;")

        # Clear tree
        while self._tree_layout.count() > 1:  # keep stretch
            item = self._tree_layout.takeAt(0)
            if item.widget(): item.widget().deleteLater()

        # Server label
        host = self.host_input.text().strip() or DEFAULT_HOST
        srv_row = QHBoxLayout()
        srv_lbl = QLabel(f"▤  {host}" if self.connected else "Desconectado")
        srv_lbl.setStyleSheet(f"color: {C_TEXT_DIM}; font-size: 11px; font-weight: 700; background: transparent; padding: 4px 12px;")
        srv_row.addWidget(srv_lbl)
        srv_row.addStretch()
        if self.connected:
            refresh_btn = QPushButton("↻")
            refresh_btn.setFixedSize(26, 22)
            refresh_btn.setStyleSheet(f"background: transparent; border: 0; color: {C_TEXT_DIM}; font-size: 12px;")
            refresh_btn.clicked.connect(self._auto_refresh)
            srv_row.addWidget(refresh_btn)
        srv_frame = QFrame()
        srv_frame.setLayout(srv_row)
        self._tree_layout.insertWidget(0, srv_frame)

        # Channel rows
        idx = 1
        for room in self.rooms:
            is_cur = (room == self.current_room and self.active_dm is None)
            row_widget = ChannelRowWidget(room, self.room_counts.get(room, 0), is_cur)
            row_widget.mousePressEvent = lambda e, r=room: self._on_room_click(r)

            if is_cur and self.room_users:
                speaking = {n for n in self.speaking_until}
                row_widget.add_users(self.room_users, nick, speaking,
                                     on_open_dm=self.open_dm)
            self._tree_layout.insertWidget(idx, row_widget)
            idx += 1

        # Create channel button
        if self.connected:
            self._tree_layout.insertWidget(idx, self._build_create_channel_row())
            idx += 1

        # DM section
        if self.dm_convs:
            dm_lbl = QLabel("MENSAGENS DIRETAS")
            dm_lbl.setObjectName("sectionLabel")
            dm_lbl.setContentsMargins(12, 10, 0, 3)
            self._tree_layout.insertWidget(idx, dm_lbl)
            idx += 1
            for partner in sorted(self.dm_convs.keys()):
                is_active  = (self.active_dm == partner)
                has_unread = (partner in self.unread_dms)
                dm_row = DMSidebarRow(partner, has_unread, is_active,
                                      on_click=lambda p=partner: self.open_dm(p))
                self._tree_layout.insertWidget(idx, dm_row)
                idx += 1

    def _refresh_messages(self) -> None:
        # Clear
        while self._msg_layout.count() > 1:
            item = self._msg_layout.takeAt(0)
            if item.widget(): item.widget().deleteLater()

        my_nick = self.nick_input.text().strip()

        if self.active_dm:
            msgs = self.dm_convs.get(self.active_dm, [])
        else:
            msgs = self._get_room_msgs(self.current_room)

        if not msgs:
            if self.active_dm:
                title = self.active_dm
                subtitle = "Nenhuma mensagem ainda.\nSeja o primeiro a dizer oi!"
                badge = self.active_dm[:1]
                accent = C_PURPLE
            else:
                title = f"Canal {self.current_room}" if self.connected else "Desconectado"
                subtitle = ("Nenhuma mensagem ainda. Diga oi!"
                            if self.connected else
                            "Conecte-se ao servidor para começar.")
                badge = "⌁"
                accent = C_ACCENT
            w = EmptyStateWidget(title, subtitle, badge, accent)
            self._msg_layout.insertWidget(self._msg_layout.count() - 1, w)
        else:
            for msg in msgs:
                w = MessageRow(msg, my_nick)
                self._msg_layout.insertWidget(self._msg_layout.count() - 1, w)

        self._schedule_scroll_bottom()

    def _add_msg_widget(self, msg: Message) -> None:
        if self.active_dm:
            return  # DM messages are refreshed via _refresh_messages
        my_nick = self.nick_input.text().strip()
        w = MessageRow(msg, my_nick)
        self._msg_layout.insertWidget(self._msg_layout.count() - 1, w)
        self._schedule_scroll_bottom()

    def _schedule_scroll_bottom(self) -> None:
        self._scroll_pending = True
        for delay in (0, 20, 80):
            QTimer.singleShot(delay, self._scroll_bottom)

    def _scroll_bottom(self) -> None:
        self._msg_content.adjustSize()
        sb = self._msg_scroll.verticalScrollBar()
        sb.setValue(sb.maximum())
        self._scroll_pending = False

    def _refresh_voice_panel(self) -> None:
        visible = self.voice_enabled
        self._voice_panel.setVisible(visible and self.active_dm is None)
        if not visible: return
        # Clear cards
        while self._vp_layout.count() > 1:
            item = self._vp_layout.takeAt(0)
            if item.widget(): item.widget().deleteLater()
        for user in self.voice_users:
            speaking = user in self.speaking_until
            card = VoiceParticipantCard(
                nick=user,
                is_me=(user == self.nick_input.text().strip()),
                is_speaking=speaking
            )
            self._vp_layout.insertWidget(self._vp_layout.count() - 1, card)

    def _refresh_voice_bar(self) -> None:
        nick = self.nick_input.text().strip() or "—"
        self._bar_nick.setText(nick)
        self._bar_avatar.setText(nick[:1].upper())
        if self.voice_enabled:
            self._bar_avatar.setStyleSheet(
                f"background: {C_ACCENT}; border-radius: 15px; font-size: 11px; font-weight: 800; color: white;")
            self._bar_state.setText("Mutado" if self.muted else "Voz ativa")
        elif self.connected:
            self._bar_avatar.setStyleSheet(
                f"background: {C_SECONDARY}77; border-radius: 15px; font-size: 11px; font-weight: 800; color: white;")
            self._bar_state.setText("Conectado")
        else:
            self._bar_avatar.setStyleSheet(
                f"background: {C_SECONDARY}44; border-radius: 15px; font-size: 11px; font-weight: 800; color: white;")
            self._bar_state.setText("Desconectado")
        self._mute_btn.setText("🔇" if self.muted else "🎙")
        self._voice_btn.setText("◉" if not self.voice_enabled else "●")
        self._mute_btn.setEnabled(self.connected)
        self._voice_btn.setEnabled(self.connected)
        self._disc_btn.setEnabled(self.connected)

    def _refresh_composer(self) -> None:
        if self.active_dm:
            self._composer_icon.setText("🔒")
            self.msg_input.setPlaceholderText(f"Mensagem para {self.active_dm}...")
            self._send_btn.setObjectName("sendBtnDM")
            self.msg_input.setStyleSheet("""
                QLineEdit {
                    background: rgba(191,90,242,0.12);
                    border: 1px solid rgba(191,90,242,0.35);
                    border-radius: 20px;
                    padding: 7px 14px;
                    font-size: 13px;
                }
                QLineEdit:focus { border-color: #BF5AF2; }
            """)
        else:
            self._composer_icon.setText("💬")
            self.msg_input.setPlaceholderText("Mensagem ou comando (/ajuda)")
            self._send_btn.setObjectName("sendBtn")
            self.msg_input.setStyleSheet("""
                QLineEdit {
                    background: rgba(0,0,0,0.2);
                    border: 1px solid rgba(255,255,255,0.09);
                    border-radius: 20px;
                    padding: 7px 14px;
                    font-size: 13px;
                }
                QLineEdit:focus { border-color: #0A84FF; }
            """)
        # Reapply stylesheet to update objectName-based styling
        self._send_btn.style().unpolish(self._send_btn)
        self._send_btn.style().polish(self._send_btn)

    def _on_room_click(self, room: str) -> None:
        if self.active_dm is not None:
            self.active_dm = None
        if room != self.current_room and self.connected:
            self.transport.send_line(f"/entrar {room}")
        elif self.active_dm is None:
            self._refresh_all()

    def _build_create_channel_row(self) -> QFrame:
        frame = QFrame()
        vl = QVBoxLayout(frame)
        vl.setContentsMargins(0, 4, 0, 0)
        vl.setSpacing(6)

        btn = QPushButton("+  Criar canal")
        btn.setStyleSheet(f"""
            background: transparent;
            border: 0;
            color: {C_TEXT_DIM};
            font-size: 12px;
            text-align: left;
            padding: 6px 9px;
        """)
        btn.clicked.connect(self._toggle_create_channel)
        vl.addWidget(btn)

        if self._create_channel_expanded:
            row = QHBoxLayout(); row.setContentsMargins(24, 0, 6, 0); row.setSpacing(6)
            field = QLineEdit()
            field.setPlaceholderText("Nome do canal")
            field.returnPressed.connect(lambda f=field: self._submit_create_channel(f.text()))
            row.addWidget(field, 1)

            add_btn = QPushButton("+")
            add_btn.setFixedSize(26, 26)
            add_btn.setObjectName("primary")
            add_btn.clicked.connect(lambda _=False, f=field: self._submit_create_channel(f.text()))
            row.addWidget(add_btn)
            vl.addLayout(row)
            QTimer.singleShot(0, field.setFocus)

        return frame

    def _toggle_create_channel(self) -> None:
        self._create_channel_expanded = not self._create_channel_expanded
        self._refresh_sidebar()

    def _submit_create_channel(self, name: str) -> None:
        room = name.strip()
        if not room:
            return
        self.transport.send_line(f"/criar {room}")
        self._create_channel_expanded = False
        self._refresh_sidebar()

    def _notify(self, title: str, body: str) -> None:
        QApplication.alert(self, 0)
        if self._tray and self._tray.isVisible():
            self._tray.showMessage(title, body)

    def report_error(self, title: str, exc: BaseException) -> None:
        text = "".join(traceback.format_exception(type(exc), exc, exc.__traceback__))
        try: LOG_PATH.write_text(text, encoding="utf-8")
        except OSError: pass
        QMessageBox.critical(self, title, f"Erro inesperado.\nDetalhes em:\n{LOG_PATH}")

    def closeEvent(self, event) -> None:
        self.transport.disconnect(notify=False)
        self.voice.stop()
        event.accept()


# ── Entry point ───────────────────────────────────────────────────────────────

def main() -> int:
    def handle_exception(exc_type, exc, tb) -> None:
        text = "".join(traceback.format_exception(exc_type, exc, tb))
        try: LOG_PATH.write_text(text, encoding="utf-8")
        except OSError: pass

    sys.excepthook = handle_exception
    app = QApplication(sys.argv)
    app.setApplicationName(APP_NAME)
    app.setStyleSheet(QSS)
    window = KelpsChatWindow()
    window.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
