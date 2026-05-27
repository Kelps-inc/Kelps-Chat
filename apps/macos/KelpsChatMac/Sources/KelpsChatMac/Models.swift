import Foundation

struct ChatMessage: Identifiable, Equatable {
    let id        = UUID()
    let text:       String
    let isLocal:    Bool
    let isNotice:   Bool
    let sender:     String   // empty for notices / local messages
    let createdAt   = Date()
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
