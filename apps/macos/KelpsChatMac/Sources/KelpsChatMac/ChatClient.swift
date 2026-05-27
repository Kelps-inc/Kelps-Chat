import Foundation
import Network

@MainActor
final class ChatViewModel: ObservableObject {

    // ── Connection inputs ────────────────────────────────────────────────────
    @Published var host     = "127.0.0.1"
    @Published var nickname = ""
    @Published var roomName = ""
    @Published var input    = ""

    // ── State ────────────────────────────────────────────────────────────────
    @Published var state: ConnectionState = .disconnected
    @Published var status = "Informe o IP do servidor e seu nickname."

    // ── Chat ─────────────────────────────────────────────────────────────────
    @Published var messages: [ChatMessage] = []

    // ── Rooms / users ────────────────────────────────────────────────────────
    @Published var rooms:            [String]       = ["Lobby"]
    @Published var roomUserCounts:   [String: Int]  = ["Lobby": 0]
    @Published var currentRoom:      String         = "Lobby"
    @Published var currentRoomUsers: [String]       = []

    // ── Voice ────────────────────────────────────────────────────────────────
    @Published var voiceEnabled  = false
    @Published var isMuted       = false
    @Published var voiceUsers: [String] = []

    /// Nick de cada usuário que está falando agora.
    /// Atualizado pelo VoiceEngine (local) e pelo parsing dos pacotes UDP (remoto).
    @Published var speakingUsers: Set<String> = []

    var canSend: Bool { state == .connected }

    // ── Private ──────────────────────────────────────────────────────────────
    private let port: UInt16 = 5555
    private var connection:      NWConnection?
    private var audioConnection: NWConnection?
    private let voice = VoiceEngine()

    /// Timers de silêncio por usuário remoto.
    /// Cada pacote recebido reinicia o timer; quando ele dispara (800 ms sem
    /// pacotes) o usuário é removido de speakingUsers.
    private var speakingTimers: [String: Timer] = [:]

    /// Timer de sincronização periódica — garante que o painel de usuários
    /// e salas seja atualizado mesmo quando um aviso de desconexão é perdido
    /// (ex.: desconexão abrupta sem FIN TCP ou notificação do servidor).
    private var syncTimer: Timer?

    // MARK: - Connection

    func connect() {
        let cleanHost = host.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanNick = nickname.trimmingCharacters(in: .whitespacesAndNewlines)

        guard !cleanHost.isEmpty else { status = "Informe o IP do servidor."; return }
        guard !cleanNick.isEmpty else { status = "Informe um nickname.";      return }

        disconnect(appendNotice: false)
        state  = .connecting
        status = "Conectando em \(cleanHost):\(port)…"
        appendNotice("Conectando em \(cleanHost):\(port)")

        let conn = NWConnection(
            host: NWEndpoint.Host(cleanHost),
            port: NWEndpoint.Port(rawValue: port)!,
            using: .tcp
        )
        connection = conn

        conn.stateUpdateHandler = { [weak self] s in
            Task { @MainActor in self?.handleTCPState(s, nick: cleanNick) }
        }

        receiveLoop(on: conn)
        conn.start(queue: .global(qos: .userInitiated))
    }

    func disconnect(appendNotice shouldAppend: Bool = true) {
        syncTimer?.invalidate()
        syncTimer = nil
        voice.stop()
        audioConnection?.cancel()
        connection?.cancel()
        connection       = nil
        audioConnection  = nil
        voiceEnabled     = false
        isMuted          = false
        voiceUsers       = []
        state            = .disconnected
        currentRoom      = "Lobby"
        currentRoomUsers = []
        status           = "Desconectado"
        clearSpeakingState()
        if shouldAppend { appendNotice("Conexao encerrada.") }
    }

    // MARK: - Speaking state

    /// Marca ou desmarca um usuário como falando.
    ///
    /// Para o usuário local (isSpeaking = true/false) o estado é aplicado
    /// diretamente.  Para usuários remotos chamamos sempre com `on: true` e
    /// deixamos um timer de 800 ms apagar o estado se nenhum novo pacote chegar.
    private func setSpeaking(_ nick: String, on: Bool) {
        speakingTimers[nick]?.invalidate()
        if on {
            speakingUsers.insert(nick)
            // Timer de silêncio: remove o nick se ficar 800 ms sem pacotes
            speakingTimers[nick] = Timer.scheduledTimer(
                withTimeInterval: 0.8, repeats: false
            ) { [weak self] _ in
                Task { @MainActor [weak self] in
                    self?.speakingUsers.remove(nick)
                    self?.speakingTimers.removeValue(forKey: nick)
                }
            }
        } else {
            speakingUsers.remove(nick)
            speakingTimers.removeValue(forKey: nick)
        }
    }

    /// Remove todos os estados de fala e cancela os timers pendentes.
    private func clearSpeakingState() {
        speakingTimers.values.forEach { $0.invalidate() }
        speakingTimers.removeAll()
        speakingUsers.removeAll()
    }

    // MARK: - Commands / Sending

    func sendInput() {
        let text = input.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        input = ""

        if text == "/sair" { sendLine(text); disconnect(); return }

        sendLine(text)

        if !text.hasPrefix("/") {
            messages.append(ChatMessage(
                text: text, isLocal: true, isNotice: false, sender: nickname
            ))
        }
    }

    func sendLine(_ line: String) {
        guard let conn = connection else { return }
        let payload = Data((line + "\n").utf8)
        conn.send(content: payload, completion: .contentProcessed { [weak self] err in
            if let err {
                Task { @MainActor in
                    self?.appendNotice("Falha ao enviar: \(err.localizedDescription)")
                }
            }
        })
    }

    func createRoom() {
        let name = roomName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty else { return }
        sendLine("/criar \(name)")
        roomName = ""
    }

    func joinRoom(named name: String) {
        guard name != currentRoom else { return }
        sendLine("/entrar \(name)")
    }

    func leaveRoom() { sendLine("/sair-sala") }

    func listRooms() { sendLine("/salas") }

    func listUsers() { sendLine("/usuarios") }

    // MARK: - Voice

    func toggleVoice() {
        if voiceEnabled {
            voice.stop()
            sendLine("/voz off")
            audioConnection?.cancel()
            audioConnection = nil
            voiceEnabled    = false
            voiceUsers.removeAll()
            clearSpeakingState()
            appendNotice("Voz desligada.")
        } else {
            sendLine("/voz on")
            startAudioConnection()
        }
    }

    func toggleMute() {
        isMuted.toggle()
        if isMuted {
            setSpeaking(nickname, on: false)
        }
    }

    func refreshVoiceUsers() { sendLine("/voz usuarios") }

    // MARK: - Private: TCP

    private func handleTCPState(_ s: NWConnection.State, nick: String) {
        switch s {
        case .ready:
            state  = .connected
            status = "Conectado em \(host):\(port)"
            appendNotice("Conectado.")
            sendLine(nick)
            startSyncTimer()
        case .failed(let e):
            syncTimer?.invalidate()
            syncTimer = nil
            state  = .disconnected
            status = "Falha: \(e.localizedDescription)"
            appendNotice("Falha na conexao: \(e.localizedDescription)")
        case .cancelled:
            syncTimer?.invalidate()
            syncTimer = nil
            state  = .disconnected
        default:
            break
        }
    }

    /// Inicia um timer que atualiza a lista de usuários e salas a cada 7 segundos.
    /// Isso garante que o painel lateral fique correto mesmo quando um aviso de
    /// desconexão do servidor é perdido (ex.: queda de rede abrupta no par).
    private func startSyncTimer() {
        syncTimer?.invalidate()
        syncTimer = Timer.scheduledTimer(withTimeInterval: 7.0, repeats: true) { [weak self] _ in
            // Timer callbacks não rodam no MainActor; despacha explicitamente.
            Task { @MainActor [weak self] in
                guard let self, self.canSend else { return }
                self.listRooms()
                self.listUsers()
            }
        }
    }

    nonisolated private func receiveLoop(on conn: NWConnection) {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 4096) { [weak self] data, _, done, err in
            if let data, !data.isEmpty, let text = String(data: data, encoding: .utf8) {
                Task { @MainActor in self?.handleIncoming(text) }
            }
            if err == nil && !done {
                self?.receiveLoop(on: conn)
            } else {
                Task { @MainActor in
                    self?.state  = .disconnected
                    self?.status = "Conexao encerrada pelo servidor."
                }
            }
        }
    }

    private func handleIncoming(_ text: String) {
        for line in text.split(separator: "\n", omittingEmptySubsequences: true).map(String.init) {
            if line == "Digite seu nickname:" { continue }
            processLine(line)
        }
    }

    // MARK: - Private: Line processing

    private func processLine(_ line: String) {

        // ── Rooms list ──────────────────────────────────────────────────────
        if line.hasPrefix("[servidor] Salas: ") {
            parseRoomsList(line)
            return   // don't echo to chat
        }

        // ── Users list ──────────────────────────────────────────────────────
        if line.hasPrefix("[servidor] Usuarios em ") {
            parseUsersList(line)
            return   // don't echo to chat
        }

        // ── Voice participants list ─────────────────────────────────────────
        if line.hasPrefix("[servidor] Voz em ") {
            parseVoiceUsersList(line)
            return
        }

        // ── Room join ───────────────────────────────────────────────────────
        if line.hasPrefix("[servidor] Voce entrou na sala ") {
            let room = line
                .replacingOccurrences(of: "[servidor] Voce entrou na sala ", with: "")
                .trimmingCharacters(in: CharacterSet(charactersIn: ".\n "))
            didEnterRoom(room)
        } else if line.hasPrefix("[servidor] Sala criada: ") {
            // "Sala criada: X. Voce entrou nela."
            let roomPart = line
                .replacingOccurrences(of: "[servidor] Sala criada: ", with: "")
                .components(separatedBy: ".")
                .first ?? ""
            didEnterRoom(roomPart)
        } else if line.hasPrefix("[servidor] Voce voltou para o Lobby") ||
                  line.hasPrefix("[servidor] Voce ja esta no Lobby") {
            didEnterRoom("Lobby")
        }

        // ── Welcome into lobby (first join) ─────────────────────────────────
        if line == "[servidor] Voce entrou no Lobby. Use /ajuda para ver comandos." {
            currentRoom = "Lobby"
            currentRoomUsers = []
            autoRefresh()
        }

        // ── Peer join/leave notices ──────────────────────────────────────────
        updateUsersFromNotice(line)
        updateVoiceUsersFromNotice(line)

        // ── Suppress voice-setup mechanics from main chat ────────────────────
        if line.hasPrefix("[servidor] Voz pronta no UDP") { return }

        appendRemote(line)
    }

    private func didEnterRoom(_ room: String) {
        let trimmed = room.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        currentRoom = trimmed
        if !rooms.contains(trimmed) { rooms.append(trimmed) }
        currentRoomUsers = []
        autoRefresh()
    }

    private func autoRefresh() {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in
            guard self?.canSend == true else { return }
            self?.listRooms()
            self?.listUsers()
        }
    }

    // MARK: - Private: Parsing

    private func parseRoomsList(_ line: String) {
        // "[servidor] Salas: Lobby(3) Sala1(1)"
        let raw = line.replacingOccurrences(of: "[servidor] Salas: ", with: "")
        let pairs: [(String, Int)] = raw
            .split(separator: " ")
            .compactMap { token -> (String, Int)? in
                guard let openParen = token.firstIndex(of: "("),
                      let closeParen = token.firstIndex(of: ")") else { return nil }
                let name  = String(token[..<openParen])
                let count = Int(token[token.index(after: openParen)..<closeParen]) ?? 0
                return name.isEmpty ? nil : (name, count)
            }
        guard !pairs.isEmpty else { return }
        rooms          = pairs.map(\.0)
        roomUserCounts = Dictionary(uniqueKeysWithValues: pairs)

        // Make sure current room is in list
        if !rooms.contains(currentRoom) { rooms.insert(currentRoom, at: 0) }
    }

    private func parseUsersList(_ line: String) {
        // "[servidor] Usuarios em Lobby: davi alice "
        let afterPrefix = line.replacingOccurrences(of: "[servidor] Usuarios em ", with: "")
        guard let colon = afterPrefix.firstIndex(of: ":") else { return }
        let usersStr = String(afterPrefix[afterPrefix.index(after: colon)...])
        currentRoomUsers = usersStr
            .split(separator: " ")
            .map(String.init)
            .filter { !$0.isEmpty }
    }

    private func parseVoiceUsersList(_ line: String) {
        // "[servidor] Voz em Lobby: davi alice "
        let afterPrefix = line.replacingOccurrences(of: "[servidor] Voz em ", with: "")
        guard let colon = afterPrefix.firstIndex(of: ":") else { return }
        let usersStr = String(afterPrefix[afterPrefix.index(after: colon)...])
        voiceUsers = usersStr
            .split(separator: " ")
            .map(String.init)
            .filter { !$0.isEmpty }
    }

    private func updateUsersFromNotice(_ line: String) {
        // Joined current room
        if line.hasPrefix("[servidor] ") && line.hasSuffix(" entrou na sala.") {
            let nick = extractNick(from: line, suffix: " entrou na sala.")
            if !nick.isEmpty && !currentRoomUsers.contains(nick) {
                currentRoomUsers.append(nick)
            }
            // Refresh counts
            autoRefresh()
        }

        // Returned to lobby
        else if line.hasPrefix("[servidor] ") && line.hasSuffix(" entrou no Lobby.") {
            let nick = extractNick(from: line, suffix: " entrou no Lobby.")
            if currentRoom == "Lobby" && !nick.isEmpty && !currentRoomUsers.contains(nick) {
                currentRoomUsers.append(nick)
            }
            autoRefresh()
        }

        // Left current room
        else if line.hasPrefix("[servidor] ") && line.hasSuffix(" saiu da sala.") {
            let nick = extractNick(from: line, suffix: " saiu da sala.")
            currentRoomUsers.removeAll { $0 == nick }
            voiceUsers.removeAll { $0 == nick }
            setSpeaking(nick, on: false)
            autoRefresh()
        }

        // Disconnected
        else if line.hasPrefix("[servidor] ") && line.hasSuffix(" saiu do chat.") {
            let nick = extractNick(from: line, suffix: " saiu do chat.")
            currentRoomUsers.removeAll { $0 == nick }
            voiceUsers.removeAll { $0 == nick }
            setSpeaking(nick, on: false)
            autoRefresh()
        }
    }

    private func updateVoiceUsersFromNotice(_ line: String) {
        if line.hasPrefix("[servidor] ") && line.hasSuffix(" entrou no chat de voz.") {
            let nick = extractNick(from: line, suffix: " entrou no chat de voz.")
            if !nick.isEmpty && !voiceUsers.contains(nick) {
                voiceUsers.append(nick)
            }
        } else if line.hasPrefix("[servidor] ") && line.hasSuffix(" saiu do chat de voz.") {
            let nick = extractNick(from: line, suffix: " saiu do chat de voz.")
            voiceUsers.removeAll { $0 == nick }
            setSpeaking(nick, on: false)
        }
    }

    private func extractNick(from line: String, suffix: String) -> String {
        line
            .replacingOccurrences(of: "[servidor] ", with: "")
            .replacingOccurrences(of: suffix, with: "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    // MARK: - Private: Audio UDP

    private func startAudioConnection() {
        let cleanHost = host.trimmingCharacters(in: .whitespacesAndNewlines)
        let udp = NWConnection(
            host: NWEndpoint.Host(cleanHost),
            port: NWEndpoint.Port(rawValue: port)!,
            using: .udp
        )
        audioConnection = udp

        udp.stateUpdateHandler = { [weak self] s in
            Task { @MainActor in
                guard let self, case .ready = s else { return }
                // Register endpoint with server
                let nick    = self.nickname.trimmingCharacters(in: .whitespacesAndNewlines)
                let payload = Data("KCVOICE \(nick)".utf8)
                udp.send(content: payload, completion: .contentProcessed { _ in })

                self.voiceEnabled = true
                if !self.voiceUsers.contains(nick) {
                    self.voiceUsers.append(nick)
                }
                self.appendNotice("Voz ativada – capturando audio em tempo real.")

                // Wire voice engine to send over UDP
                self.voice.onSendPacket = { [weak self] data in
                    guard let self, !self.isMuted else { return }
                    self.sendAudioPacket(data)
                }

                // Indicador de fala — usuário local
                self.voice.onSpeakingChanged = { [weak self] isSpeaking in
                    guard let self else { return }
                    guard !self.isMuted else {
                        self.setSpeaking(self.nickname, on: false)
                        return
                    }
                    if isSpeaking {
                        self.setSpeaking(self.nickname, on: true)
                    } else {
                        self.setSpeaking(self.nickname, on: false)
                    }
                }

                // Indicador de fala — usuários remotos
                self.voice.onRemoteSpeaking = { [weak self] nick in
                    guard let self else { return }
                    if !self.voiceUsers.contains(nick) {
                        self.voiceUsers.append(nick)
                    }
                    self.setSpeaking(nick, on: true)
                }

                self.voice.start()
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in
                    self?.refreshVoiceUsers()
                }

                // Start receiving remote audio
                self.udpReceiveLoop(on: udp)
            }
        }

        udp.start(queue: .global(qos: .userInitiated))
    }

    private func sendAudioPacket(_ data: Data) {
        audioConnection?.send(content: data, completion: .contentProcessed { _ in })
    }

    private func udpReceiveLoop(on conn: NWConnection) {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 1500) { [weak self] data, _, _, err in
            if let data, !data.isEmpty {
                Task { @MainActor in self?.voice.receivePacket(data) }
            }
            if err == nil {
                Task { @MainActor in self?.udpReceiveLoop(on: conn) }
            }
        }
    }

    // MARK: - Private: Helpers

    private func appendRemote(_ text: String) {
        // Parse "[RoomName] nick: message" format to extract sender
        var sender = ""
        var displayText = text
        if text.hasPrefix("[") && !text.hasPrefix("[servidor]") {
            if let bracket = text.firstIndex(of: "]"),
               let colon  = text.firstIndex(of: ":"),
               colon > bracket {
                let afterBracket = String(text[text.index(after: bracket)...])
                sender = afterBracket
                    .components(separatedBy: ":")
                    .first?
                    .trimmingCharacters(in: .whitespaces) ?? ""
                displayText = text
            }
        }
        messages.append(ChatMessage(
            text:    displayText,
            isLocal: false,
            isNotice: text.hasPrefix("[servidor]"),
            sender:  sender
        ))
    }

    private func appendNotice(_ text: String) {
        messages.append(ChatMessage(text: text, isLocal: false, isNotice: true, sender: ""))
    }
}
