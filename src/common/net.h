#ifndef KELPSCHAT_NET_H
#define KELPSCHAT_NET_H

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET socket_t;
typedef int socklen_t;
#define SOCKET_INVALID INVALID_SOCKET
#else
#include <netinet/in.h>
#include <sys/socket.h>
typedef int socket_t;
#define SOCKET_INVALID (-1)
#endif

#include <stddef.h>

int net_init(void);
void net_cleanup(void);
void net_close(socket_t sock);
int net_last_error(void);
int net_send_all(socket_t sock, const char *buffer, size_t length);
int net_send_text(socket_t sock, const char *text);
int net_recv_line(socket_t sock, char *buffer, size_t buffer_size);
socket_t net_create_server_socket(const char *port, int backlog);
socket_t net_create_udp_server_socket(const char *port);
socket_t net_connect_to_server(const char *host, const char *port);

#endif
