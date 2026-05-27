#ifndef _WIN32
#define _POSIX_C_SOURCE 200112L
#endif

#include "net.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define close_socket closesocket
#else
#include <netdb.h>
#include <unistd.h>
#define close_socket close
#endif

int net_init(void)
{
#ifdef _WIN32
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data);
#else
    signal(SIGPIPE, SIG_IGN);
    return 0;
#endif
}

void net_cleanup(void)
{
#ifdef _WIN32
    WSACleanup();
#endif
}

void net_close(socket_t sock)
{
    if (sock != SOCKET_INVALID) {
        close_socket(sock);
    }
}

int net_last_error(void)
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

int net_send_all(socket_t sock, const char *buffer, size_t length)
{
    size_t sent_total = 0;

    while (sent_total < length) {
        int sent = send(sock, buffer + sent_total, (int)(length - sent_total), 0);
        if (sent <= 0) {
            return -1;
        }
        sent_total += (size_t)sent;
    }

    return 0;
}

int net_send_text(socket_t sock, const char *text)
{
    return net_send_all(sock, text, strlen(text));
}

int net_recv_line(socket_t sock, char *buffer, size_t buffer_size)
{
    size_t used = 0;

    if (buffer_size == 0) {
        return -1;
    }

    while (used + 1 < buffer_size) {
        char c;
        int received = recv(sock, &c, 1, 0);

        if (received <= 0) {
            if (used == 0) {
                return received;
            }
            break;
        }

        if (c == '\r') {
            continue;
        }

        if (c == '\n') {
            break;
        }

        buffer[used++] = c;
    }

    buffer[used] = '\0';
    return (int)used;
}

socket_t net_create_server_socket(const char *port, int backlog)
{
    struct addrinfo hints;
    struct addrinfo *result = NULL;
    struct addrinfo *current = NULL;
    socket_t server_socket = SOCKET_INVALID;
    int yes = 1;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    if (getaddrinfo(NULL, port, &hints, &result) != 0) {
        return SOCKET_INVALID;
    }

    for (current = result; current != NULL; current = current->ai_next) {
        server_socket = socket(current->ai_family, current->ai_socktype, current->ai_protocol);
        if (server_socket == SOCKET_INVALID) {
            continue;
        }

        setsockopt(server_socket, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));

        if (bind(server_socket, current->ai_addr, (int)current->ai_addrlen) == 0) {
            break;
        }

        net_close(server_socket);
        server_socket = SOCKET_INVALID;
    }

    freeaddrinfo(result);

    if (server_socket == SOCKET_INVALID) {
        return SOCKET_INVALID;
    }

    if (listen(server_socket, backlog) != 0) {
        net_close(server_socket);
        return SOCKET_INVALID;
    }

    return server_socket;
}

socket_t net_create_udp_server_socket(const char *port)
{
    struct addrinfo hints;
    struct addrinfo *result = NULL;
    struct addrinfo *current = NULL;
    socket_t udp_socket = SOCKET_INVALID;
    int yes = 1;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = AI_PASSIVE;

    if (getaddrinfo(NULL, port, &hints, &result) != 0) {
        return SOCKET_INVALID;
    }

    for (current = result; current != NULL; current = current->ai_next) {
        udp_socket = socket(current->ai_family, current->ai_socktype, current->ai_protocol);
        if (udp_socket == SOCKET_INVALID) {
            continue;
        }

        setsockopt(udp_socket, SOL_SOCKET, SO_REUSEADDR, (const char *)&yes, sizeof(yes));

        if (bind(udp_socket, current->ai_addr, (int)current->ai_addrlen) == 0) {
            break;
        }

        net_close(udp_socket);
        udp_socket = SOCKET_INVALID;
    }

    freeaddrinfo(result);
    return udp_socket;
}

socket_t net_connect_to_server(const char *host, const char *port)
{
    struct addrinfo hints;
    struct addrinfo *result = NULL;
    struct addrinfo *current = NULL;
    socket_t client_socket = SOCKET_INVALID;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(host, port, &hints, &result) != 0) {
        return SOCKET_INVALID;
    }

    for (current = result; current != NULL; current = current->ai_next) {
        client_socket = socket(current->ai_family, current->ai_socktype, current->ai_protocol);
        if (client_socket == SOCKET_INVALID) {
            continue;
        }

        if (connect(client_socket, current->ai_addr, (int)current->ai_addrlen) == 0) {
            break;
        }

        net_close(client_socket);
        client_socket = SOCKET_INVALID;
    }

    freeaddrinfo(result);
    return client_socket;
}
