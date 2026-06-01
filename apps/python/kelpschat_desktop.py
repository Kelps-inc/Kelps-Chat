#!/usr/bin/env python3
"""KelpsChat Desktop: cliente Python/Qt para Windows e Linux."""

from __future__ import annotations

import math
import os
import queue
import socket
import struct
import sys
import threading
import time
import traceback
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Optional

from PySide6.QtCore import QObject, Qt, QTimer, Signal
from PySide6.QtGui import QIcon, QPixmap
from PySide6.QtWidgets import (
    QApplication,
    QDialog,
    QFrame,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QListWidgetItem,
    QMainWindow,
    QMessageBox,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QVBoxLayout,
    QWidget,
)


APP_NAME = "KelpsChat"
LOG_PATH = Path.home() / "KelpsChat.log"
DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 5555
MAX_NICK = 32
VOICE_MAGIC = "KCVOICE"
VOICE_SAMPLE_RATE = 16_000
VOICE_BLOCK_FRAMES = 320
VOICE_PACKET_BYTES = VOICE_BLOCK_FRAMES * 2
VOICE_RMS_THRESHOLD = 380


try:
    import sounddevice as sd  # type: ignore
except Exception:  # pragma: no cover - optional runtime dependency
    sd = None


COMMANDS = [
    ("/ajuda", "Mostra os comandos do servidor"),
    ("/salas", "Lista salas e quantidade de usuarios"),
    ("/criar <nome>", "Cria uma sala e entra nela"),
    ("/entrar <nome>", "Entra em uma sala existente"),
    ("/msg <nick> <texto>", "Envia mensagem privada"),
    ("/sair-sala", "Volta para o Lobby"),
    ("/usuarios", "Lista usuarios da sala atual"),
    ("/onde", "Mostra a sala atual"),
    ("/stats", "Exibe metricas do servidor"),
    ("/kick <nick>", "Remove usuario da sala (admin)"),
    ("/voz on", "Ativa registro UDP de voz"),
    ("/voz off", "Sai da voz"),
    ("/voz usuarios", "Lista usuarios em voz"),
    ("/sair", "Encerra a conexao"),
]


QSS = """
* {
    font-family: "Segoe UI", "Inter", "Noto Sans", sans-serif;
    color: #f5f6f8;
    font-size: 13px;
}
QMainWindow, QWidget#root {
    background: #191a1d;
}
QFrame#appShell {
    background: #1b1c1f;
}
QFrame#sidebar {
    background: #18191c;
    border-right: 1px solid #2e3035;
}
QWidget#chatPanel {
    background: #1c1c1d;
}
QFrame#channelHeader {
    background: #1c1c1d;
    border-bottom: 1px solid #26282d;
}
QFrame#voiceBar {
    background: #20262f;
    border-bottom: 1px solid #26282d;
}
QFrame#composer {
    background: #1c1c1d;
    border-top: 1px solid #2a2c31;
}
QLineEdit {
    background: #242529;
    border: 1px solid #36383f;
    border-radius: 15px;
    padding: 7px 11px;
    selection-background-color: #2478ff;
}
QPushButton {
    background: #2b2d32;
    border: 0;
    border-radius: 7px;
    padding: 7px 9px;
}
QPushButton:hover {
    background: #363943;
}
QPushButton#primary {
    background: #0b65d8;
    color: #ffffff;
    font-weight: 700;
}
QPushButton#primary:hover {
    background: #1977f3;
}
QPushButton#danger {
    background: #f04444;
    color: #ffffff;
    font-weight: 700;
}
QListWidget {
    background: transparent;
    border: 0;
    outline: 0;
}
QListWidget::item {
    color: #c3c8d0;
    padding: 8px 10px;
    border-radius: 7px;
    font-weight: 750;
}
QListWidget::item:selected {
    background: #17365f;
    color: #ffffff;
}
QScrollArea {
    border: 0;
    background: #1c1c1d;
}
QScrollBar:vertical {
    background: #1c1c1d;
    width: 12px;
}
QScrollBar::handle:vertical {
    background: #8c8f95;
    border-radius: 6px;
    min-height: 42px;
}
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
    height: 0;
}
"""


@dataclass
class Message:
    text: str
    is_notice: bool = False
    is_local: bool = False
    is_private: bool = False
    sender: str = ""
    target: str = ""
    room: str = ""


def resource_path(*parts: str) -> Path:
    base = getattr(sys, "_MEIPASS", None)
    if base:
        return Path(base, *parts)
    return Path(__file__).resolve().parents[2].joinpath(*parts)


def parse_chat_line(line: str) -> Message:
    if line.startswith("[privado]"):
        rest = line.replace("[privado]", "", 1).strip()
        if ":" in rest:
            route, body = rest.split(":", 1)
            if "->" in route:
                sender, target = route.split("->", 1)
                return Message(
                    text=body.strip(),
                    is_private=True,
                    sender=sender.strip(),
                    target=target.strip(),
                )
        return Message(text=rest, is_private=True)
    if line.startswith("[servidor]"):
        return Message(text=line.replace("[servidor]", "", 1).strip(), is_notice=True)
    if line.startswith("[") and "]" in line:
        close = line.find("]")
        room = line[1:close]
        rest = line[close + 1 :].strip()
        if ":" in rest:
            sender, body = rest.split(":", 1)
            return Message(text=body.strip(), sender=sender.strip(), room=room)
    return Message(text=line)


def rms_int16(payload: bytes) -> float:
    if len(payload) < 2:
        return 0.0
    count = len(payload) // 2
    values = struct.unpack("<" + "h" * count, payload[: count * 2])
    return math.sqrt(sum(sample * sample for sample in values) / count)


class ChatTransport:
    def __init__(
        self,
        on_line: Callable[[str], None],
        on_state: Callable[[str], None],
        on_error: Callable[[str], None],
    ) -> None:
        self.on_line = on_line
        self.on_state = on_state
        self.on_error = on_error
        self.host = DEFAULT_HOST
        self.port = DEFAULT_PORT
        self.nickname = ""
        self._sock: Optional[socket.socket] = None
        self._running = threading.Event()
        self._send_lock = threading.Lock()

    def connect(self, host: str, port: int, nickname: str) -> None:
        self.disconnect(notify=False)
        self.host = host
        self.port = port
        self.nickname = nickname
        self._running.set()
        self.on_state("connecting")
        threading.Thread(target=self._connect_worker, daemon=True).start()

    def _connect_worker(self) -> None:
        try:
            sock = socket.create_connection((self.host, self.port), timeout=7)
            sock.settimeout(0.5)
            self._sock = sock
            self.on_state("connected")
            self.send_line(self.nickname)
            self._read_loop()
        except OSError as exc:
            self._running.clear()
            self._sock = None
            self.on_state("disconnected")
            self.on_error(f"Nao foi possivel conectar: {exc}")

    def _read_loop(self) -> None:
        buffer = b""
        while self._running.is_set():
            try:
                chunk = self._sock.recv(4096) if self._sock else b""
            except socket.timeout:
                continue
            except OSError as exc:
                if self._running.is_set():
                    self.on_error(f"Conexao encerrada: {exc}")
                break
            if not chunk:
                if self._running.is_set():
                    self.on_error("Conexao encerrada pelo servidor.")
                break
            buffer += chunk
            while b"\n" in buffer:
                raw, buffer = buffer.split(b"\n", 1)
                line = raw.decode("utf-8", errors="replace").strip()
                if line and line != "Digite seu nickname:":
                    self.on_line(line)
        self._running.clear()
        self._close_socket()
        self.on_state("disconnected")

    def send_line(self, line: str) -> bool:
        sock = self._sock
        if not sock:
            return False
        try:
            with self._send_lock:
                sock.sendall((line.rstrip("\n") + "\n").encode("utf-8"))
            return True
        except OSError as exc:
            self.on_error(f"Falha ao enviar: {exc}")
            self.disconnect()
            return False

    def disconnect(self, notify: bool = True) -> None:
        self._running.clear()
        self._close_socket()
        if notify:
            self.on_state("disconnected")

    def _close_socket(self) -> None:
        sock = self._sock
        self._sock = None
        if sock:
            try:
                sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            try:
                sock.close()
            except OSError:
                pass


class VoiceTransport:
    def __init__(
        self,
        get_peer: Callable[[], tuple[str, int, str]],
        on_notice: Callable[[str], None],
        on_remote_speaking: Callable[[str], None],
        on_local_speaking: Callable[[bool], None],
    ) -> None:
        self.get_peer = get_peer
        self.on_notice = on_notice
        self.on_remote_speaking = on_remote_speaking
        self.on_local_speaking = on_local_speaking
        self._sock: Optional[socket.socket] = None
        self._running = threading.Event()
        self._input_stream = None
        self._output_stream = None
        self._playback_queue: queue.Queue[bytes] = queue.Queue(maxsize=80)
        self._muted = False
        self._last_local_state = False
        self._last_local_change = 0.0

    @property
    def active(self) -> bool:
        return self._running.is_set()

    @property
    def available(self) -> bool:
        return sd is not None

    def set_muted(self, muted: bool) -> None:
        self._muted = muted
        if muted:
            self.on_local_speaking(False)

    def start(self) -> bool:
        if self.active:
            return True
        if sd is None:
            self.on_notice("Modulo de voz indisponivel. Instale: pip install sounddevice")
            return False
        host, port, nick = self.get_peer()
        try:
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.connect((host, port))
            sock.settimeout(0.4)
            sock.sendall(f"{VOICE_MAGIC} {nick}".encode("utf-8"))
            self._sock = sock
            self._running.set()
            threading.Thread(target=self._receive_loop, daemon=True).start()
            self._start_audio_streams()
            self.on_notice("Voz ativada.")
            return True
        except Exception as exc:
            self.stop()
            self.on_notice(f"Nao foi possivel iniciar a voz: {exc}")
            return False

    def stop(self) -> None:
        self._running.clear()
        for attr in ("_input_stream", "_output_stream"):
            stream = getattr(self, attr)
            if stream is not None:
                try:
                    stream.stop()
                    stream.close()
                except Exception:
                    pass
                setattr(self, attr, None)
        sock = self._sock
        self._sock = None
        if sock:
            try:
                sock.close()
            except OSError:
                pass
        self.on_local_speaking(False)

    def _start_audio_streams(self) -> None:
        assert sd is not None

        def input_callback(indata, frames, _time_info, status) -> None:
            if status or self._muted or not self._running.is_set():
                self._update_local_speaking(False)
                return
            payload = bytes(indata)
            speaking = rms_int16(payload) >= VOICE_RMS_THRESHOLD
            self._update_local_speaking(speaking)
            if speaking and self._sock:
                try:
                    self._sock.sendall(payload[:VOICE_PACKET_BYTES])
                except OSError:
                    pass

        def output_callback(outdata, frames, _time_info, _status) -> None:
            needed = frames * 2
            chunks = bytearray()
            while len(chunks) < needed:
                try:
                    chunks.extend(self._playback_queue.get_nowait())
                except queue.Empty:
                    break
            if len(chunks) < needed:
                chunks.extend(b"\x00" * (needed - len(chunks)))
            outdata[:] = bytes(chunks[:needed])

        self._output_stream = sd.RawOutputStream(
            samplerate=VOICE_SAMPLE_RATE,
            channels=1,
            dtype="int16",
            blocksize=VOICE_BLOCK_FRAMES,
            callback=output_callback,
        )
        self._input_stream = sd.RawInputStream(
            samplerate=VOICE_SAMPLE_RATE,
            channels=1,
            dtype="int16",
            blocksize=VOICE_BLOCK_FRAMES,
            callback=input_callback,
        )
        self._output_stream.start()
        self._input_stream.start()

    def _update_local_speaking(self, speaking: bool) -> None:
        now = time.monotonic()
        if speaking != self._last_local_state and now - self._last_local_change > 0.18:
            self._last_local_state = speaking
            self._last_local_change = now
            self.on_local_speaking(speaking)

    def _receive_loop(self) -> None:
        while self._running.is_set():
            try:
                packet = self._sock.recv(1500) if self._sock else b""
            except socket.timeout:
                continue
            except OSError:
                break
            if len(packet) <= MAX_NICK:
                continue
            nick = packet[:MAX_NICK].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
            audio = packet[MAX_NICK:]
            if nick:
                self.on_remote_speaking(nick)
            try:
                self._playback_queue.put_nowait(audio)
            except queue.Full:
                try:
                    self._playback_queue.get_nowait()
                    self._playback_queue.put_nowait(audio)
                except queue.Empty:
                    pass


class Bridge(QObject):
    line = Signal(str)
    state = Signal(str)
    notice = Signal(str)
    speaking = Signal(str)
    local_speaking = Signal(bool)


class MessageRow(QFrame):
    def __init__(self, msg: Message, my_nick: str) -> None:
        super().__init__()
        self.setObjectName("messageRow")
        mine = msg.is_local or bool(msg.sender and msg.sender == my_nick)
        layout = QHBoxLayout(self)
        layout.setContentsMargins(18, 6, 18, 6)
        layout.setSpacing(10)
        if msg.is_notice:
            notice = QLabel(f"ⓘ {msg.text}")
            notice.setStyleSheet("color: #b4bac3; font-weight: 700; font-size: 13px;")
            notice.setWordWrap(True)
            notice.setTextInteractionFlags(Qt.TextSelectableByMouse)
            layout.addWidget(notice)
            return

        sender = "Voce" if mine else (msg.sender or "Mensagem")
        avatar = QLabel((sender[:1] or "?").upper())
        avatar.setFixedSize(34, 34)
        avatar.setAlignment(Qt.AlignCenter)
        if msg.is_private:
            avatar_bg = "#7c3aed" if mine else "#5b4b8a"
        else:
            avatar_bg = "#146fe8" if mine else "#44474e"
        avatar.setStyleSheet(
            f"background: {avatar_bg}; border-radius: 17px; font-weight: 900; font-size: 13px;"
        )

        cluster = QVBoxLayout()
        cluster.setSpacing(2)
        cluster.setContentsMargins(0, 0, 0, 0)
        if msg.is_private:
            label = f"Privado para {msg.target}" if mine and msg.target else f"Privado de {sender}"
            meta = QLabel(label)
            meta.setStyleSheet("color: #d8c7ff; font-size: 12px; font-weight: 900;")
            cluster.addWidget(meta, 0, Qt.AlignRight if mine else Qt.AlignLeft)
        elif not mine:
            meta = QLabel(sender)
            meta.setStyleSheet("color: #b2b8c2; font-size: 12px; font-weight: 900;")
            cluster.addWidget(meta)

        bubble = QFrame()
        bubble.setSizePolicy(QSizePolicy.Maximum, QSizePolicy.Preferred)
        if msg.is_private:
            bubble_bg = "#6d28d9" if mine else "#3b315f"
            border = "1px solid #9f7aea"
        else:
            bubble_bg = "#0b65d8" if mine else "#303136"
            border = "0"
        bubble.setStyleSheet(f"QFrame {{ background: {bubble_bg}; border: {border}; border-radius: 14px; }}")
        bubble_layout = QVBoxLayout(bubble)
        bubble_layout.setContentsMargins(13, 7, 13, 8)
        text_label = QLabel(msg.text)
        text_label.setWordWrap(True)
        text_label.setTextInteractionFlags(Qt.TextSelectableByMouse)
        text_label.setStyleSheet("font-weight: 700; font-size: 13px;")
        bubble_layout.addWidget(text_label)
        cluster.addWidget(bubble, 0, Qt.AlignRight if mine else Qt.AlignLeft)

        if mine:
            layout.addStretch(1)
            layout.addLayout(cluster)
            layout.addWidget(avatar, 0, Qt.AlignTop)
        else:
            layout.addWidget(avatar, 0, Qt.AlignTop)
            layout.addLayout(cluster)
            layout.addStretch(1)


class KelpsChatWindow(QMainWindow):
    def __init__(self) -> None:
        super().__init__()
        self.setWindowTitle(APP_NAME)
        self.resize(1180, 720)
        self.setMinimumSize(920, 560)

        icon_path = resource_path("apps", "macos", "KelpsChatMac", "Resources", "Assets", "KelpsChatIcon.png")
        if icon_path.exists():
            self.setWindowIcon(QIcon(str(icon_path)))

        self.rooms = ["Lobby"]
        self.room_counts = {"Lobby": 0}
        self.current_room = "Lobby"
        self.current_users: list[str] = []
        self.voice_users: list[str] = []
        self.speaking_until: dict[str, float] = {}
        self.connected = False
        self.voice_enabled = False
        self.muted = False

        self.bridge = Bridge()
        self.bridge.line.connect(self.handle_line)
        self.bridge.state.connect(self.handle_state)
        self.bridge.notice.connect(self.add_notice)
        self.bridge.speaking.connect(self.mark_speaking)
        self.bridge.local_speaking.connect(lambda flag: self.mark_speaking(self.nick_input.text().strip(), flag))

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

        self._build_ui()
        self._refresh_all()

        self.speaking_timer = QTimer(self)
        self.speaking_timer.timeout.connect(self._tick_speaking)
        self.speaking_timer.start(400)

    def report_error(self, title: str, exc: BaseException) -> None:
        text = "".join(traceback.format_exception(type(exc), exc, exc.__traceback__))
        try:
            LOG_PATH.write_text(text, encoding="utf-8")
        except OSError:
            pass
        QMessageBox.critical(
            self,
            title,
            f"Ocorreu um erro inesperado.\n\nDetalhes salvos em:\n{LOG_PATH}",
        )

    def _build_ui(self) -> None:
        root = QWidget()
        root.setObjectName("root")
        self.setCentralWidget(root)
        root_layout = QVBoxLayout(root)
        root_layout.setContentsMargins(0, 0, 0, 0)
        root_layout.setSpacing(0)

        shell = QFrame()
        shell.setObjectName("appShell")
        main = QHBoxLayout(shell)
        main.setContentsMargins(0, 0, 0, 0)
        main.setSpacing(0)
        root_layout.addWidget(shell, 1)

        sidebar = QFrame()
        sidebar.setObjectName("sidebar")
        sidebar.setFixedWidth(252)
        side = QVBoxLayout(sidebar)
        side.setContentsMargins(10, 12, 10, 10)
        side.setSpacing(9)
        main.addWidget(sidebar)

        head = QHBoxLayout()
        logo = QLabel("K")
        logo.setFixedSize(42, 42)
        logo.setAlignment(Qt.AlignCenter)
        logo.setStyleSheet("background: #0b0e13; border: 1px solid #3b4758; border-radius: 10px; font-size: 20px; font-weight: 900;")
        icon_path = resource_path("apps", "macos", "KelpsChatMac", "Resources", "Assets", "KelpsChatIcon.png")
        if icon_path.exists():
            pixmap = QPixmap(str(icon_path)).scaled(42, 42, Qt.KeepAspectRatio, Qt.SmoothTransformation)
            logo.setPixmap(pixmap)
        head.addWidget(logo)
        title_box = QVBoxLayout()
        title_box.setSpacing(0)
        title = QLabel(APP_NAME)
        title.setStyleSheet("font-weight: 900; font-size: 14px; color: #ffffff;")
        self.status_label = QLabel("Voice Rooms")
        self.status_label.setStyleSheet("color: #a8afb9; font-size: 11px; font-weight: 750;")
        title_box.addWidget(title)
        title_box.addWidget(self.status_label)
        head.addLayout(title_box, 1)
        self.status_dot = QLabel("●")
        self.status_dot.setAlignment(Qt.AlignCenter)
        self.status_dot.setStyleSheet("font-size: 18px;")
        head.addWidget(self.status_dot)
        side.addLayout(head)

        self.connection_panel = QFrame()
        connection = QVBoxLayout(self.connection_panel)
        connection.setContentsMargins(0, 4, 0, 4)
        connection.setSpacing(6)
        self.host_input = QLineEdit(DEFAULT_HOST)
        self.port_input = QLineEdit(str(DEFAULT_PORT))
        self.nick_input = QLineEdit(os.environ.get("USERNAME") or "Kelps")
        self.host_input.setPlaceholderText("Servidor")
        self.port_input.setPlaceholderText("Porta")
        self.nick_input.setPlaceholderText("Nickname")
        connection.addWidget(self.host_input)
        port_nick = QHBoxLayout()
        port_nick.addWidget(self.port_input, 0)
        port_nick.addWidget(self.nick_input, 1)
        connection.addLayout(port_nick)
        self.connect_btn = QPushButton("Conectar")
        self.connect_btn.setObjectName("primary")
        self.connect_btn.clicked.connect(self.toggle_connection)
        connection.addWidget(self.connect_btn)
        side.addWidget(self.connection_panel)

        server_row = QHBoxLayout()
        self.server_label = QLabel("▤  127.0.0.1")
        self.server_label.setStyleSheet("color: #c2c7cf; font-size: 12px; font-weight: 850;")
        server_row.addWidget(self.server_label)
        server_row.addStretch()
        refresh_btn = QPushButton("↻")
        refresh_btn.setFixedSize(30, 28)
        refresh_btn.clicked.connect(self.refresh_lists)
        server_row.addWidget(refresh_btn)
        side.addLayout(server_row)

        self.room_list = QListWidget()
        self.room_list.itemClicked.connect(lambda item: self.join_room(item.data(Qt.UserRole)))
        side.addWidget(self.room_list, 1)

        create_btn = QPushButton("+  Criar canal")
        create_btn.setStyleSheet("text-align: left; color: #c8cdd5; font-weight: 850; background: transparent; padding: 9px 8px;")
        create_btn.clicked.connect(self.create_room_dialog)
        side.addWidget(create_btn)

        user_bar = QFrame()
        user_bar.setStyleSheet("background: #1d1f23; border-top: 1px solid #2b2d33;")
        user_layout = QHBoxLayout(user_bar)
        user_layout.setContentsMargins(0, 8, 0, 0)
        self.profile_btn = QPushButton("D")
        self.profile_btn.setFixedSize(36, 36)
        self.profile_btn.setStyleSheet("background: #0b65d8; border-radius: 18px; font-weight: 900; font-size: 13px;")
        self.profile_btn.clicked.connect(self.show_profile)
        user_layout.addWidget(self.profile_btn)
        profile_text = QVBoxLayout()
        profile_text.setSpacing(0)
        self.profile_name = QLabel("Kelps")
        self.profile_name.setStyleSheet("font-weight: 900; font-size: 13px; color: #ffffff;")
        self.profile_state = QLabel("Desconectado")
        self.profile_state.setStyleSheet("color: #b1b7c1; font-size: 11px; font-weight: 700;")
        profile_text.addWidget(self.profile_name)
        profile_text.addWidget(self.profile_state)
        user_layout.addLayout(profile_text, 1)
        self.mute_btn = QPushButton("◼")
        self.mute_btn.setFixedSize(32, 30)
        self.mute_btn.clicked.connect(self.toggle_mute)
        self.voice_btn = QPushButton("◉")
        self.voice_btn.setFixedSize(32, 30)
        self.voice_btn.clicked.connect(self.toggle_voice)
        self.disconnect_btn = QPushButton("↪")
        self.disconnect_btn.setFixedSize(32, 30)
        self.disconnect_btn.clicked.connect(self.disconnect)
        user_layout.addWidget(self.mute_btn)
        user_layout.addWidget(self.voice_btn)
        user_layout.addWidget(self.disconnect_btn)
        side.addWidget(user_bar)

        chat_panel = QWidget()
        chat_panel.setObjectName("chatPanel")
        chat = QVBoxLayout(chat_panel)
        chat.setContentsMargins(0, 0, 0, 0)
        chat.setSpacing(0)
        main.addWidget(chat_panel, 1)

        top_bar = QFrame()
        top_bar.setObjectName("channelHeader")
        top_bar.setFixedHeight(60)
        top_layout = QHBoxLayout(top_bar)
        top_layout.setContentsMargins(18, 0, 22, 0)
        speaker = QLabel("▮")
        speaker.setStyleSheet("color: #1782ff; font-size: 22px; font-weight: 900;")
        top_layout.addWidget(speaker)
        header_text = QVBoxLayout()
        header_text.setSpacing(0)
        self.room_title = QLabel("Lobby")
        self.room_title.setStyleSheet("font-size: 17px; font-weight: 900; color: #ffffff;")
        self.room_subtitle = QLabel("Aguardando conexao")
        self.room_subtitle.setStyleSheet("color: #b0b6c0; font-size: 12px; font-weight: 750;")
        header_text.addWidget(self.room_title)
        header_text.addWidget(self.room_subtitle)
        self.member_label = QLabel("0 usuarios")
        self.member_label.setStyleSheet("background: #2f3137; color: #d0d5de; border-radius: 14px; padding: 6px 12px; font-weight: 900;")
        top_layout.addLayout(header_text)
        top_layout.addStretch()
        top_layout.addWidget(QLabel("▥"))
        top_layout.addWidget(self.member_label)
        chat.addWidget(top_bar)

        self.voice_bar = QFrame()
        self.voice_bar.setObjectName("voiceBar")
        self.voice_bar.setFixedHeight(126)
        self.voice_layout = QHBoxLayout(self.voice_bar)
        self.voice_layout.setContentsMargins(18, 10, 18, 10)
        self.voice_layout.setSpacing(16)
        chat.addWidget(self.voice_bar)

        self.scroll = QScrollArea()
        self.scroll.setWidgetResizable(True)
        self.messages_widget = QWidget()
        self.messages_widget.setStyleSheet("background: #1b1b1c;")
        self.messages_layout = QVBoxLayout(self.messages_widget)
        self.messages_layout.setContentsMargins(0, 20, 10, 20)
        self.messages_layout.setSpacing(10)
        self.messages_layout.addStretch()
        self.scroll.setWidget(self.messages_widget)
        chat.addWidget(self.scroll, 1)

        composer = QFrame()
        composer.setObjectName("composer")
        composer.setFixedHeight(60)
        comp = QHBoxLayout(composer)
        comp.setContentsMargins(14, 9, 14, 9)
        comp.setSpacing(10)
        commands_btn = QPushButton("/")
        commands_btn.setFixedSize(40, 36)
        commands_btn.clicked.connect(self.show_commands)
        self.message_input = QLineEdit()
        self.message_input.setPlaceholderText("Mensagem ou comando (/ajuda para ver comandos)")
        self.message_input.returnPressed.connect(self.send_input)
        send_btn = QPushButton("➤")
        send_btn.setObjectName("primary")
        send_btn.setFixedSize(52, 38)
        send_btn.clicked.connect(self.send_input)
        comp.addWidget(commands_btn)
        comp.addWidget(self.message_input, 1)
        comp.addWidget(send_btn)
        chat.addWidget(composer)

    def toggle_connection(self) -> None:
        try:
            if self.connected:
                self.disconnect()
                return
            host = self.host_input.text().strip() or DEFAULT_HOST
            nick = self.nick_input.text().strip()
            try:
                port = int(self.port_input.text().strip() or DEFAULT_PORT)
            except ValueError:
                QMessageBox.warning(self, APP_NAME, "Porta invalida.")
                return
            if not nick:
                QMessageBox.warning(self, APP_NAME, "Informe um nickname.")
                return
            self.add_notice(f"Conectando em {host}:{port}...")
            self.transport.connect(host, port, nick[:31])
        except Exception as exc:
            self.report_error("Erro ao conectar", exc)

    def disconnect(self) -> None:
        if self.connected:
            self.transport.send_line("/sair")
        self.transport.disconnect()
        self.voice.stop()
        self.connected = False
        self.voice_enabled = False
        self.current_room = "Lobby"
        self.current_users = []
        self.voice_users = []
        self.add_notice("Conexao encerrada.")
        self._refresh_all()

    def send_input(self) -> None:
        text = self.message_input.text().strip()
        if not text:
            return
        if not self.connected:
            self.add_notice("Conecte-se antes de enviar mensagens.")
            return
        self.message_input.clear()
        ok = self.transport.send_line(text)
        private_message = self._parse_private_command(text)
        if ok and private_message:
            target, body = private_message
            self.add_message(Message(
                text=body,
                is_local=True,
                is_private=True,
                sender=self.nick_input.text().strip(),
                target=target,
                room=self.current_room,
            ))
        elif ok and not text.startswith("/"):
            self.add_message(Message(text=text, is_local=True, sender=self.nick_input.text().strip(), room=self.current_room))
        if text == "/sair":
            self.disconnect()

    def _parse_private_command(self, text: str) -> Optional[tuple[str, str]]:
        parts = text.split(maxsplit=2)
        if len(parts) < 3:
            return None
        command = parts[0].lower()
        if command not in {"/msg", "/pm", "/privado"}:
            return None
        target = parts[1].strip()
        body = parts[2].strip()
        if not target or not body:
            return None
        return target, body

    def create_room_dialog(self) -> None:
        dialog = QDialog(self)
        dialog.setWindowTitle("Criar canal")
        layout = QVBoxLayout(dialog)
        field = QLineEdit()
        field.setPlaceholderText("Nome do canal")
        ok = QPushButton("Criar")
        ok.setObjectName("primary")
        layout.addWidget(QLabel("Nome do canal"))
        layout.addWidget(field)
        layout.addWidget(ok)
        ok.clicked.connect(dialog.accept)
        if dialog.exec() == QDialog.Accepted and field.text().strip():
            self.transport.send_line(f"/criar {field.text().strip()}")

    def join_room(self, room: str) -> None:
        if self.connected and room and room != self.current_room:
            self.transport.send_line(f"/entrar {room}")

    def refresh_lists(self) -> None:
        if self.connected:
            self.transport.send_line("/salas")
            self.transport.send_line("/usuarios")
            if self.voice_enabled:
                self.transport.send_line("/voz usuarios")

    def toggle_voice(self) -> None:
        if not self.connected:
            self.add_notice("Conecte-se antes de ativar a voz.")
            return
        if self.voice_enabled:
            self.transport.send_line("/voz off")
            self.voice.stop()
            self.voice_enabled = False
            self.voice_users = []
            self.add_notice("Voz desligada.")
        else:
            self.transport.send_line("/voz on")
            self.voice_enabled = self.voice.start()
            nick = self.nick_input.text().strip()
            if self.voice_enabled and nick not in self.voice_users:
                self.voice_users.append(nick)
        self._refresh_all()

    def toggle_mute(self) -> None:
        self.muted = not self.muted
        self.voice.set_muted(self.muted)
        self.add_notice("Microfone mutado." if self.muted else "Microfone ativo.")
        self._refresh_all()

    def show_commands(self) -> None:
        text = "\n".join(f"{cmd:<16} {desc}" for cmd, desc in COMMANDS)
        QMessageBox.information(self, "Comandos", text)

    def show_profile(self) -> None:
        text = (
            f"Nick: {self.nick_input.text().strip() or '-'}\n"
            f"Servidor: {self.host_input.text().strip()}:{self.port_input.text().strip()}\n"
            f"Sala: {self.current_room}\n"
            f"Status: {'conectado' if self.connected else 'desconectado'}\n"
            f"Voz: {'ativa' if self.voice_enabled else 'desligada'}\n"
            f"Audio: {'disponivel' if self.voice.available else 'instale sounddevice'}"
        )
        QMessageBox.information(self, "Perfil", text)

    def handle_state(self, state: str) -> None:
        self.connected = state == "connected"
        if state == "connected":
            self.status_label.setText("Voice Rooms")
            self.connect_btn.setText("Desconectar")
            self.add_notice("Conectado. Digite /ajuda para comandos.")
            QTimer.singleShot(400, self.refresh_lists)
        elif state == "connecting":
            self.status_label.setText("Conectando...")
            self.connect_btn.setText("Conectando")
        else:
            self.status_label.setText("Voice Rooms")
            self.connect_btn.setText("Conectar")
            self.connected = False
        self._refresh_all()

    def handle_line(self, line: str) -> None:
        if line.startswith("[servidor] Salas: "):
            self._parse_rooms(line)
            self._refresh_all()
            return
        if line.startswith("[servidor] Usuarios em "):
            self._parse_users(line)
            self._refresh_all()
            return
        if line.startswith("[servidor] Voz em "):
            self._parse_voice_users(line)
            self._refresh_all()
            return
        if line.startswith("[servidor] Voce entrou na sala "):
            self.current_room = line.replace("[servidor] Voce entrou na sala ", "", 1).strip(" .") or self.current_room
            QTimer.singleShot(250, self.refresh_lists)
        elif line.startswith("[servidor] Sala criada: "):
            self.current_room = line.replace("[servidor] Sala criada: ", "", 1).split(".", 1)[0].strip() or self.current_room
            QTimer.singleShot(250, self.refresh_lists)
        elif line.startswith("[servidor] Voce voltou para o Lobby") or line.startswith("[servidor] Voce ja esta no Lobby"):
            self.current_room = "Lobby"
            QTimer.singleShot(250, self.refresh_lists)
        elif line == "[servidor] Voce entrou no Lobby. Use /ajuda para ver comandos.":
            self.current_room = "Lobby"
            QTimer.singleShot(250, self.refresh_lists)

        self._update_people_from_notice(line)
        if line.startswith("[servidor] Voz pronta no UDP"):
            return
        if line.startswith("[servidor] Digitando:"):
            return
        _HISTORY_MARKERS = (
            "[servidor] --- Historico da sala ---",
            "[servidor] --- Fim do historico ---",
            "[servidor] ==========================",
        )
        if any(line.startswith(m) for m in _HISTORY_MARKERS):
            self.add_message(Message(text=line.replace("[servidor] ", "", 1), is_notice=True))
            return
        self.add_message(parse_chat_line(line))
        self._refresh_all()

    def _parse_rooms(self, line: str) -> None:
        raw = line.replace("[servidor] Salas: ", "", 1)
        rooms: list[str] = []
        counts: dict[str, int] = {}
        for token in raw.split():
            if "(" not in token or ")" not in token:
                continue
            name = token.split("(", 1)[0]
            number = token.split("(", 1)[1].split(")", 1)[0]
            try:
                count = int(number)
            except ValueError:
                count = 0
            if name:
                rooms.append(name)
                counts[name] = count
        if rooms:
            self.rooms = rooms
            self.room_counts = counts
        if self.current_room not in self.rooms:
            self.rooms.insert(0, self.current_room)

    def _parse_users(self, line: str) -> None:
        rest = line.replace("[servidor] Usuarios em ", "", 1)
        if ":" not in rest:
            return
        room, users = rest.split(":", 1)
        self.current_room = room.strip() or self.current_room
        self.current_users = [user for user in users.split() if user]

    def _parse_voice_users(self, line: str) -> None:
        rest = line.replace("[servidor] Voz em ", "", 1)
        if ":" not in rest:
            return
        _room, users = rest.split(":", 1)
        self.voice_users = [user for user in users.split() if user]

    def _update_people_from_notice(self, line: str) -> None:
        if not line.startswith("[servidor] "):
            return
        body = line[len("[servidor] ") :]
        for suffix in (" saiu da sala.", " saiu do chat."):
            if body.endswith(suffix):
                nick = body[: -len(suffix)].strip()
                self.current_users = [user for user in self.current_users if user != nick]
                self.voice_users = [user for user in self.voice_users if user != nick]
        if body.endswith(" entrou no chat de voz."):
            nick = body[: -len(" entrou no chat de voz.")].strip()
            if nick and nick not in self.voice_users:
                self.voice_users.append(nick)
        elif body.endswith(" saiu do chat de voz."):
            nick = body[: -len(" saiu do chat de voz.")].strip()
            self.voice_users = [user for user in self.voice_users if user != nick]

    def add_notice(self, text: str) -> None:
        self.add_message(Message(text=text, is_notice=True))

    def add_message(self, msg: Message) -> None:
        row = MessageRow(msg, self.nick_input.text().strip())
        self.messages_layout.insertWidget(self.messages_layout.count() - 1, row)
        QTimer.singleShot(0, lambda: self.scroll.verticalScrollBar().setValue(self.scroll.verticalScrollBar().maximum()))

    def mark_speaking(self, nick: str, speaking: bool = True) -> None:
        if not nick:
            return
        was_speaking = nick in self.speaking_until
        if speaking:
            self.speaking_until[nick] = time.monotonic() + 0.9
            if nick not in self.voice_users:
                self.voice_users.append(nick)
        else:
            self.speaking_until.pop(nick, None)
        is_speaking = nick in self.speaking_until
        if was_speaking != is_speaking or (speaking and nick not in self.voice_users):
            self._refresh_voice_bar()
            self._refresh_rooms()

    def _tick_speaking(self) -> None:
        now = time.monotonic()
        expired = [nick for nick, until in self.speaking_until.items() if until < now]
        for nick in expired:
            self.speaking_until.pop(nick, None)
        if expired:
            self._refresh_voice_bar()
            self._refresh_rooms()

    def _voice_peer(self) -> tuple[str, int, str]:
        return (
            self.host_input.text().strip() or DEFAULT_HOST,
            int(self.port_input.text().strip() or DEFAULT_PORT),
            self.nick_input.text().strip()[:31],
        )

    def _refresh_all(self) -> None:
        self.status_dot.setStyleSheet(f"color: {'#23c552' if self.connected else '#707782'};")
        self.connection_panel.setVisible(not self.connected)
        host = self.host_input.text().strip() or DEFAULT_HOST
        port = self.port_input.text().strip() or str(DEFAULT_PORT)
        nick = self.nick_input.text().strip() or "Kelps"
        self.server_label.setText(f"▤  {host}")
        self.room_title.setText(self.current_room)
        self.room_subtitle.setText(f"Conectado em {host}:{port}" if self.connected else "Aguardando conexao")
        count = len(self.current_users)
        self.member_label.setText(f"☷  {max(count, 1 if self.connected else 0)}")
        self.profile_btn.setText((nick[:1] or "K").upper())
        self.profile_name.setText(nick)
        self.profile_state.setText("Voz ativa" if self.voice_enabled else ("Conectado" if self.connected else "Desconectado"))
        self.voice_btn.setText("●" if self.voice_enabled else "◉")
        self.voice_btn.setStyleSheet(
            "background: #0b65d8; color: #ffffff; border-radius: 6px; padding: 0;"
            if self.voice_enabled
            else "background: #2b2d32; color: #9da3ad; border-radius: 6px; padding: 0;"
        )
        self.mute_btn.setText("◼" if self.muted else "▾")
        self._refresh_rooms()
        self._refresh_voice_bar()

    def _refresh_rooms(self) -> None:
        self.room_list.clear()
        for room in self.rooms:
            count = self.room_counts.get(room, 0)
            item = QListWidgetItem(f"▮  {room}" + (f"        {count}" if count else ""))
            item.setData(Qt.UserRole, room)
            self.room_list.addItem(item)
            if room == self.current_room:
                item.setSelected(True)
                users = self.current_users or ([self.nick_input.text().strip()] if self.connected else [])
                for user in users:
                    speaking = user in self.speaking_until
                    prefix = "●" if speaking else "●"
                    suffix = " (eu)" if user == self.nick_input.text().strip() else ""
                    mic = "  🎙" if self.voice_enabled and user == self.nick_input.text().strip() else ""
                    child = QListWidgetItem(f"      {prefix}   {user}{suffix}{mic}")
                    child.setData(Qt.UserRole, room)
                    self.room_list.addItem(child)

    def _refresh_voice_bar(self) -> None:
        while self.voice_layout.count():
            item = self.voice_layout.takeAt(0)
            widget = item.widget()
            if widget:
                widget.deleteLater()
        visible = self.voice_enabled or bool(self.voice_users)
        self.voice_bar.setVisible(visible)
        if not visible:
            return
        title_box = QVBoxLayout()
        title = QLabel("▥  Participantes de voz")
        title.setStyleSheet("color: #c1c7d0; font-size: 12px; font-weight: 900;")
        title_box.addWidget(title)
        title_box.addStretch()
        self.voice_layout.addLayout(title_box)
        for user in self.voice_users:
            speaking = user in self.speaking_until
            card = QVBoxLayout()
            avatar = QLabel((user[:2] or "?").upper())
            avatar.setAlignment(Qt.AlignCenter)
            avatar.setFixedSize(62, 62)
            avatar.setStyleSheet(
                "background: #4c5864; border: 4px solid #23c552; border-radius: 31px; font-size: 18px; font-weight: 900;"
                if speaking
                else "background: #0b65d8; border: 0; border-radius: 31px; font-size: 18px; font-weight: 900;"
            )
            name = QLabel(user + (" (eu)" if user == self.nick_input.text().strip() else ""))
            name.setAlignment(Qt.AlignCenter)
            name.setStyleSheet("color: #23c552; font-size: 12px; font-weight: 900;" if speaking else "color: #c4cad3; font-size: 12px; font-weight: 850;")
            card.addWidget(avatar, 0, Qt.AlignCenter)
            card.addWidget(name)
            self.voice_layout.addLayout(card)
        self.voice_layout.addStretch()

    def closeEvent(self, event) -> None:
        self.transport.disconnect(notify=False)
        self.voice.stop()
        event.accept()


def main() -> int:
    def handle_exception(exc_type, exc, tb) -> None:
        text = "".join(traceback.format_exception(exc_type, exc, tb))
        try:
            LOG_PATH.write_text(text, encoding="utf-8")
        except OSError:
            pass

    sys.excepthook = handle_exception
    app = QApplication(sys.argv)
    app.setApplicationName(APP_NAME)
    app.setStyleSheet(QSS)
    window = KelpsChatWindow()
    window.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
