#include "server.h"

#include "net.h"
#include "protocol.h"
#include "thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Client {
    int active;
    socket_t socket;
    char nick[KC_MAX_NICK];
    thread_t thread;
} Client;

static Client clients[KC_MAX_CLIENTS];
static mutex_t clients_mutex;

static void broadcast_message(const char *message, const Client *sender)
{
    int i;

    mutex_lock(&clients_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (!clients[i].active) {
            continue;
        }

        if (sender != NULL && &clients[i] == sender) {
            continue;
        }

        if (net_send_text(clients[i].socket, message) != 0) {
            printf("Falha ao enviar mensagem para %s\n", clients[i].nick);
        }
    }
    mutex_unlock(&clients_mutex);
}

static Client *add_client(socket_t socket)
{
    int i;
    Client *client = NULL;

    mutex_lock(&clients_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (!clients[i].active) {
            clients[i].active = 1;
            clients[i].socket = socket;
            clients[i].nick[0] = '\0';
            client = &clients[i];
            break;
        }
    }
    mutex_unlock(&clients_mutex);

    return client;
}

static void remove_client(Client *client)
{
    mutex_lock(&clients_mutex);
    client->active = 0;
    client->socket = SOCKET_INVALID;
    client->nick[0] = '\0';
    mutex_unlock(&clients_mutex);
}

static void sanitize_nick(char *nick)
{
    size_t i;

    protocol_trim_newline(nick);

    for (i = 0; nick[i] != '\0'; i++) {
        if (nick[i] == ' ' || nick[i] == '\t' || nick[i] == ':') {
            nick[i] = '_';
        }
    }

    if (nick[0] == '\0') {
        snprintf(nick, KC_MAX_NICK, "anonimo");
    }
}

static int looks_like_http_request(const char *line)
{
    return strncmp(line, "GET ", 4) == 0 ||
           strncmp(line, "POST ", 5) == 0 ||
           strncmp(line, "HEAD ", 5) == 0 ||
           strncmp(line, "PUT ", 4) == 0 ||
           strncmp(line, "DELETE ", 7) == 0;
}

static thread_return_t THREAD_CALL handle_client(void *arg)
{
    Client *client = (Client *)arg;
    char message[KC_MAX_MESSAGE];
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int received;

    if (net_send_text(client->socket, "Digite seu nickname:\n") != 0) {
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }

    received = net_recv_line(client->socket, client->nick, sizeof(client->nick));
    if (received <= 0) {
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }

    if (looks_like_http_request(client->nick)) {
        net_send_text(client->socket, "KelpsChat usa TCP texto puro. Conecte com o cliente do projeto.\n");
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }

    sanitize_nick(client->nick);
    snprintf(notice, sizeof(notice), "%s entrou no chat.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    printf("%s", packet);
    broadcast_message(packet, client);
    net_send_text(client->socket, "[servidor] Voce entrou no chat. Use /sair para encerrar.\n");

    while (client->active) {
        received = net_recv_line(client->socket, message, sizeof(message));
        if (received <= 0) {
            break;
        }

        protocol_trim_newline(message);
        if (message[0] == '\0') {
            continue;
        }

        if (protocol_is_quit_command(message)) {
            break;
        }

        protocol_format_chat(packet, sizeof(packet), client->nick, message);
        printf("%s", packet);
        broadcast_message(packet, client);
    }

    snprintf(notice, sizeof(notice), "%s saiu do chat.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    printf("%s", packet);
    broadcast_message(packet, client);

    net_close(client->socket);
    remove_client(client);
    return THREAD_RETURN;
}

int server_run(const char *port)
{
    socket_t server_socket;

    if (net_init() != 0) {
        fprintf(stderr, "Erro ao inicializar rede.\n");
        return 1;
    }

    if (mutex_init(&clients_mutex) != 0) {
        fprintf(stderr, "Erro ao inicializar mutex.\n");
        net_cleanup();
        return 1;
    }

    server_socket = net_create_server_socket(port, KC_MAX_CLIENTS);
    if (server_socket == SOCKET_INVALID) {
        fprintf(stderr, "Erro ao abrir servidor na porta %s. Codigo: %d\n", port, net_last_error());
        mutex_destroy(&clients_mutex);
        net_cleanup();
        return 1;
    }

    printf("KelpsChat servidor ouvindo na porta %s\n", port);
    printf("Aguardando clientes...\n");

    while (1) {
        struct sockaddr_storage client_addr;
        socklen_t client_addr_len = sizeof(client_addr);
        socket_t client_socket = accept(server_socket, (struct sockaddr *)&client_addr, &client_addr_len);
        Client *client;

        if (client_socket == SOCKET_INVALID) {
            fprintf(stderr, "Falha no accept. Codigo: %d\n", net_last_error());
            continue;
        }

        client = add_client(client_socket);
        if (client == NULL) {
            net_send_text(client_socket, "[servidor] Chat cheio. Tente novamente mais tarde.\n");
            net_close(client_socket);
            continue;
        }

        if (thread_create(&client->thread, handle_client, client) != 0) {
            fprintf(stderr, "Falha ao criar thread do cliente.\n");
            net_close(client_socket);
            remove_client(client);
            continue;
        }

        thread_detach(client->thread);
    }

    net_close(server_socket);
    mutex_destroy(&clients_mutex);
    net_cleanup();
    return 0;
}
