import AppKit
import SwiftUI

struct ContentView: View {
    @EnvironmentObject private var chat: ChatViewModel
    @FocusState private var messageFocused: Bool

    var body: some View {
        HStack(spacing: 0) {
            sidebar
                .frame(minWidth: 236, idealWidth: 260, maxWidth: 292)
                .background(.ultraThinMaterial)

            Divider().opacity(0.5)

            detailView
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(Color(NSColor.windowBackgroundColor))
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .preferredColorScheme(.dark)
    }

    private var sidebar: some View {
        VStack(spacing: 0) {
            sidebarHeader
                .padding(.horizontal, 14)
                .padding(.top, 12)
                .padding(.bottom, 10)

            ScrollView {
                VStack(alignment: .leading, spacing: 16) {
                    connectionSection
                    roomsSection
                }
                .padding(.horizontal, 12)
                .padding(.bottom, 12)
            }
            .scrollIndicators(.hidden)

            Divider().opacity(0.45)

            voiceFooter
                .padding(12)
        }
    }

    private var sidebarHeader: some View {
        HStack(spacing: 11) {
            AppIconView(size: 38)

            VStack(alignment: .leading, spacing: 1) {
                Text("KelpsChat")
                    .font(.system(size: 15, weight: .semibold))
                Text("Voice Rooms 1.0")
                    .font(.system(size: 11))
                    .foregroundStyle(.secondary)
            }

            Spacer()

            Button {
                chat.listRooms()
            } label: {
                Image(systemName: "sidebar.leading")
                    .font(.system(size: 13, weight: .medium))
            }
            .buttonStyle(.plain)
            .foregroundStyle(.secondary)
            .help("Atualizar salas")
            .disabled(!chat.canSend)
        }
    }

    private var connectionSection: some View {
        VStack(alignment: .leading, spacing: 9) {
            SectionLabel("Conexao")

            LiquidInput(title: "IP ou host", text: $chat.host, systemImage: "network")
            LiquidInput(title: "Nickname", text: $chat.nickname, systemImage: "person.crop.circle")

            HStack {
                StatusPill(state: chat.state)
                Spacer()
                Text("5555")
                    .font(.system(size: 11, weight: .semibold, design: .rounded))
                    .foregroundStyle(.secondary)
            }
            .padding(.top, 2)

            HStack(spacing: 8) {
                Button {
                    chat.connect()
                } label: {
                    Label("Conectar", systemImage: "bolt.fill")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.borderedProminent)
                .disabled(chat.state == .connecting)

                Button {
                    chat.disconnect()
                } label: {
                    Image(systemName: "power")
                        .frame(width: 26)
                }
                .buttonStyle(.bordered)
                .disabled(chat.state == .disconnected)
            }
            .controlSize(.regular)
        }
        .liquidCard()
    }

    private var roomsSection: some View {
        VStack(alignment: .leading, spacing: 9) {
            HStack {
                SectionLabel("Salas")
                Spacer()
                Button {
                    chat.listRooms()
                } label: {
                    Image(systemName: "arrow.clockwise")
                        .font(.system(size: 12, weight: .medium))
                }
                .buttonStyle(.plain)
                .foregroundStyle(.secondary)
                .disabled(!chat.canSend)
            }

            VStack(spacing: 4) {
                ForEach(chat.rooms, id: \.self) { room in
                    RoomRow(name: room, isSelected: room == chat.currentRoom) {
                        chat.joinRoom(named: room)
                    }
                    .disabled(!chat.canSend)
                }
            }

            HStack(spacing: 8) {
                LiquidInput(title: "Nova sala", text: $chat.roomName, systemImage: "plus.message")

                Button {
                    chat.createRoom()
                } label: {
                    Image(systemName: "plus")
                        .frame(width: 24)
                }
                .buttonStyle(.bordered)
                .disabled(!chat.canSend)
            }

            HStack(spacing: 8) {
                Button {
                    chat.listUsers()
                } label: {
                    Label("Usuarios", systemImage: "person.2.fill")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.bordered)
                .disabled(!chat.canSend)

                Button {
                    chat.leaveRoom()
                } label: {
                    Label("Lobby", systemImage: "house.fill")
                        .frame(maxWidth: .infinity)
                }
                .buttonStyle(.bordered)
                .disabled(!chat.canSend)
            }
            .controlSize(.small)
        }
        .liquidCard()
    }

    private var voiceFooter: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 10) {
                ZStack {
                    Circle()
                        .fill(.ultraThinMaterial)
                        .overlay { Circle().strokeBorder(.white.opacity(0.22), lineWidth: 0.75) }
                        .frame(width: 34, height: 34)
                    Image(systemName: chat.voiceEnabled ? "waveform.circle.fill" : "waveform.circle")
                        .font(.system(size: 18))
                        .foregroundStyle(chat.voiceEnabled ? Color.accentColor : .secondary)
                }

                VStack(alignment: .leading, spacing: 1) {
                    Text(chat.voiceEnabled ? "Voz preparada" : "Voz")
                        .font(.system(size: 12.5, weight: .semibold))
                    Text(chat.voiceEnabled ? "UDP registrado" : "Experimental")
                        .font(.system(size: 10.5))
                        .foregroundStyle(.secondary)
                }

                Spacer()

                Toggle("", isOn: Binding(
                    get: { chat.voiceEnabled },
                    set: { _ in chat.toggleVoice() }
                ))
                .toggleStyle(.switch)
                .disabled(!chat.canSend)
            }

            Text(chat.status)
                .font(.system(size: 11))
                .foregroundStyle(.secondary)
                .lineLimit(2)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .liquidCard(cornerRadius: 16)
    }

    private var detailView: some View {
        VStack(spacing: 0) {
            headerBar

            if chat.messages.isEmpty {
                emptyState
            } else {
                messagesList
            }

            composerBar
        }
    }

    private var headerBar: some View {
        HStack(spacing: 10) {
            ZStack {
                Circle()
                    .fill(Color.accentColor.opacity(0.16))
                    .frame(width: 28, height: 28)
                Image(systemName: "number")
                    .font(.system(size: 13, weight: .semibold))
                    .foregroundStyle(Color.accentColor)
            }

            VStack(alignment: .leading, spacing: 1) {
                Text(chat.currentRoom)
                    .font(.system(size: 17, weight: .semibold))
                Text(chat.state == .connected ? "Conectado em \(chat.host):5555" : "Servidor C aguardando conexao")
                    .font(.system(size: 11.5))
                    .foregroundStyle(.secondary)
            }

            Spacer()

            Button {
                chat.listRooms()
            } label: {
                Label("Salas", systemImage: "rectangle.3.group")
            }
            .buttonStyle(.bordered)
            .disabled(!chat.canSend)

            Button {
                chat.toggleVoice()
            } label: {
                Label(chat.voiceEnabled ? "Ao vivo" : "Voz", systemImage: chat.voiceEnabled ? "mic.fill" : "mic")
            }
            .buttonStyle(.borderedProminent)
            .disabled(!chat.canSend)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 11)
        .background(Color(NSColor.windowBackgroundColor))
        .overlay(alignment: .bottom) { Divider().opacity(0.45) }
    }

    private var messagesList: some View {
        ScrollViewReader { proxy in
            ScrollView {
                LazyVStack(spacing: 8) {
                    ForEach(chat.messages) { message in
                        MessageRow(message: message)
                            .id(message.id)
                    }
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
            }
            .onChange(of: chat.messages) { _, messages in
                if let last = messages.last {
                    withAnimation(.easeOut(duration: 0.18)) {
                        proxy.scrollTo(last.id, anchor: .bottom)
                    }
                }
            }
        }
    }

    private var emptyState: some View {
        VStack(spacing: 18) {
            Spacer()

            ZStack {
                Circle()
                    .fill(.ultraThinMaterial)
                    .overlay {
                        Circle()
                            .fill(LinearGradient(
                                colors: [.white.opacity(0.18), .white.opacity(0.02)],
                                startPoint: .topLeading,
                                endPoint: .bottomTrailing
                            ))
                        Circle()
                            .strokeBorder(.white.opacity(0.32), lineWidth: 0.75)
                    }
                    .frame(width: 82, height: 82)

                Image(systemName: "bubble.left.and.bubble.right")
                    .font(.system(size: 34, weight: .light))
                    .foregroundStyle(.secondary)
            }

            VStack(spacing: 6) {
                Text("Nenhuma mensagem ainda")
                    .font(.title2.weight(.semibold))
                Text("Conecte no servidor C e escolha uma sala para iniciar a conversa.")
                    .font(.callout)
                    .foregroundStyle(.secondary)
                    .multilineTextAlignment(.center)
            }

            HStack(spacing: 10) {
                glassChip("TCP 5555", icon: "network")
                glassChip("Salas", icon: "rectangle.3.group")
                glassChip("UDP Voz", icon: "waveform")
            }

            Spacer()
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private var composerBar: some View {
        HStack(spacing: 10) {
            HStack(spacing: 9) {
                Image(systemName: "text.bubble")
                    .foregroundStyle(.secondary)
                TextField("Mensagem ou comando", text: $chat.input)
                    .textFieldStyle(.plain)
                    .focused($messageFocused)
                    .font(.system(size: 14))
                    .onSubmit { chat.sendInput() }
            }
            .padding(.horizontal, 14)
            .padding(.vertical, 10)
            .glassCard(cornerRadius: 20)

            Button {
                chat.sendInput()
            } label: {
                Image(systemName: "paperplane.fill")
                    .frame(width: 34, height: 30)
            }
            .keyboardShortcut(.return, modifiers: [.command])
            .buttonStyle(.borderedProminent)
            .disabled(!chat.canSend)
        }
        .padding(.horizontal, 16)
        .padding(.vertical, 11)
        .background(Color(NSColor.windowBackgroundColor))
        .overlay(alignment: .top) { Divider().opacity(0.45) }
    }

    private func glassChip(_ label: String, icon: String) -> some View {
        VStack(spacing: 7) {
            Image(systemName: icon)
                .font(.title3)
            Text(label)
                .font(.caption2.weight(.medium))
        }
        .foregroundStyle(.secondary)
        .padding(.horizontal, 14)
        .padding(.vertical, 11)
        .glassCard(cornerRadius: 12)
    }
}

private struct SectionLabel: View {
    let text: String

    init(_ text: String) {
        self.text = text
    }

    var body: some View {
        Text(text)
            .font(.system(size: 12, weight: .semibold))
            .foregroundStyle(.secondary)
            .textCase(.uppercase)
            .tracking(0.4)
    }
}

private struct AppIconView: View {
    let size: CGFloat

    var body: some View {
        Group {
            if let image = NSImage(named: "KelpsChatIcon") ?? loadBundledIcon() {
                Image(nsImage: image)
                    .resizable()
                    .scaledToFill()
            } else {
                Image(systemName: "bubble.left.and.waveform")
                    .font(.system(size: size * 0.45, weight: .semibold))
                    .frame(width: size, height: size)
                    .background(.black, in: RoundedRectangle(cornerRadius: size * 0.23))
            }
        }
        .frame(width: size, height: size)
        .clipShape(RoundedRectangle(cornerRadius: size * 0.23, style: .continuous))
        .shadow(color: .black.opacity(0.18), radius: 5, y: 2)
    }

    private func loadBundledIcon() -> NSImage? {
        guard let url = Bundle.main.url(forResource: "KelpsChatIcon", withExtension: "png") else {
            return nil
        }
        return NSImage(contentsOf: url)
    }
}

private struct LiquidInput: View {
    let title: String
    @Binding var text: String
    let systemImage: String

    var body: some View {
        HStack(spacing: 8) {
            Image(systemName: systemImage)
                .font(.system(size: 12.5))
                .foregroundStyle(.secondary)
                .frame(width: 16)

            TextField(title, text: $text)
                .textFieldStyle(.plain)
                .font(.system(size: 13))
        }
        .padding(.horizontal, 11)
        .padding(.vertical, 8)
        .background {
            RoundedRectangle(cornerRadius: 11)
                .fill(Color.black.opacity(0.12))
        }
        .overlay {
            RoundedRectangle(cornerRadius: 11)
                .strokeBorder(Color.white.opacity(0.10), lineWidth: 0.75)
        }
    }
}

private struct StatusPill: View {
    let state: ConnectionState

    var body: some View {
        HStack(spacing: 6) {
            Circle()
                .fill(color)
                .frame(width: 7, height: 7)
            Text(state.title)
                .font(.system(size: 11, weight: .semibold, design: .rounded))
        }
        .foregroundStyle(.secondary)
        .padding(.horizontal, 8)
        .padding(.vertical, 4)
        .background(Color.secondary.opacity(0.14))
        .clipShape(Capsule())
    }

    private var color: Color {
        switch state {
        case .disconnected: return .secondary
        case .connecting: return .orange
        case .connected: return .green
        }
    }
}

private struct RoomRow: View {
    let name: String
    let isSelected: Bool
    let action: () -> Void
    @State private var isHovered = false

    var body: some View {
        Button(action: action) {
            HStack(spacing: 9) {
                Image(systemName: isSelected ? "bubble.left.and.bubble.right.fill" : "bubble.left")
                    .font(.system(size: 13))
                    .foregroundStyle(isSelected ? Color.accentColor : .secondary)
                    .frame(width: 17)

                Text(name)
                    .font(.system(size: 13.5, weight: isSelected ? .semibold : .medium))
                    .foregroundStyle(isSelected ? .primary : .secondary)
                    .lineLimit(1)

                Spacer()
            }
            .padding(.horizontal, 10)
            .padding(.vertical, 7)
            .background {
                RoundedRectangle(cornerRadius: 9)
                    .fill(isSelected ? Color.accentColor.opacity(0.12) : (isHovered ? Color.white.opacity(0.07) : .clear))
            }
        }
        .buttonStyle(.plain)
        .onHover { isHovered = $0 }
    }
}

private struct MessageRow: View {
    let message: ChatMessage
    @State private var isHovered = false

    var body: some View {
        HStack(alignment: .top, spacing: 10) {
            if message.isNotice {
                Image(systemName: "info.circle")
                    .font(.system(size: 14))
                    .foregroundStyle(.secondary)
                    .frame(width: 24, height: 24)
            } else {
                Circle()
                    .fill(message.isLocal ? Color.accentColor.opacity(0.85) : Color.secondary.opacity(0.35))
                    .frame(width: 24, height: 24)
                    .overlay {
                        Image(systemName: message.isLocal ? "person.fill" : "person")
                            .font(.system(size: 10, weight: .semibold))
                            .foregroundStyle(.white.opacity(0.9))
                    }
            }

            VStack(alignment: .leading, spacing: 4) {
                if message.isNotice {
                    Text(message.text)
                        .font(.system(size: 13))
                        .foregroundStyle(.secondary)
                        .textSelection(.enabled)
                } else {
                    Text(message.isLocal ? "Voce" : "Mensagem")
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(.secondary)
                    Text(message.text)
                        .font(.system(size: 14))
                        .foregroundStyle(.primary)
                        .textSelection(.enabled)
                }
            }

            Spacer()
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 10)
        .glassCard(cornerRadius: 12, isSelected: message.isLocal, isHovered: isHovered)
        .onHover { isHovered = $0 }
    }
}

private struct GlassCard: ViewModifier {
    var cornerRadius: CGFloat = 12
    var isSelected: Bool = false
    var isHovered: Bool = false

    func body(content: Content) -> some View {
        content
            .background {
                ZStack {
                    RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                        .fill(.ultraThinMaterial)
                    RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                        .fill(
                            LinearGradient(
                                colors: [
                                    Color.white.opacity(isHovered ? 0.17 : 0.09),
                                    Color.white.opacity(0.02)
                                ],
                                startPoint: .topLeading,
                                endPoint: .bottomTrailing
                            )
                        )
                    if isSelected {
                        RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                            .fill(Color.accentColor.opacity(0.08))
                    }
                }
            }
            .overlay {
                RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)
                    .strokeBorder(
                        LinearGradient(
                            colors: [
                                Color.white.opacity(isSelected ? 0.42 : 0.25),
                                Color.white.opacity(0.06)
                            ],
                            startPoint: .topLeading,
                            endPoint: .bottomTrailing
                        ),
                        lineWidth: 0.75
                    )
            }
            .shadow(color: .black.opacity(isHovered ? 0.10 : 0.05), radius: isHovered ? 7 : 3, y: 2)
    }
}

private extension View {
    func glassCard(cornerRadius: CGFloat = 12, isSelected: Bool = false, isHovered: Bool = false) -> some View {
        modifier(GlassCard(cornerRadius: cornerRadius, isSelected: isSelected, isHovered: isHovered))
    }

    func liquidCard(cornerRadius: CGFloat = 14) -> some View {
        padding(12)
            .glassCard(cornerRadius: cornerRadius)
    }
}
