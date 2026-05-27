/**
 * net.h — Camada de abstração de rede multiplataforma (TCP/UDP)
 *
 * Fornece uma API uniforme de sockets que funciona tanto em sistemas
 * POSIX (Linux, macOS) quanto no Windows (Winsock2), ocultando as
 * diferenças de nomes de tipos e de funções entre as duas plataformas.
 *
 * ─── Portabilidade ───────────────────────────────────────────────────────
 *  • Windows : usa Winsock2 (winsock2.h + ws2tcpip.h); socket_t = SOCKET
 *  • POSIX   : usa BSD sockets (<sys/socket.h>);        socket_t = int
 *
 *  A macro SOCKET_INVALID representa o descritor inválido em cada
 *  plataforma (INVALID_SOCKET no Windows, -1 no POSIX).
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#ifndef KELPSCHAT_NET_H
#define KELPSCHAT_NET_H

/* ── Tipos e cabeçalhos específicos da plataforma ────────────────────────── */

#ifdef _WIN32
    /* Windows: inclui Winsock2 antes de qualquer <windows.h> genérico. */
    #define WIN32_LEAN_AND_MEAN
    #include <winsock2.h>
    #include <ws2tcpip.h>   /* getaddrinfo, inet_pton etc. */

    /** Tipo de descritor de socket no Windows (SOCKET = uintptr_t). */
    typedef SOCKET socket_t;

    /** socklen_t não existe no Winsock; usa-se int. */
    typedef int socklen_t;

    /** Valor sentinela de socket inválido no Windows. */
    #define SOCKET_INVALID INVALID_SOCKET
#else
    /* POSIX: cabeçalhos padrão de sockets BSD. */
    #include <netinet/in.h>   /* sockaddr_in, IPPROTO_* */
    #include <sys/socket.h>   /* socket, bind, listen, accept, connect… */

    /** Tipo de descritor de socket no POSIX (inteiro). */
    typedef int socket_t;

    /** Valor sentinela de socket inválido no POSIX. */
    #define SOCKET_INVALID (-1)
#endif

#include <stddef.h>   /* size_t */

/* ── Funções de inicialização e limpeza ──────────────────────────────────── */

/**
 * net_init — Inicializa a subsistema de rede da plataforma.
 *
 * No Windows, chama WSAStartup(2.2).
 * No POSIX, instala SIG_IGN para SIGPIPE (evita crash ao escrever em
 * sockets fechados pelo par remoto).
 *
 * @return  0 em sucesso, valor não-zero em falha.
 */
int net_init(void);

/**
 * net_cleanup — Libera recursos globais de rede.
 *
 * No Windows, chama WSACleanup(). Sem efeito no POSIX.
 * Deve ser chamado antes de encerrar o processo.
 */
void net_cleanup(void);

/* ── Operações sobre descritores individuais ─────────────────────────────── */

/**
 * net_close — Fecha um socket de forma segura.
 *
 * Ignora silenciosamente o valor SOCKET_INVALID.
 * Mapeia para closesocket() no Windows e close() no POSIX.
 *
 * @param sock  Socket a fechar.
 */
void net_close(socket_t sock);

/**
 * net_last_error — Retorna o código de erro mais recente da rede.
 *
 * @return  WSAGetLastError() no Windows, errno no POSIX.
 */
int net_last_error(void);

/* ── Envio de dados ──────────────────────────────────────────────────────── */

/**
 * net_send_all — Envia exatamente `length` bytes pelo socket.
 *
 * Repete chamadas a send() até que todos os bytes tenham sido enviados,
 * tratando envios parciais (comportamento normal em sockets de stream).
 *
 * @param sock    Socket de destino.
 * @param buffer  Dados a enviar.
 * @param length  Número de bytes a enviar.
 * @return        0 em sucesso, -1 em erro de rede.
 */
int net_send_all(socket_t sock, const char *buffer, size_t length);

/**
 * net_send_text — Envia uma string terminada em '\0' pelo socket.
 *
 * Atalho para net_send_all(sock, text, strlen(text)).
 *
 * @param sock  Socket de destino.
 * @param text  String a enviar (sem incluir o '\0').
 * @return      0 em sucesso, -1 em erro de rede.
 */
int net_send_text(socket_t sock, const char *text);

/* ── Recebimento de dados ────────────────────────────────────────────────── */

/**
 * net_recv_line — Lê uma linha do socket até encontrar '\n' ou encher o buffer.
 *
 * Lê um byte por vez e descarta '\r', permitindo lidar com terminações de
 * linha no estilo Windows (CR+LF) e POSIX (LF).
 * O '\n' delimitador não é incluído no buffer resultante.
 * Sempre termina o buffer com '\0'.
 *
 * @param sock         Socket de origem.
 * @param buffer       Buffer de saída.
 * @param buffer_size  Tamanho do buffer em bytes (inclui espaço para '\0').
 * @return             Número de bytes escritos em buffer (>= 0),
 *                     0 se a conexão foi encerrada, -1 em erro de rede.
 */
int net_recv_line(socket_t sock, char *buffer, size_t buffer_size);

/* ── Criação de sockets de servidor ──────────────────────────────────────── */

/**
 * net_create_server_socket — Cria, vincula e coloca em modo listen um socket TCP.
 *
 * Usa getaddrinfo() com AF_INET (IPv4) e AI_PASSIVE para escutar em todas
 * as interfaces. Ativa SO_REUSEADDR para permitir reinicialização rápida
 * do servidor sem esperar o TIME_WAIT do TCP expirar.
 *
 * @param port     String com o número da porta (ex.: "5555").
 * @param backlog  Tamanho da fila de conexões pendentes.
 * @return         Socket pronto para accept(), ou SOCKET_INVALID em falha.
 */
socket_t net_create_server_socket(const char *port, int backlog);

/**
 * net_create_udp_server_socket — Cria e vincula um socket UDP de servidor.
 *
 * Usado para receber e retransmitir pacotes de áudio (voz) entre clientes.
 * Como o UDP é sem estado, não há listen() nem accept().
 *
 * @param port  String com o número da porta (ex.: "5555").
 * @return      Socket UDP pronto para recvfrom()/sendto(),
 *              ou SOCKET_INVALID em falha.
 */
socket_t net_create_udp_server_socket(const char *port);

/* ── Conexão do cliente ──────────────────────────────────────────────────── */

/**
 * net_connect_to_server — Resolve o host e estabelece uma conexão TCP.
 *
 * Tenta AF_UNSPEC (IPv4 e IPv6) para máxima compatibilidade.
 * Itera sobre os resultados de getaddrinfo() até uma conexão ter sucesso.
 *
 * @param host  Endereço IP ou nome de host do servidor.
 * @param port  String com o número da porta (ex.: "5555").
 * @return      Socket conectado, ou SOCKET_INVALID em falha.
 */
socket_t net_connect_to_server(const char *host, const char *port);

#endif /* KELPSCHAT_NET_H */
