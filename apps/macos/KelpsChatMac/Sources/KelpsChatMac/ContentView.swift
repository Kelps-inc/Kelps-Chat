import AppKit
import SwiftUI

// MARK: - Root layout

struct ContentView: View {
    @EnvironmentObject private var chat: ChatViewModel
    @FocusState private var inputFocused: Bool
    @State private var showVoicePanel = true

    var body: some View {
        HStack(spacing: 0) {
            // ── Left: TeamSpeak-style channel tree ──────────────────────────
            SidebarView()
                .frame(width: 240)
                .background(Color(NSColor.windowBackgroundColor).opacity(0.85))

            Divider().opacity(0.4)

            // ── Right: text chat area ────────────────────────────────────────
            VStack(spacing: 0) {
                ChannelHeaderView()
                if showVoicePanel && chat.voiceEnabled {
                    VoiceParticipantsPanel()
                        .transition(.move(edge: .top).combined(with: .opacity))
                }
                if chat.messages.isEmpty {
                    EmptyChannelView()
                } else {
                    MessageListView()
                }
                TypingIndicatorView(users: chat.typingUsers)
                ComposerView(inputFocused: $inputFocused)
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(Color(NSColor.windowBackgroundColor))
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .preferredColorScheme(.dark)
        .animation(.easeInOut(duration: 0.2), value: chat.voiceEnabled)
    }
}

// MARK: - Sidebar

private struct SidebarView: View {
    @EnvironmentObject private var chat: ChatViewModel

    var body: some View {
        VStack(spacing: 0) {
            // App header
            HStack(spacing: 10) {
                AppIconBadge(size: 34)
                VStack(alignment: .leading, spacing: 1) {
                    Text("KelpsChat")
                        .font(.system(size: 13, weight: .bold))
                    Text("Voice Rooms")
                        .font(.system(size: 10.5))
                        .foregroundStyle(.secondary)
                }
                Spacer()
                connectionIndicator
            }
            .padding(.horizontal, 12)
            .padding(.vertical, 10)
            .background(.ultraThinMaterial)

            Divider().opacity(0.35)

            // Connection form (collapsed when connected)
            if chat.state != .connected {
                ConnectionFormView()
                    .padding(10)
                Divider().opacity(0.35)
            }

            // Channel tree
            ScrollView {
                VStack(alignment: .leading, spacing: 2) {
                    serverHeader
                    channelTree
                }
                .padding(.vertical, 8)
            }
            .scrollIndicators(.hidden)

            Spacer(minLength: 0)

            Divider().opacity(0.35)

            // Bottom voice/user bar
            VoiceStatusBar()
                .padding(.horizontal, 8)
                .padding(.vertical, 8)
        }
    }

    private var connectionIndicator: some View {
        Circle()
            .fill(chat.state == .connected ? Color.green :
                  chat.state == .connecting ? Color.orange : Color.secondary)
            .frame(width: 8, height: 8)
            .shadow(color: (chat.state == .connected ? Color.green : .clear).opacity(0.8), radius: 4)
    }

    private var serverHeader: some View {
        HStack(spacing: 6) {
            Image(systemName: "server.rack")
                .font(.system(size: 10, weight: .semibold))
                .foregroundStyle(.secondary)
            Text(chat.state == .connected ? chat.host : "Desconectado")
                .font(.system(size: 11, weight: .semibold))
                .foregroundStyle(.secondary)
            Spacer()
            Button {
                chat.listRooms()
            } label: {
                Image(systemName: "arrow.clockwise")
                    .font(.system(size: 10))
            }
            .buttonStyle(.plain)
            .foregroundStyle(.secondary)
            .disabled(!chat.canSend)
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 4)
    }

    private var channelTree: some View {
        VStack(alignment: .leading, spacing: 1) {
            ForEach(chat.rooms, id: \.self) { room in
                ChannelRow(
                    name: room,
                    userCount: chat.roomUserCounts[room] ?? 0,
                    isCurrent: room == chat.currentRoom,
                    users: room == chat.currentRoom ? chat.currentRoomUsers : [],
                    myNick: chat.nickname,
                    voiceEnabled: chat.voiceEnabled,
                    isMuted: chat.isMuted,
                    speakingUsers: chat.speakingUsers
                ) {
                    if room != chat.currentRoom { chat.joinRoom(named: room) }
                }
            }

            // Create channel button
            if chat.canSend {
                CreateChannelRow(roomName: $chat.roomName, onCreate: chat.createRoom)
                    .padding(.top, 4)
            }
        }
        .padding(.horizontal, 8)
    }
}

// MARK: - Connection form (shown when not connected)

private struct ConnectionFormView: View {
    @EnvironmentObject private var chat: ChatViewModel

    var body: some View {
        VStack(spacing: 8) {
            LiquidInput(title: "IP do servidor", text: $chat.host, icon: "network")
            LiquidInput(title: "Nickname", text: $chat.nickname, icon: "person.crop.circle")

            HStack(spacing: 7) {
                Button {
                    chat.connect()
                } label: {
                    Label("Conectar", systemImage: "bolt.fill")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent)
                .disabled(chat.state == .connecting)
                .controlSize(.small)

                Button {
                    chat.disconnect()
                } label: {
                    Image(systemName: "power")
                }
                .buttonStyle(.bordered)
                .controlSize(.small)
                .disabled(chat.state == .disconnected)
            }
        }
    }
}

// MARK: - Channel row (TeamSpeak style)

private struct ChannelRow: View {
    let name:          String
    let userCount:     Int
    let isCurrent:     Bool
    let users:         [String]
    let myNick:        String
    let voiceEnabled:  Bool
    let isMuted:       Bool
    let speakingUsers: Set<String>
    let action:        () -> Void

    @State private var isHovered = false

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            // ── Channel row ─────────────────────────────────────────────────
            Button(action: action) {
                HStack(spacing: 7) {
                    Image(systemName: isCurrent ? "speaker.wave.2.fill" : "speaker.wave.2")
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(isCurrent ? Color.accentColor : Color.secondary)
                        .frame(width: 16)

                    Text(name)
                        .font(.system(size: 12.5, weight: isCurrent ? .semibold : .medium))
                        .foregroundStyle(isCurrent ? .primary : Color.secondary)
                        .lineLimit(1)

                    Spacer()

                    // User count badge (for non-current rooms)
                    if !isCurrent && userCount > 0 {
                        Text("\(userCount)")
                            .font(.system(size: 10, weight: .semibold, design: .rounded))
                            .foregroundStyle(.secondary)
                            .padding(.horizontal, 5)
                            .padding(.vertical, 2)
                            .background(Color.secondary.opacity(0.18), in: Capsule())
                    }
                }
                .padding(.horizontal, 9)
                .padding(.vertical, 6)
                .background {
                    RoundedRectangle(cornerRadius: 7)
                        .fill(isCurrent
                              ? Color.accentColor.opacity(0.15)
                              : (isHovered ? Color.white.opacity(0.06) : .clear))
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .onHover { isHovered = $0 }

            // ── Users under current channel ──────────────────────────────────
            if isCurrent && !users.isEmpty {
                VStack(alignment: .leading, spacing: 0) {
                    ForEach(users, id: \.self) { user in
                        UserRow(
                            nick: user,
                            isMe: user == myNick,
                            isSpeaking: speakingUsers.contains(user) && !(user == myNick && isMuted),
                            isMuted: user == myNick ? isMuted : false,
                            hasVoice: user == myNick ? voiceEnabled : false
                        )
                    }
                }
                .padding(.leading, 24)
                .padding(.bottom, 4)
            }
        }
    }
}

// MARK: - User row

private struct UserRow: View {
    let nick:       String
    let isMe:       Bool
    let isSpeaking: Bool
    let isMuted:    Bool
    let hasVoice:   Bool

    var body: some View {
        HStack(spacing: 7) {
            // Avatar com anel verde quando falando
            ZStack {
                // Anel de voz — aparece/desaparece com animação suave
                Circle()
                    .strokeBorder(Color.green, lineWidth: 1.5)
                    .frame(width: 22, height: 22)
                    .shadow(color: Color.green.opacity(0.55), radius: 3)
                    .opacity(isSpeaking ? 1 : 0)
                    .scaleEffect(isSpeaking ? 1 : 0.85)

                Circle()
                    .fill(isMe ? Color.accentColor.opacity(0.8) : Color.secondary.opacity(0.25))
                    .frame(width: 20, height: 20)
                Text(String(nick.prefix(1)).uppercased())
                    .font(.system(size: 9, weight: .bold))
                    .foregroundStyle(.white)
            }
            .animation(.spring(response: 0.2, dampingFraction: 0.7), value: isSpeaking)

            Text(nick + (isMe ? " (eu)" : ""))
                .font(.system(size: 11.5, weight: isMe ? .semibold : .regular))
                .foregroundStyle(isMe ? .primary : Color.secondary)
                .lineLimit(1)

            Spacer()

            // Voice status icons
            if hasVoice {
                Image(systemName: isMuted ? "mic.slash.fill" : "mic.fill")
                    .font(.system(size: 10))
                    .foregroundStyle(isMuted ? Color.red.opacity(0.8) : Color.green.opacity(0.8))
            }
        }
        .padding(.horizontal, 6)
        .padding(.vertical, 4)
    }
}

// MARK: - Create channel row

private struct CreateChannelRow: View {
    @Binding var roomName: String
    let onCreate: () -> Void
    @State private var isExpanded = false

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            Button {
                withAnimation(.spring(duration: 0.2)) { isExpanded.toggle() }
            } label: {
                HStack(spacing: 7) {
                    Image(systemName: "plus")
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(.secondary)
                        .frame(width: 16)
                    Text("Criar canal")
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(.secondary)
                }
                .padding(.horizontal, 9)
                .padding(.vertical, 5)
            }
            .buttonStyle(.plain)

            if isExpanded {
                HStack(spacing: 6) {
                    TextField("Nome do canal", text: $roomName)
                        .textFieldStyle(.plain)
                        .font(.system(size: 12))
                        .padding(.horizontal, 9)
                        .padding(.vertical, 6)
                        .background(Color.black.opacity(0.2), in: RoundedRectangle(cornerRadius: 7))
                        .onSubmit { onCreate(); isExpanded = false }

                    Button {
                        onCreate()
                        isExpanded = false
                    } label: {
                        Image(systemName: "plus.circle.fill")
                            .font(.system(size: 18))
                            .foregroundStyle(Color.accentColor)
                    }
                    .buttonStyle(.plain)
                    .disabled(roomName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                }
                .padding(.leading, 24)
                .padding(.trailing, 6)
            }
        }
    }
}

// MARK: - Voice status bar (bottom of sidebar)

private struct VoiceStatusBar: View {
    @EnvironmentObject private var chat: ChatViewModel

    var body: some View {
        HStack(spacing: 8) {
            // Avatar
            ZStack {
                Circle()
                    .fill(chat.voiceEnabled ? Color.accentColor.opacity(0.85) : Color.secondary.opacity(0.3))
                    .frame(width: 30, height: 30)
                Image(systemName: chat.voiceEnabled
                      ? (chat.isMuted ? "mic.slash.fill" : "mic.fill")
                      : "person.fill")
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(.white)
            }

            VStack(alignment: .leading, spacing: 1) {
                Text(chat.nickname.isEmpty ? "—" : chat.nickname)
                    .font(.system(size: 12, weight: .semibold))
                    .lineLimit(1)
                Text(chat.voiceEnabled
                     ? (chat.isMuted ? "Mutado" : "Voz ativa")
                     : (chat.state == .connected ? "Conectado" : "Desconectado"))
                    .font(.system(size: 10.5))
                    .foregroundStyle(.secondary)
            }

            Spacer()

            // Controls
            Group {
                if chat.canSend {
                    // Mute
                    IconButton(
                        icon: chat.isMuted ? "mic.slash.fill" : "mic.fill",
                        tint: chat.isMuted ? .red : .secondary,
                        help: chat.isMuted ? "Desmutar" : "Mutar"
                    ) { chat.toggleMute() }
                    .disabled(!chat.voiceEnabled)

                    // Voice toggle
                    IconButton(
                        icon: chat.voiceEnabled ? "waveform.circle.fill" : "waveform.circle",
                        tint: chat.voiceEnabled ? .accentColor : .secondary,
                        help: chat.voiceEnabled ? "Desligar voz" : "Entrar em voz"
                    ) { chat.toggleVoice() }

                    // Settings / disconnect
                    IconButton(
                        icon: "rectangle.portrait.and.arrow.right",
                        tint: .secondary,
                        help: "Desconectar"
                    ) { chat.disconnect() }
                } else {
                    // Connect button when disconnected
                    Button {
                        chat.connect()
                    } label: {
                        Label("Conectar", systemImage: "bolt.fill")
                            .font(.system(size: 11, weight: .semibold))
                    }
                    .buttonStyle(.borderedProminent)
                    .controlSize(.mini)
                    .disabled(chat.state == .connecting)
                }
            }
        }
    }
}

// MARK: - Channel header (main area top)

private struct ChannelHeaderView: View {
    @EnvironmentObject private var chat: ChatViewModel

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: "speaker.wave.2.fill")
                .font(.system(size: 14, weight: .semibold))
                .foregroundStyle(Color.accentColor)

            VStack(alignment: .leading, spacing: 1) {
                Text(chat.currentRoom)
                    .font(.system(size: 15, weight: .bold))
                Text(chat.state == .connected
                     ? "Conectado em \(chat.host):5555"
                     : "Aguardando conexão")
                    .font(.system(size: 11))
                    .foregroundStyle(.secondary)
            }

            Spacer()

            // Users count chip
            if chat.state == .connected {
                HStack(spacing: 5) {
                    Image(systemName: "person.2.fill")
                        .font(.system(size: 11))
                    Text("\(max(chat.currentRoomUsers.count, 1))")
                        .font(.system(size: 11, weight: .semibold, design: .rounded))
                }
                .foregroundStyle(.secondary)
                .padding(.horizontal, 9)
                .padding(.vertical, 5)
                .background(Color.secondary.opacity(0.15), in: Capsule())
            }

            // Stats button
            if chat.canSend {
                Button {
                    chat.showStats()
                } label: {
                    Image(systemName: "chart.bar")
                        .font(.system(size: 14))
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .help("Status do servidor (/stats)")
            }

            // Leave channel button (if not in lobby)
            if chat.currentRoom != "Lobby" && chat.canSend {
                Button {
                    chat.leaveRoom()
                } label: {
                    Image(systemName: "arrow.left.circle")
                        .font(.system(size: 15))
                        .foregroundStyle(.secondary)
                }
                .buttonStyle(.plain)
                .help("Voltar ao Lobby")
            }
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 10)
        .background(Color(NSColor.windowBackgroundColor))
        .overlay(alignment: .bottom) { Divider().opacity(0.4) }
    }
}

// MARK: - Voice participants panel (shown when voice is active)

private struct VoiceParticipantsPanel: View {
    @EnvironmentObject private var chat: ChatViewModel

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack {
                Label("Participantes de voz", systemImage: "waveform")
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundStyle(.secondary)
                Spacer()
            }
            .padding(.horizontal, 14)
            .padding(.top, 10)
            .padding(.bottom, 8)

            ScrollView(.horizontal, showsIndicators: false) {
                HStack(spacing: 10) {
                    ForEach(chat.voiceUsers, id: \.self) { user in
                        VoiceCard(
                            nick:       user,
                            isMe:       user == chat.nickname,
                            isMuted:    user == chat.nickname ? chat.isMuted : false,
                            isSpeaking: chat.speakingUsers.contains(user) && !(user == chat.nickname && chat.isMuted)
                        )
                    }
                }
                .padding(.horizontal, 14)
                .padding(.bottom, 10)
            }
        }
        .background(Color.accentColor.opacity(0.05))
        .overlay(alignment: .bottom) { Divider().opacity(0.4) }
    }
}

private struct VoiceCard: View {
    let nick:       String
    let isMe:       Bool
    let isMuted:    Bool
    let isSpeaking: Bool

    var body: some View {
        VStack(spacing: 7) {
            ZStack {
                // Anel de fala — escala e opacidade animados como no Discord
                Circle()
                    .strokeBorder(Color.green, lineWidth: isSpeaking ? 2.5 : 0)
                    .frame(width: 52, height: 52)
                    .shadow(color: Color.green.opacity(isSpeaking ? 0.6 : 0), radius: 6)
                    .scaleEffect(isSpeaking ? 1 : 0.88)
                    .opacity(isSpeaking ? 1 : 0)
                    .animation(.spring(response: 0.22, dampingFraction: 0.65), value: isSpeaking)

                // Avatar
                Circle()
                    .fill(isMe ? Color.accentColor.opacity(0.9) : Color.secondary.opacity(0.3))
                    .frame(width: 44, height: 44)
                Text(String(nick.prefix(2)).uppercased())
                    .font(.system(size: 16, weight: .bold))
                    .foregroundStyle(.white)
            }
            .overlay(alignment: .bottomTrailing) {
                if isMe {
                    Image(systemName: isMuted ? "mic.slash.fill" : "mic.fill")
                        .font(.system(size: 9, weight: .bold))
                        .foregroundStyle(.white)
                        .frame(width: 16, height: 16)
                        .background(isMuted ? Color.red : Color.green, in: Circle())
                        .offset(x: 2, y: 2)
                }
            }

            Text(nick + (isMe ? " (eu)" : ""))
                .font(.system(size: 10.5, weight: .medium))
                .foregroundStyle(isSpeaking ? Color.green.opacity(0.9) : Color.secondary)
                .lineLimit(1)
                .animation(.easeInOut(duration: 0.15), value: isSpeaking)
        }
        .frame(width: 64)
    }
}

// MARK: - Message list

private struct MessageListView: View {
    @EnvironmentObject private var chat: ChatViewModel

    var body: some View {
        ScrollViewReader { proxy in
            ScrollView {
                LazyVStack(spacing: 2) {
                    ForEach(chat.messages) { msg in
                        MessageRow(message: msg, myNick: chat.nickname)
                            .id(msg.id)
                    }
                }
                .padding(.horizontal, 12)
                .padding(.vertical, 10)
            }
            .onChange(of: chat.messages) { _, msgs in
                if let last = msgs.last {
                    withAnimation(.easeOut(duration: 0.15)) {
                        proxy.scrollTo(last.id, anchor: .bottom)
                    }
                }
            }
        }
    }
}

private struct MessageRow: View {
    let message: ChatMessage
    let myNick:  String
    @State private var isHovered = false

    var body: some View {
        if message.isSeparator {
            DateSeparatorRow(label: message.text)
        } else if message.isNotice {
            NoticeRow(text: message.text)
        } else if message.isDirect {
            DirectMessageRow(message: message, myNick: myNick, isHovered: isHovered)
                .onHover { isHovered = $0 }
        } else {
            ChatRow(message: message, myNick: myNick, isHovered: isHovered)
                .opacity(message.isHistory ? 0.65 : 1.0)
                .onHover { isHovered = $0 }
        }
    }
}

private struct NoticeRow: View {
    let text: String

    var body: some View {
        HStack(spacing: 8) {
            Image(systemName: "info.circle")
                .font(.system(size: 12))
                .foregroundStyle(.secondary)
            Text(text)
                .font(.system(size: 12.5))
                .foregroundStyle(.secondary)
                .textSelection(.enabled)
            Spacer()
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 3)
    }
}

// MARK: - Date separator

private struct DateSeparatorRow: View {
    let label: String

    var body: some View {
        HStack(spacing: 10) {
            Rectangle()
                .fill(Color.white.opacity(0.1))
                .frame(height: 1)
            Text(label)
                .font(.system(size: 11, weight: .semibold))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 8)
            Rectangle()
                .fill(Color.white.opacity(0.1))
                .frame(height: 1)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 8)
    }
}

// MARK: - Direct message row

private struct DirectMessageRow: View {
    let message:   ChatMessage
    let myNick:    String
    let isHovered: Bool

    private var parts: (sender: String, body: String) {
        let text = message.text
        // "[privado] sender: body"
        if text.hasPrefix("[privado] ") {
            let rest = String(text.dropFirst("[privado] ".count))
            if let colon = rest.firstIndex(of: ":") {
                let sender = String(rest[..<colon]).trimmingCharacters(in: .whitespaces)
                let body   = String(rest[rest.index(after: colon)...]).trimmingCharacters(in: .whitespaces)
                return (sender, body)
            }
        }
        return (myNick, text)
    }

    var body: some View {
        let p = parts
        HStack(alignment: .top, spacing: 10) {
            ZStack {
                Circle()
                    .fill(Color.purple.opacity(0.65))
                    .frame(width: 28, height: 28)
                Text(String(p.sender.prefix(1)).uppercased())
                    .font(.system(size: 11, weight: .bold))
                    .foregroundStyle(.white)
            }

            VStack(alignment: .leading, spacing: 3) {
                HStack(spacing: 6) {
                    Text(p.sender)
                        .font(.system(size: 12, weight: .semibold))
                        .foregroundStyle(Color.purple)
                    Label("privado", systemImage: "lock.fill")
                        .font(.system(size: 10, weight: .medium))
                        .foregroundStyle(.secondary)
                        .labelStyle(.titleAndIcon)
                }
                Text(p.body)
                    .font(.system(size: 13.5))
                    .foregroundStyle(.primary)
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
            }

            Spacer()
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 7)
        .background {
            RoundedRectangle(cornerRadius: 8)
                .fill(Color.purple.opacity(isHovered ? 0.14 : 0.07))
        }
    }
}

private struct ChatRow: View {
    let message:   ChatMessage
    let myNick:    String
    let isHovered: Bool

    private var parts: (room: String, sender: String, body: String) {
        let text = message.text
        if text.hasPrefix("[") {
            if let bracketEnd = text.firstIndex(of: "]") {
                let room = String(text[text.index(after: text.startIndex)..<bracketEnd])
                let rest = String(text[text.index(after: bracketEnd)...]).trimmingCharacters(in: .whitespaces)
                if let colon = rest.firstIndex(of: ":") {
                    let sender = String(rest[..<colon]).trimmingCharacters(in: .whitespaces)
                    let body   = String(rest[rest.index(after: colon)...]).trimmingCharacters(in: .whitespaces)
                    return (room, sender, body)
                }
            }
        }
        return ("", myNick, text)
    }

    private var isLocal: Bool {
        message.isLocal || parts.sender == myNick
    }

    var body: some View {
        let p     = parts
        let body  = p.body.isEmpty ? message.text : p.body
        let label = isLocal ? "Você" : p.sender

        HStack(alignment: .bottom, spacing: 8) {
            if isLocal {
                Spacer(minLength: 48)
            } else {
                // Avatar à esquerda para mensagens alheias
                ZStack {
                    Circle()
                        .fill(Color.secondary.opacity(0.28))
                        .frame(width: 28, height: 28)
                    Text(String(p.sender.prefix(1)).uppercased())
                        .font(.system(size: 11, weight: .bold))
                        .foregroundStyle(.white)
                }
            }

            VStack(alignment: isLocal ? .trailing : .leading, spacing: 3) {
                // Nome do remetente (apenas para mensagens alheias)
                if !isLocal {
                    Text(label)
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(.secondary)
                        .padding(.horizontal, 4)
                }

                // Bolha da mensagem
                Text(body)
                    .font(.system(size: 13.5))
                    .foregroundStyle(isLocal ? .white : .primary)
                    .textSelection(.enabled)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.horizontal, 12)
                    .padding(.vertical, 8)
                    .background(
                        isLocal
                            ? Color.accentColor
                            : Color.white.opacity(0.08),
                        in: BubbleShape(isLocal: isLocal)
                    )
                    .shadow(color: .black.opacity(0.12), radius: 2, y: 1)
            }

            if !isLocal {
                Spacer(minLength: 48)
            } else {
                // Avatar à direita para próprias mensagens
                ZStack {
                    Circle()
                        .fill(Color.accentColor.opacity(0.75))
                        .frame(width: 28, height: 28)
                    Text(String(myNick.prefix(1)).uppercased())
                        .font(.system(size: 11, weight: .bold))
                        .foregroundStyle(.white)
                }
            }
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 3)
    }
}

/// Forma de bolha com canto reto no lado do remetente (estilo iMessage).
private struct BubbleShape: Shape {
    let isLocal: Bool
    private let r: CGFloat = 16

    func path(in rect: CGRect) -> Path {
        let flatCorner: CGFloat = 4
        var p = Path()

        if isLocal {
            // Canto inferior-direito reto (lado do avatar)
            p.move(to: CGPoint(x: rect.minX + r, y: rect.minY))
            p.addLine(to: CGPoint(x: rect.maxX - r, y: rect.minY))
            p.addArc(center: CGPoint(x: rect.maxX - r, y: rect.minY + r),
                     radius: r, startAngle: .degrees(-90), endAngle: .degrees(0), clockwise: false)
            p.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY - flatCorner))
            p.addArc(center: CGPoint(x: rect.maxX - flatCorner, y: rect.maxY - flatCorner),
                     radius: flatCorner, startAngle: .degrees(0), endAngle: .degrees(90), clockwise: false)
            p.addLine(to: CGPoint(x: rect.minX + r, y: rect.maxY))
            p.addArc(center: CGPoint(x: rect.minX + r, y: rect.maxY - r),
                     radius: r, startAngle: .degrees(90), endAngle: .degrees(180), clockwise: false)
            p.addLine(to: CGPoint(x: rect.minX, y: rect.minY + r))
            p.addArc(center: CGPoint(x: rect.minX + r, y: rect.minY + r),
                     radius: r, startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false)
        } else {
            // Canto inferior-esquerdo reto (lado do avatar)
            p.move(to: CGPoint(x: rect.minX + r, y: rect.minY))
            p.addLine(to: CGPoint(x: rect.maxX - r, y: rect.minY))
            p.addArc(center: CGPoint(x: rect.maxX - r, y: rect.minY + r),
                     radius: r, startAngle: .degrees(-90), endAngle: .degrees(0), clockwise: false)
            p.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY - r))
            p.addArc(center: CGPoint(x: rect.maxX - r, y: rect.maxY - r),
                     radius: r, startAngle: .degrees(0), endAngle: .degrees(90), clockwise: false)
            p.addLine(to: CGPoint(x: rect.minX + flatCorner, y: rect.maxY))
            p.addArc(center: CGPoint(x: rect.minX + flatCorner, y: rect.maxY - flatCorner),
                     radius: flatCorner, startAngle: .degrees(90), endAngle: .degrees(180), clockwise: false)
            p.addLine(to: CGPoint(x: rect.minX, y: rect.minY + r))
            p.addArc(center: CGPoint(x: rect.minX + r, y: rect.minY + r),
                     radius: r, startAngle: .degrees(180), endAngle: .degrees(270), clockwise: false)
        }
        p.closeSubpath()
        return p
    }
}

// MARK: - Empty state

private struct EmptyChannelView: View {
    @EnvironmentObject private var chat: ChatViewModel

    var body: some View {
        VStack(spacing: 20) {
            Spacer()

            ZStack {
                Circle()
                    .fill(.ultraThinMaterial)
                    .frame(width: 80, height: 80)
                Image(systemName: "speaker.wave.2")
                    .font(.system(size: 32, weight: .light))
                    .foregroundStyle(.secondary)
            }

            VStack(spacing: 6) {
                Text(chat.state == .connected
                     ? "Canal \(chat.currentRoom)"
                     : "Desconectado")
                    .font(.title2.weight(.bold))
                Text(chat.state == .connected
                     ? "Nenhuma mensagem ainda. Diga oi!"
                     : "Conecte-se ao servidor para começar.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
            }

            if chat.state != .connected {
                Button("Conectar") { chat.connect() }
                    .buttonStyle(.borderedProminent)
                    .disabled(chat.state == .connecting ||
                              chat.host.isEmpty || chat.nickname.isEmpty)
            }

            Spacer()
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

// MARK: - Typing indicator

private struct TypingIndicatorView: View {
    let users: [String]

    var body: some View {
        if !users.isEmpty {
            HStack(spacing: 8) {
                // Três pontos animados
                HStack(spacing: 3) {
                    ForEach(0..<3, id: \.self) { _ in
                        Circle()
                            .fill(Color.secondary.opacity(0.6))
                            .frame(width: 4, height: 4)
                    }
                }
                .padding(.horizontal, 6)
                .padding(.vertical, 5)
                .background(Color.secondary.opacity(0.12), in: Capsule())

                Text(typingText)
                    .font(.system(size: 11.5))
                    .foregroundStyle(.secondary)

                Spacer()
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 5)
            .transition(.opacity.combined(with: .move(edge: .bottom)))
        }
    }

    private var typingText: String {
        switch users.count {
        case 1:  return "\(users[0]) está digitando..."
        case 2:  return "\(users[0]) e \(users[1]) estão digitando..."
        default: return "Várias pessoas estão digitando..."
        }
    }
}

// MARK: - Composer bar

private struct ComposerView: View {
    @EnvironmentObject private var chat: ChatViewModel
    var inputFocused: FocusState<Bool>.Binding

    var body: some View {
        HStack(spacing: 10) {
            HStack(spacing: 9) {
                Image(systemName: "text.bubble")
                    .foregroundStyle(.secondary)
                    .font(.system(size: 14))

                TextField("Mensagem ou comando (/ajuda para ver comandos)", text: $chat.input)
                    .textFieldStyle(.plain)
                    .focused(inputFocused)
                    .font(.system(size: 13.5))
                    .onSubmit { chat.sendInput() }
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 9)
            .background(.ultraThinMaterial, in: RoundedRectangle(cornerRadius: 20))
            .overlay {
                RoundedRectangle(cornerRadius: 20)
                    .strokeBorder(Color.white.opacity(0.10), lineWidth: 0.75)
            }

            Button { chat.sendInput() } label: {
                Image(systemName: "paperplane.fill")
                    .frame(width: 32, height: 28)
            }
            .keyboardShortcut(.return, modifiers: [.command])
            .buttonStyle(.borderedProminent)
            .disabled(!chat.canSend || chat.input.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .background(Color(NSColor.windowBackgroundColor))
        .overlay(alignment: .top) { Divider().opacity(0.4) }
    }
}

// MARK: - Shared small components

private struct LiquidInput: View {
    let title: String
    @Binding var text: String
    let icon: String

    var body: some View {
        HStack(spacing: 8) {
            Image(systemName: icon)
                .font(.system(size: 12))
                .foregroundStyle(.secondary)
                .frame(width: 14)
            TextField(title, text: $text)
                .textFieldStyle(.plain)
                .font(.system(size: 12.5))
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 7)
        .background(Color.black.opacity(0.15), in: RoundedRectangle(cornerRadius: 9))
        .overlay {
            RoundedRectangle(cornerRadius: 9)
                .strokeBorder(Color.white.opacity(0.09), lineWidth: 0.75)
        }
    }
}

private struct IconButton: View {
    let icon:   String
    let tint:   Color
    let help:   String
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: icon)
                .font(.system(size: 13, weight: .medium))
                .foregroundStyle(tint)
                .frame(width: 26, height: 24)
                .background(Color.secondary.opacity(0.12), in: RoundedRectangle(cornerRadius: 6))
        }
        .buttonStyle(.plain)
        .help(help)
    }
}

private struct AppIconBadge: View {
    let size: CGFloat

    var body: some View {
        Group {
            if let img = NSImage(named: "KelpsChatIcon") ?? loadIcon() {
                Image(nsImage: img)
                    .resizable()
                    .scaledToFill()
            } else {
                Image(systemName: "bubble.left.and.waveform")
                    .font(.system(size: size * 0.45, weight: .bold))
                    .frame(width: size, height: size)
                    .background(.black, in: RoundedRectangle(cornerRadius: size * 0.23))
            }
        }
        .frame(width: size, height: size)
        .clipShape(RoundedRectangle(cornerRadius: size * 0.23, style: .continuous))
        .shadow(color: .black.opacity(0.25), radius: 4, y: 1)
    }

    private func loadIcon() -> NSImage? {
        guard let url = Bundle.main.url(forResource: "KelpsChatIcon", withExtension: "png") else { return nil }
        return NSImage(contentsOf: url)
    }
}
