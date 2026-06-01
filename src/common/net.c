#define _WIN32_WINNT 0x0600
/**
 * net.c — Implementação da camada de abstração de rede multiplataforma
 *
 * Implementa as funções declaradas em net.h, fornecendo uma API única
 * de sockets que funciona em POSIX (Linux, macOS) e Windows (Winsock2).
 *
 * Estratégia de portabilidade:
 *   - A macro _POSIX_C_SOURCE 200112L habilita getaddrinfo() e demais
 *     extensões POSIX.1-2001 em compiladores que exigem declaração
 *     explícita (ex.: GCC com -std=c99).
 *   - No Windows, close() sobre sockets é chamado de closesocket();
 *     a macro close_socket abstrai essa diferença de nome.
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

/* Habilita getaddrinfo(), freeaddrinfo() e AI_PASSIVE no POSIX. */
#ifndef _WIN32
    #define _POSIX_C_SOURCE 200112L
#endif

#include "net.h"

#include <errno.h>    /* errno                            */
#include <signal.h>   /* signal, SIG_IGN, SIGPIPE         */
#include <stdio.h>    /* perror, fprintf                  */
#include <stdlib.h>   /* NULL                             */
#include <string.h>   /* memset, strlen                   */

/* ── Cabeçalhos e alias dependentes da plataforma ────────────────────────── */

#ifdef _WIN32
    /* No Windows, fechar um socket usa closesocket() em vez de close(). */
    #define close_socket closesocket
#else
    #include <netdb.h>    /* getaddrinfo, freeaddrinfo, addrinfo */
    #include <unistd.h>   /* close                               */
    #define close_socket close
#endif

/* ═══════════════════════════════════════════════════════════════════════════
 * net_init — Inicializa a subsistema de rede
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * No Windows inicia o Winsock 2.2 (obrigatório antes de qualquer chamada
 * de socket).
 *
 * No POSIX, instala SIG_IGN para o sinal SIGPIPE: quando um cliente
 * fecha a conexão e o servidor tenta enviar mais dados, o SO geraria
 * SIGPIPE encerrando o processo; ao ignorar o sinal, a chamada send()
 * simplesmente retorna -1 com errno == EPIPE, permitindo tratamento limpo.
 */
int net_init(void)
{
#ifdef _WIN32
    WSADATA data;
    /* MAKEWORD(2, 2) solicita a versão 2.2 do Winsock. */
    return WSAStartup(MAKEWORD(2, 2), &data);
#else
    signal(SIGPIPE, SIG_IGN);
    return 0;
#endif
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_cleanup — Libera recursos globais de rede
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Encerra o Winsock no Windows (necessário para liberar recursos internos
 * da DLL ws2_32.dll). No POSIX é uma operação nula.
 */
void net_cleanup(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_close — Fecha um descritor de socket com segurança
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Verifica se o socket é válido antes de fechar, evitando erros caso a
 * função seja chamada com SOCKET_INVALID (ex.: após falha de criação).
 */
void net_close(socket_t sock)
{
    if (sock != SOCKET_INVALID) {
        close_socket(sock);
    }
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_last_error — Código de erro mais recente da rede
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Abstrai a diferença entre WSAGetLastError() (Windows) e errno (POSIX).
 * Útil para exibir códigos de erro em mensagens de diagnóstico.
 */
int net_last_error(void)
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_send_all — Envia exatamente `length` bytes pelo socket TCP
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Sockets de stream (TCP) podem enviar apenas parte dos dados solicitados
 * em uma chamada a send() — comportamento chamado de "short write". Esta
 * função repete o envio até que todos os bytes sejam transmitidos ou
 * ocorra um erro irrecuperável.
 *
 * O cast para (int) no terceiro argumento de send() é necessário para
 * compatibilidade com a API do Winsock, que declara o parâmetro como int.
 */
int net_send_all(socket_t sock, const char *buffer, size_t length)
{
    size_t sent_total = 0;

    while (sent_total < length) {
        int sent = send(sock, buffer + sent_total, (int)(length - sent_total), 0);

        if (sent <= 0) {
            /* sent == 0 indica fechamento; sent < 0 indica erro. */
            return -1;
        }

        sent_total += (size_t)sent;
    }

    return 0;  /* todos os bytes enviados com sucesso */
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_send_text — Atalho para enviar uma string terminada em '\0'
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Calcula o comprimento da string com strlen() e delega para net_send_all().
 * O '\0' terminador não é transmitido — as mensagens do protocolo usam '\n'
 * como delimitador de linha.
 */
int net_send_text(socket_t sock, const char *text)
{
    return net_send_all(sock, text, strlen(text));
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_recv_line — Lê uma linha inteira do socket
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Lê um byte de cada vez para detectar o '\n' delimitador de forma simples.
 * Embora menos eficiente que ler blocos maiores, é seguro e fácil de
 * entender, adequado para um servidor de chat com pouca carga por cliente.
 *
 * O '\r' (carriage return) é descartado para suportar terminações de linha
 * Windows (CR+LF = '\r' + '\n') sem exigir tratamento no chamador.
 *
 * O buffer resultante é sempre terminado em '\0' e não contém o '\n'.
 */
int net_recv_line(socket_t sock, char *buffer, size_t buffer_size)
{
    size_t used = 0;

    /* Buffer com tamanho zero não pode armazenar nem o '\0' terminal. */
    if (buffer_size == 0) {
        return -1;
    }

    /* Lê até buffer_size-1 caracteres para reservar espaço ao '\0'. */
    while (used + 1 < buffer_size) {
        char c;
        int received = recv(sock, &c, 1, 0);

        if (received <= 0) {
            /* 0 = conexão encerrada; <0 = erro de rede. */
            if (used == 0) {
                return received;   /* nenhum byte lido: propaga o código */
            }
            break;   /* dados parciais: retorna o que foi lido */
        }

        if (c == '\r') {
            continue;  /* ignora CR; espera o LF a seguir */
        }

        if (c == '\n') {
            break;     /* delimitador encontrado: encerra a leitura */
        }

        buffer[used++] = c;
    }

    buffer[used] = '\0';   /* sempre termina com '\0' */
    return (int)used;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_create_server_socket — Cria socket TCP, vincula e entra em listen
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Usa getaddrinfo() com AI_PASSIVE para obter o endereço de escuta
 * (equivalente a INADDR_ANY), iterando pelos resultados até o bind()
 * ter sucesso. AF_INET força IPv4.
 *
 * SO_REUSEADDR permite reutilizar a porta imediatamente após o servidor
 * ser encerrado, sem aguardar o expirar do estado TIME_WAIT do TCP
 * (costuma durar 2 × MSL ≈ 60 s sem essa opção).
 */
socket_t net_create_server_socket(const char *port, int backlog)
{
    struct addrinfo hints;
    struct addrinfo *result  = NULL;
    struct addrinfo *current = NULL;
    socket_t server_socket   = SOCKET_INVALID;
    int yes = 1;

    /* Configura os critérios de busca de endereço. */
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;      /* apenas IPv4            */
    hints.ai_socktype = SOCK_STREAM;  /* TCP                    */
    hints.ai_flags    = AI_PASSIVE;   /* escutar em 0.0.0.0     */

    if (getaddrinfo(NULL, port, &hints, &result) != 0) {
        return SOCKET_INVALID;
    }

    /* Itera sobre os endereços retornados até um socket ser criado. */
    for (current = result; current != NULL; current = current->ai_next) {
        server_socket = socket(current->ai_family,
                               current->ai_socktype,
                               current->ai_protocol);
        if (server_socket == SOCKET_INVALID) {
            continue;  /* tenta o próximo endereço */
        }

        /* Permite reutilização imediata da porta após reinicialização. */
        setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR,
                   (const char *)&yes, sizeof(yes));

        if (bind(server_socket, current->ai_addr,
                 (int)current->ai_addrlen) == 0) {
            break;  /* bind bem-sucedido */
        }

        /* bind falhou: fecha e tenta o próximo endereço. */
        net_close(server_socket);
        server_socket = SOCKET_INVALID;
    }

    freeaddrinfo(result);

    if (server_socket == SOCKET_INVALID) {
        return SOCKET_INVALID;
    }

    /* Ativa o modo de escuta com a fila de conexões especificada. */
    if (listen(server_socket, backlog) != 0) {
        net_close(server_socket);
        return SOCKET_INVALID;
    }

    return server_socket;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_create_udp_server_socket — Cria socket UDP e vincula à porta
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Cria um socket sem conexão (SOCK_DGRAM) para o serviço de voz.
 * Como UDP é sem estado, não há listen() nem accept(); o servidor apenas
 * chama recvfrom() para receber datagramas de qualquer cliente e sendto()
 * para retransmiti-los.
 *
 * Usa a mesma porta do TCP (5555 por padrão); o SO os distingue pelo
 * protocolo (IPPROTO_UDP vs IPPROTO_TCP).
 */
socket_t net_create_udp_server_socket(const char *port)
{
    struct addrinfo hints;
    struct addrinfo *result  = NULL;
    struct addrinfo *current = NULL;
    socket_t udp_socket      = SOCKET_INVALID;
    int yes = 1;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_INET;     /* IPv4                           */
    hints.ai_socktype = SOCK_DGRAM;  /* UDP (datagramas sem conexão)   */
    hints.ai_flags    = AI_PASSIVE;  /* escutar em todas as interfaces */

    if (getaddrinfo(NULL, port, &hints, &result) != 0) {
        return SOCKET_INVALID;
    }

    for (current = result; current != NULL; current = current->ai_next) {
        udp_socket = socket(current->ai_family,
                            current->ai_socktype,
                            current->ai_protocol);
        if (udp_socket == SOCKET_INVALID) {
            continue;
        }

        setsockopt(udp_socket, SOL_SOCKET, SO_REUSEADDR,
                   (const char *)&yes, sizeof(yes));

        if (bind(udp_socket, current->ai_addr,
                 (int)current->ai_addrlen) == 0) {
            break;
        }

        net_close(udp_socket);
        udp_socket = SOCKET_INVALID;
    }

    freeaddrinfo(result);
    return udp_socket;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * net_connect_to_server — Resolve o host e conecta via TCP
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Tenta AF_UNSPEC (IPv4 e IPv6) para que o cliente funcione mesmo que o
 * servidor esteja acessível apenas por IPv6. A iteração sobre os resultados
 * de getaddrinfo() garante que a primeira interface disponível seja usada.
 */
socket_t net_connect_to_server(const char *host, const char *port)
{
    struct addrinfo hints;
    struct addrinfo *result  = NULL;
    struct addrinfo *current = NULL;
    socket_t client_socket   = SOCKET_INVALID;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;    /* aceita IPv4 e IPv6 */
    hints.ai_socktype = SOCK_STREAM;  /* TCP                */

    if (getaddrinfo(host, port, &hints, &result) != 0) {
        return SOCKET_INVALID;
    }

    for (current = result; current != NULL; current = current->ai_next) {
        client_socket = socket(current->ai_family,
                               current->ai_socktype,
                               current->ai_protocol);
        if (client_socket == SOCKET_INVALID) {
            continue;
        }

        /* Tenta estabelecer a conexão TCP (three-way handshake). */
        if (connect(client_socket, current->ai_addr,
                    (int)current->ai_addrlen) == 0) {
            break;  /* conexão estabelecida */
        }

        net_close(client_socket);
        client_socket = SOCKET_INVALID;
    }

    freeaddrinfo(result);
    return client_socket;
}
