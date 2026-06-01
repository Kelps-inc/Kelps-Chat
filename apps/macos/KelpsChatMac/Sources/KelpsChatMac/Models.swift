import Foundation

struct ChatMessage: Identifiable, Equatable {
    let id          = UUID()
    let text:        String
    let isLocal:     Bool
    let isNotice:    Bool
    let isHistory:   Bool
    let isDirect:    Bool
    let isSeparator: Bool
    let sender:      String
    let createdAt    = Date()

    static func separator(_ label: String) -> ChatMessage {
        ChatMessage(text: label, isLocal: false, isNotice: false,
                    isHistory: false, isDirect: false, isSeparator: true, sender: "")
    }
}

enum ConnectionState: Equatable {
    case disconnected, connecting, connected

    var title: String {
        switch self {
        case .disconnected: return "Desconectado"
        case .connecting:   return "Conectando"
        case .connected:    return "Conectado"
        }
    }
}
