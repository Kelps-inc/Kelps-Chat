import AppKit
import Foundation
import Network
import UserNotifications

@MainActor
final class ChatViewModel: ObservableObject {

    // ── Connection inputs ────────────────────────────────────────────────────
    @Published var host     = "127.0.0.1"
    @Published var nickname = ""
    @Published var roomName = ""

    @Published var input = "" {
        didSet {
            if !input.isEmpty && input != oldValue && canSend {
                sendTypingIndicator()
            }
        }
    }

    // ── State ────────────────────────────────────────────────────────────────
    @Published var state: ConnectionState = .disconnected
    @Published var status = "Informe o IP do servidor e seu nickname."

    // ── Room chat ────────────────────────────────────────────────────────────
    @Published var messages: [ChatMessage] = []
    private var roomMessages: [String: [ChatMessage]] = [:]

    // ── Rooms / users ────────────────────────────────────────────────────────
    @Published var rooms:            [String]       = ["Lobby"]
    @Published var roomUserCounts:   [String: Int]  = ["Lobby": 0]
    @Published var currentRoom:      String         = "Lobby"
    @Published var currentRoomUsers: [String]       = []

    // ── DM conversations ─────────────────────────────────────────────────────
    /// Histórico completo por parceiro. Não usado diretamente pela View — use activeDMMessages.
    private var dmStore: [String: [ChatMessage]] = [:]

    /// Lista visível de mensagens da DM ativa. @Published garante re-render imediato.
    @Published var activeDMMessages: [ChatMessage] = []
    @Published var activeDM:        String?     = nil
    @Published var unreadDMs:       Set<String> = []

    var sortedDMPartners: [String] { dmStore.keys.sorted() }

    // Compatibilidade com sidebar que lista parceiros
    var dmConversations: [String: [ChatMessage]] { dmStore }

    // ── Voice ────────────────────────────────────────────────────────────────
    @Published var voiceEnabled  = false
    @Published var isMuted       = false
    @Published var voiceUsers: [String] = []
    @Published var speakingUsers: Set<String> = []

    // ── Typing indicator ─────────────────────────────────────────────────────
    @Published var typingUsers: [String] = []

    var canSend: Bool { state == .connected }

    // ── Private ──────────────────────────────────────────────────────────────
    private let port: UInt16 = 5555
    private var connection:      NWConnection?
    private var audioConnection: NWConnection?
    private let voice = VoiceEngine()

    private var speakingTimers: [String: Timer] = [:]
    private var syncTimer:      Timer?
    private var typingTimers:   [String: Timer] = [:]
    private var lastTypingSent: Date = .distantPast
    private var isReceivingHistory = false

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

        requestNotificationPermission()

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
        syncTimer?.invalidate(); syncTimer = nil
        voice.stop()
        audioConnection?.cancel(); connection?.cancel()
        connection = nil; audioConnection = nil
        voiceEnabled = false; isMuted = false
        voiceUsers = []; state = .disconnected
        currentRoom = "Lobby"; currentRoomUsers = []
        status = "Desconectado"
        clearSpeakingState(); clearTypingState()
        isReceivingHistory = false
        messages = []; roomMessages = [:]
        activeDM = nil
        // dmConversations and unreadDMs are kept — file-backed, survive reconnect
        if shouldAppend { appendNotice("Conexao encerrada.") }
    }

    // MARK: - DM

    func openDM(with partner: String) {
        if dmStore[partner] == nil {
            dmStore[partner] = loadDMHistory(partner: partner)
        }
        activeDM = partner
        unreadDMs.remove(partner)
        activeDMMessages = dmStore[partner] ?? []
    }

    // Chamado pelo usuário clicando num parceiro no sidebar — limpa badge
    func userOpenDM(with partner: String) {
        unreadDMs.remove(partner)
        openDM(with: partner)
    }

    func closeDM() {
        activeDM = nil
        activeDMMessages = []
    }

    func sendDMInput() {
        let text = input.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty, let partner = activeDM, canSend else { return }
        input = ""
        sendLine("/msg \(partner) \(text)")
        let msg = makeDMMessage(text: text, sender: nickname, isLocal: true)
        appendToDM(partner: partner, msg: msg)
        saveDMMessage(partner: partner, sender: nickname, body: text)
    }

    private func appendToDM(partner: String, msg: ChatMessage) {
        if dmStore[partner] == nil {
            dmStore[partner] = loadDMHistory(partner: partner)
        }
        dmStore[partner]!.append(msg)
        // Se a DM ativa é este parceiro, publica a nova lista diretamente
        if activeDM == partner {
            activeDMMessages = dmStore[partner]!
        }
    }

    private func makeDMMessage(text: String, sender: String, isLocal: Bool,
                                isHistory: Bool = false) -> ChatMessage {
        ChatMessage(text: text, isLocal: isLocal, isNotice: false,
                    isHistory: isHistory, isDirect: true, isSeparator: false, sender: sender)
    }

    // MARK: - DM persistence

    private var dmBaseDir: URL {
        let appSupport = FileManager.default.urls(
            for: .applicationSupportDirectory, in: .userDomainMask
        ).first ?? FileManager.default.temporaryDirectory
        let safeHost = host
            .trimmingCharacters(in: .whitespacesAndNewlines)
            .replacingOccurrences(of: ":", with: "_")
            .replacingOccurrences(of: "/", with: "_")
        let dir = appSupport.appendingPathComponent("KelpsChat/dms/\(safeHost)")
        try? FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        return dir
    }

    private func dmFile(partner: String) -> URL {
        dmBaseDir.appendingPathComponent("\(partner).log")
    }

    private func saveDMMessage(partner: String, sender: String, body: String) {
        let line = "\(sender): \(body)\n"
        guard let data = line.data(using: .utf8) else { return }
        let file = dmFile(partner: partner)
        if let handle = try? FileHandle(forWritingTo: file) {
            handle.seekToEndOfFile()
            handle.write(data)
            try? handle.close()
        } else {
            try? data.write(to: file)
        }
    }

    private func loadDMHistory(partner: String) -> [ChatMessage] {
        let file = dmFile(partner: partner)
        guard let content = try? String(contentsOf: file, encoding: .utf8) else { return [] }
        let rawLines = content.components(separatedBy: "\n").filter { !$0.isEmpty }
        guard !rawLines.isEmpty else { return [] }
        var msgs: [ChatMessage] = [.separator("Histórico")]
        for line in rawLines {
            if let idx = line.firstIndex(of: ":") {
                let sender = String(line[..<idx]).trimmingCharacters(in: .whitespaces)
                let body   = String(line[line.index(after: idx)...]).trimmingCharacters(in: .whitespaces)
                msgs.append(makeDMMessage(text: body, sender: sender,
                                          isLocal: sender == nickname, isHistory: true))
            }
        }
        msgs.append(.separator("Hoje"))
        return msgs
    }

    // MARK: - Speaking state

    private func setSpeaking(_ nick: String, on: Bool) {
        speakingTimers[nick]?.invalidate()
        if on {
            speakingUsers.insert(nick)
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

    private func clearSpeakingState() {
        speakingTimers.values.forEach { $0.invalidate() }
        speakingTimers.removeAll()
        speakingUsers.removeAll()
    }

    // MARK: - Typing indicator

    private func sendTypingIndicator() {
        let now = Date()
        guard now.timeIntervalSince(lastTypingSent) > 2.0 else { return }
        lastTypingSent = now
        sendLine("/digitando")
    }

    private func addTypingUser(_ nick: String) {
        typingTimers[nick]?.invalidate()
        if !typingUsers.contains(nick) { typingUsers.append(nick) }
        typingTimers[nick] = Timer.scheduledTimer(withTimeInterval: 3.0, repeats: false) { [weak self] _ in
            Task { @MainActor [weak self] in
                self?.typingUsers.removeAll { $0 == nick }
                self?.typingTimers.removeValue(forKey: nick)
            }
        }
    }

    private func clearTypingState() {
        typingTimers.values.forEach { $0.invalidate() }
        typingTimers.removeAll()
        typingUsers.removeAll()
    }

    // MARK: - Notifications

    private func requestNotificationPermission() {
        // Usa a versão async para evitar que a callback seja chamada numa fila de
        // background com isolamento @MainActor herdado — crash em Swift 6 runtime.
        Task {
            _ = try? await UNUserNotificationCenter.current()
                .requestAuthorization(options: [.alert, .sound, .badge])
        }
    }

    private func fireNotification(title: String, body: String) {
        let content = UNMutableNotificationContent()
        content.title = title
        content.body  = body
        content.sound = .default
        let req = UNNotificationRequest(identifier: UUID().uuidString,
                                        content: content, trigger: nil)
        UNUserNotificationCenter.current().add(req, withCompletionHandler: nil)
    }

    // MARK: - Commands / Sending

    func sendInput() {
        let text = input.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        input = ""
        if text == "/sair" { sendLine(text); disconnect(); return }

        // Route /msg /pm /privado to DM panel
        let parts = text.split(separator: " ", maxSplits: 2).map(String.init)
        if parts.count >= 3 {
            let cmd = parts[0].lowercased()
            if ["/msg", "/pm", "/privado"].contains(cmd) {
                let partner = parts[1]
                let body    = parts[2]
                sendLine(text)
                let msg = makeDMMessage(text: body, sender: nickname, isLocal: true)
                appendToDM(partner: partner, msg: msg)
                saveDMMessage(partner: partner, sender: nickname, body: body)
                // Abre o painel DM automaticamente para o remetente
                openDM(with: partner)
                return
            }
        }

        sendLine(text)
        if !text.hasPrefix("/") {
            appendToRoom(currentRoom, ChatMessage(
                text: text, isLocal: true, isNotice: false,
                isHistory: false, isDirect: false, isSeparator: false, sender: nickname
            ))
            typingUsers.removeAll { $0 == nickname }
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

    func leaveRoom()    { sendLine("/sair-sala") }
    func listRooms()    { sendLine("/salas") }
    func listUsers()    { sendLine("/usuarios") }
    func showStats()    { sendLine("/stats") }

    // MARK: - Voice

    func toggleVoice() {
        if voiceEnabled {
            voice.stop()
            sendLine("/voz off")
            audioConnection?.cancel(); audioConnection = nil
            voiceEnabled = false; voiceUsers = []
            clearSpeakingState()
            appendNotice("Voz desligada.")
        } else {
            sendLine("/voz on")
            startAudioConnection()
        }
    }

    func toggleMute() {
        isMuted.toggle()
        if isMuted { setSpeaking(nickname, on: false) }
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
            syncTimer?.invalidate(); syncTimer = nil
            state  = .disconnected
            status = "Falha: \(e.localizedDescription)"
            appendNotice("Falha na conexao: \(e.localizedDescription)")
        case .cancelled:
            syncTimer?.invalidate(); syncTimer = nil
            state = .disconnected
        default:
            break
        }
    }

    private func startSyncTimer() {
        syncTimer?.invalidate()
        syncTimer = Timer.scheduledTimer(withTimeInterval: 7.0, repeats: true) { [weak self] _ in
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
                Task { @MainActor [weak self] in self?.handleIncoming(text) }
            }
            if err == nil && !done {
                self?.receiveLoop(on: conn)
            } else {
                Task { @MainActor [weak self] in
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

        // ── Histórico: marcadores ──────────────────────────────────────────
        if line == "[servidor] --- Historico da sala ---" {
            isReceivingHistory = true; return
        }
        if line == "[servidor] --- Fim do historico ---" {
            isReceivingHistory = false
            if !(roomMessages[currentRoom]?.isEmpty ?? true) {
                appendToRoom(currentRoom, .separator("Hoje"))
            }
            return
        }

        // ── Indicador de digitação ─────────────────────────────────────────
        if line.hasPrefix("[servidor] Digitando:") {
            let nick = String(line.dropFirst("[servidor] Digitando:".count))
                .trimmingCharacters(in: .whitespacesAndNewlines)
            if !nick.isEmpty && nick != nickname { addTypingUser(nick) }
            return
        }

        // ── Mensagem privada recebida ─────────────────────────────────────
        if line.hasPrefix("[privado] ") {
            let sender = extractPrivateSender(line)
            let body   = extractPrivateBody(line)
            guard !sender.isEmpty else { return }
            let msg = makeDMMessage(text: body, sender: sender, isLocal: false)
            appendToDM(partner: sender, msg: msg)
            saveDMMessage(partner: sender, sender: sender, body: body)
            // Marca como não lida ANTES de abrir — openDM limpa se o parceiro já é o ativo
            if activeDM != sender { unreadDMs.insert(sender) }
            openDM(with: sender)
            fireNotification(title: "Mensagem direta de \(sender)", body: body)
            return
        }

        // ── Suprimir confirmação de envio de DM ───────────────────────────
        if line.hasPrefix("[servidor] Privado enviado para ") { return }

        // ── Erros de DM → mostra no painel DM se estiver aberto ──────────
        if line.hasPrefix("[servidor] Usuario nao encontrado") ||
           line.hasPrefix("[servidor] Voce nao pode enviar mensagem privada") ||
           line.hasPrefix("[servidor] Uso: /msg") {
            if activeDM != nil {
                let errMsg = ChatMessage(
                    text: line.replacingOccurrences(of: "[servidor] ", with: ""),
                    isLocal: false, isNotice: true,
                    isHistory: false, isDirect: false, isSeparator: false, sender: ""
                )
                activeDMMessages.append(errMsg)
            }
            return
        }

        // ── Rooms list ────────────────────────────────────────────────────
        if line.hasPrefix("[servidor] Salas: ") { parseRoomsList(line); return }

        // ── Users list ────────────────────────────────────────────────────
        if line.hasPrefix("[servidor] Usuarios em ") { parseUsersList(line); return }

        // ── Voice participants list ────────────────────────────────────────
        if line.hasPrefix("[servidor] Voz em ") { parseVoiceUsersList(line); return }

        // ── Room join ─────────────────────────────────────────────────────
        if line.hasPrefix("[servidor] Voce entrou na sala ") {
            let room = line
                .replacingOccurrences(of: "[servidor] Voce entrou na sala ", with: "")
                .trimmingCharacters(in: CharacterSet(charactersIn: ".\n "))
            didEnterRoom(room)
        } else if line.hasPrefix("[servidor] Sala criada: ") {
            let roomPart = line
                .replacingOccurrences(of: "[servidor] Sala criada: ", with: "")
                .components(separatedBy: ".").first ?? ""
            didEnterRoom(roomPart)
        } else if line.hasPrefix("[servidor] Voce voltou para o Lobby") ||
                  line.hasPrefix("[servidor] Voce ja esta no Lobby") {
            didEnterRoom("Lobby")
        }

        if line == "[servidor] Voce entrou no Lobby. Use /ajuda para ver comandos." {
            currentRoom = "Lobby"; currentRoomUsers = []; autoRefresh()
        }

        updateUsersFromNotice(line)
        updateVoiceUsersFromNotice(line)

        if line.hasPrefix("[servidor] Voz pronta no UDP") { return }

        appendRemote(line)
    }

    private func didEnterRoom(_ room: String) {
        let trimmed = room.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return }
        currentRoom = trimmed
        if !rooms.contains(trimmed) { rooms.append(trimmed) }
        currentRoomUsers = []
        clearTypingState()
        isReceivingHistory = false
        messages = roomMessages[trimmed] ?? []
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
        let raw = line.replacingOccurrences(of: "[servidor] Salas: ", with: "")
        let pairs: [(String, Int)] = raw
            .split(separator: " ")
            .compactMap { token -> (String, Int)? in
                guard let op = token.firstIndex(of: "("),
                      let cp = token.firstIndex(of: ")") else { return nil }
                let name  = String(token[..<op])
                let count = Int(token[token.index(after: op)..<cp]) ?? 0
                return name.isEmpty ? nil : (name, count)
            }
        guard !pairs.isEmpty else { return }
        rooms          = pairs.map(\.0)
        roomUserCounts = Dictionary(uniqueKeysWithValues: pairs)
        if !rooms.contains(currentRoom) { rooms.insert(currentRoom, at: 0) }
    }

    private func parseUsersList(_ line: String) {
        let after = line.replacingOccurrences(of: "[servidor] Usuarios em ", with: "")
        guard let colon = after.firstIndex(of: ":") else { return }
        let usersStr = String(after[after.index(after: colon)...])
        currentRoomUsers = usersStr.split(separator: " ").map(String.init).filter { !$0.isEmpty }
    }

    private func parseVoiceUsersList(_ line: String) {
        let after = line.replacingOccurrences(of: "[servidor] Voz em ", with: "")
        guard let colon = after.firstIndex(of: ":") else { return }
        let usersStr = String(after[after.index(after: colon)...])
        voiceUsers = usersStr.split(separator: " ").map(String.init).filter { !$0.isEmpty }
    }

    private func updateUsersFromNotice(_ line: String) {
        if line.hasPrefix("[servidor] ") && line.hasSuffix(" entrou na sala.") {
            let nick = extractNick(from: line, suffix: " entrou na sala.")
            if !nick.isEmpty && !currentRoomUsers.contains(nick) { currentRoomUsers.append(nick) }
            autoRefresh()
        } else if line.hasPrefix("[servidor] ") && line.hasSuffix(" entrou no Lobby.") {
            let nick = extractNick(from: line, suffix: " entrou no Lobby.")
            if currentRoom == "Lobby" && !nick.isEmpty && !currentRoomUsers.contains(nick) {
                currentRoomUsers.append(nick)
            }
            autoRefresh()
        } else if line.hasPrefix("[servidor] ") && line.hasSuffix(" saiu da sala.") {
            let nick = extractNick(from: line, suffix: " saiu da sala.")
            currentRoomUsers.removeAll { $0 == nick }
            voiceUsers.removeAll { $0 == nick }
            typingUsers.removeAll { $0 == nick }
            setSpeaking(nick, on: false); autoRefresh()
        } else if line.hasPrefix("[servidor] ") && line.hasSuffix(" saiu do chat.") {
            let nick = extractNick(from: line, suffix: " saiu do chat.")
            currentRoomUsers.removeAll { $0 == nick }
            voiceUsers.removeAll { $0 == nick }
            typingUsers.removeAll { $0 == nick }
            setSpeaking(nick, on: false); autoRefresh()
        }
    }

    private func updateVoiceUsersFromNotice(_ line: String) {
        if line.hasPrefix("[servidor] ") && line.hasSuffix(" entrou no chat de voz.") {
            let nick = extractNick(from: line, suffix: " entrou no chat de voz.")
            if !nick.isEmpty && !voiceUsers.contains(nick) { voiceUsers.append(nick) }
        } else if line.hasPrefix("[servidor] ") && line.hasSuffix(" saiu do chat de voz.") {
            let nick = extractNick(from: line, suffix: " saiu do chat de voz.")
            voiceUsers.removeAll { $0 == nick }
            setSpeaking(nick, on: false)
        }
    }

    private func extractNick(from line: String, suffix: String) -> String {
        line.replacingOccurrences(of: "[servidor] ", with: "")
            .replacingOccurrences(of: suffix, with: "")
            .trimmingCharacters(in: .whitespacesAndNewlines)
    }

    private func extractPrivateSender(_ line: String) -> String {
        // "[privado] sender -> voce: body"
        let rest = String(line.dropFirst("[privado] ".count))
        if let arrow = rest.range(of: " -> ") {
            return String(rest[..<arrow.lowerBound]).trimmingCharacters(in: .whitespaces)
        }
        return rest.components(separatedBy: ":").first?.trimmingCharacters(in: .whitespaces) ?? ""
    }

    private func extractPrivateBody(_ line: String) -> String {
        let rest = String(line.dropFirst("[privado] ".count))
        guard let colon = rest.firstIndex(of: ":") else { return rest }
        return String(rest[rest.index(after: colon)...]).trimmingCharacters(in: .whitespaces)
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
                let nick    = self.nickname.trimmingCharacters(in: .whitespacesAndNewlines)
                let payload = Data("KCVOICE \(nick)".utf8)
                udp.send(content: payload, completion: .contentProcessed { _ in })
                self.voiceEnabled = true
                if !self.voiceUsers.contains(nick) { self.voiceUsers.append(nick) }
                self.appendNotice("Voz ativada – capturando audio em tempo real.")
                self.voice.onSendPacket = { [weak self] data in
                    guard let self, !self.isMuted else { return }
                    self.sendAudioPacket(data)
                }
                self.voice.onSpeakingChanged = { [weak self] isSpeaking in
                    guard let self else { return }
                    guard !self.isMuted else { self.setSpeaking(self.nickname, on: false); return }
                    self.setSpeaking(self.nickname, on: isSpeaking)
                }
                self.voice.onRemoteSpeaking = { [weak self] nick in
                    guard let self else { return }
                    if !self.voiceUsers.contains(nick) { self.voiceUsers.append(nick) }
                    self.setSpeaking(nick, on: true)
                }
                self.voice.start()
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.25) { [weak self] in
                    self?.refreshVoiceUsers()
                }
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
                Task { @MainActor [weak self] in self?.voice.receivePacket(data) }
            }
            if err == nil {
                Task { @MainActor [weak self] in self?.udpReceiveLoop(on: conn) }
            }
        }
    }

    // MARK: - Private: Helpers

    private func appendRemote(_ text: String) {
        var sender     = ""
        var targetRoom = currentRoom

        if text.hasPrefix("[") && !text.hasPrefix("[servidor]") {
            if let bracket = text.firstIndex(of: "]"),
               let colon  = text.firstIndex(of: ":"), colon > bracket {
                let room = String(text[text.index(after: text.startIndex)..<bracket])
                if !room.isEmpty { targetRoom = room }
                let afterBracket = String(text[text.index(after: bracket)...])
                sender = afterBracket.components(separatedBy: ":")
                    .first?.trimmingCharacters(in: .whitespaces) ?? ""
            }
        }

        if !sender.isEmpty {
            typingUsers.removeAll { $0 == sender }
            typingTimers[sender]?.invalidate()
            typingTimers.removeValue(forKey: sender)
        }

        let isNotice = text.hasPrefix("[servidor]")
        if !isNotice && !sender.isEmpty && sender != nickname && !NSApp.isActive {
            fireNotification(title: "\(sender) em #\(targetRoom)",
                             body: extractMessageBody(text))
        }

        let msg = ChatMessage(
            text: text, isLocal: false, isNotice: isNotice,
            isHistory: isReceivingHistory, isDirect: false, isSeparator: false, sender: sender
        )
        appendToRoom(targetRoom, msg)
    }

    private func extractMessageBody(_ text: String) -> String {
        guard let bracket = text.firstIndex(of: "]") else { return text }
        let rest = String(text[text.index(after: bracket)...]).trimmingCharacters(in: .whitespaces)
        guard let colon = rest.firstIndex(of: ":") else { return rest }
        return String(rest[rest.index(after: colon)...]).trimmingCharacters(in: .whitespaces)
    }

    private func appendToRoom(_ room: String, _ msg: ChatMessage) {
        if roomMessages[room] == nil { roomMessages[room] = [] }
        roomMessages[room]!.append(msg)
        if room == currentRoom { messages.append(msg) }
    }

    private func appendNotice(_ text: String) {
        let msg = ChatMessage(text: text, isLocal: false, isNotice: true,
                              isHistory: false, isDirect: false, isSeparator: false, sender: "")
        appendToRoom(currentRoom, msg)
    }
}
