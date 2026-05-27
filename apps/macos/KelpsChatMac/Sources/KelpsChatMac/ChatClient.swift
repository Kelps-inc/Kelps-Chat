import Foundation
import Network

@MainActor
final class ChatViewModel: ObservableObject {
    @Published var host = "127.0.0.1"
    @Published var nickname = ""
    @Published var roomName = ""
    @Published var input = ""
    @Published var messages: [ChatMessage] = []
    @Published var state: ConnectionState = .disconnected
    @Published var voiceEnabled = false
    @Published var currentRoom = "Lobby"
    @Published var rooms: [String] = ["Lobby"]
    @Published var status = "Informe o IP do servidor e seu nickname."

    private let port: UInt16 = 5555
    private var connection: NWConnection?
    private var audioConnection: NWConnection?

    var canSend: Bool {
        state == .connected
    }

    func connect() {
        let cleanHost = host.trimmingCharacters(in: .whitespacesAndNewlines)
        let cleanNick = nickname.trimmingCharacters(in: .whitespacesAndNewlines)

        guard !cleanHost.isEmpty else {
            status = "Informe o IP ou host do servidor."
            return
        }

        guard !cleanNick.isEmpty else {
            status = "Informe um nickname."
            return
        }

        disconnect(appendNotice: false)
        state = .connecting
        status = "Conectando em \(cleanHost):\(port)..."
        appendNotice("Conectando em \(cleanHost):\(port)")

        let endpointHost = NWEndpoint.Host(cleanHost)
        let endpointPort = NWEndpoint.Port(rawValue: port)!
        let conn = NWConnection(host: endpointHost, port: endpointPort, using: .tcp)
        connection = conn

        conn.stateUpdateHandler = { [weak self] newState in
            Task { @MainActor in
                self?.handleConnectionState(newState, nickname: cleanNick)
            }
        }

        receiveLoop(on: conn)
        conn.start(queue: .global(qos: .userInitiated))
    }

    func disconnect(appendNotice shouldAppend: Bool = true) {
        connection?.cancel()
        audioConnection?.cancel()
        connection = nil
        audioConnection = nil
        voiceEnabled = false
        state = .disconnected
        status = "Desconectado"

        if shouldAppend {
            appendNotice("Conexao encerrada.")
        }
    }

    func sendInput() {
        let text = input.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty else { return }
        input = ""
        sendLine(text)

        if text == "/sair" {
            disconnect()
        } else if !text.hasPrefix("/") {
            messages.append(ChatMessage(text: text, isLocal: true, isNotice: false))
        }
    }

    func sendLine(_ line: String) {
        guard let connection else { return }
        let payload = Data((line + "\n").utf8)
        connection.send(content: payload, completion: .contentProcessed { [weak self] error in
            if let error {
                Task { @MainActor in
                    self?.appendNotice("Falha ao enviar: \(error.localizedDescription)")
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

    func joinRoom() {
        let name = roomName.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !name.isEmpty else { return }
        joinRoom(named: name)
    }

    func joinRoom(named name: String) {
        sendLine("/entrar \(name)")
        roomName = ""
    }

    func listRooms() {
        sendLine("/salas")
    }

    func leaveRoom() {
        sendLine("/sair-sala")
    }

    func listUsers() {
        sendLine("/usuarios")
    }

    func toggleVoice() {
        if voiceEnabled {
            audioConnection?.cancel()
            audioConnection = nil
            voiceEnabled = false
            appendNotice("Voz desligada neste app.")
            return
        }

        sendLine("/voz on")
        registerAudioEndpoint()
    }

    private func handleConnectionState(_ newState: NWConnection.State, nickname: String) {
        switch newState {
        case .ready:
            state = .connected
            status = "Conectado em \(host):\(port)"
            appendNotice("Conectado.")
            sendLine(nickname)
        case .failed(let error):
            state = .disconnected
            status = "Falha: \(error.localizedDescription)"
            appendNotice("Falha na conexao: \(error.localizedDescription)")
        case .cancelled:
            state = .disconnected
        default:
            break
        }
    }

    nonisolated private func receiveLoop(on conn: NWConnection) {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 4096) { [weak self] data, _, isComplete, error in
            if let data, !data.isEmpty, let text = String(data: data, encoding: .utf8) {
                Task { @MainActor in
                    self?.handleIncoming(text)
                }
            }

            if error == nil && !isComplete {
                self?.receiveLoop(on: conn)
            } else {
                Task { @MainActor in
                    self?.state = .disconnected
                    self?.status = "Conexao encerrada pelo servidor."
                }
            }
        }
    }

    private func handleIncoming(_ text: String) {
        let lines = text
            .split(separator: "\n", omittingEmptySubsequences: true)
            .map(String.init)

        for line in lines {
            if line == "Digite seu nickname:" {
                continue
            }
            updateRoomState(from: line)
            appendRemote(line)
        }
    }

    private func updateRoomState(from line: String) {
        if line.hasPrefix("[servidor] Salas: ") {
            let raw = line.replacingOccurrences(of: "[servidor] Salas: ", with: "")
            let parsed = raw
                .split(separator: " ")
                .compactMap { item -> String? in
                    guard let paren = item.firstIndex(of: "(") else { return nil }
                    return String(item[..<paren])
                }
            if !parsed.isEmpty {
                rooms = parsed
            }
            return
        }

        if line.hasPrefix("[servidor] Voce entrou na sala ") {
            currentRoom = line
                .replacingOccurrences(of: "[servidor] Voce entrou na sala ", with: "")
                .replacingOccurrences(of: ".", with: "")
            if !rooms.contains(currentRoom) {
                rooms.append(currentRoom)
            }
            return
        }

        if line == "[servidor] Voce voltou para o Lobby." {
            currentRoom = "Lobby"
        }
    }

    private func registerAudioEndpoint() {
        let endpointHost = NWEndpoint.Host(host.trimmingCharacters(in: .whitespacesAndNewlines))
        let endpointPort = NWEndpoint.Port(rawValue: port)!
        let params = NWParameters.udp
        let udp = NWConnection(host: endpointHost, port: endpointPort, using: params)
        audioConnection = udp

        udp.stateUpdateHandler = { [weak self] newState in
            Task { @MainActor in
                if case .ready = newState {
                    let nick = self?.nickname.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
                    let payload = Data("KCVOICE \(nick)".utf8)
                    udp.send(content: payload, completion: .contentProcessed { _ in })
                    self?.voiceEnabled = true
                    self?.appendNotice("Voz registrada no backend UDP. Captura de audio vira a proxima etapa.")
                }
            }
        }

        udp.start(queue: .global(qos: .userInitiated))
    }

    private func appendRemote(_ text: String) {
        messages.append(ChatMessage(text: text, isLocal: false, isNotice: text.hasPrefix("[servidor]")))
    }

    private func appendNotice(_ text: String) {
        messages.append(ChatMessage(text: text, isLocal: false, isNotice: true))
    }
}
