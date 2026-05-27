#include "server.h"

#include "net.h"
#include "protocol.h"
#include "thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    DEFAULT_ROOM_ID = 0
};

typedef struct Room {
    int active;
    int id;
    char name[KC_MAX_ROOM_NAME];
} Room;

typedef struct Client {
    int active;
    socket_t socket;
    char nick[KC_MAX_NICK];
    int room_id;
    int udp_registered;
    struct sockaddr_storage udp_addr;
    socklen_t udp_addr_len;
    thread_t thread;
} Client;

static Client clients[KC_MAX_CLIENTS];
static Room rooms[KC_MAX_ROOMS];
static mutex_t state_mutex;
static socket_t audio_socket = SOCKET_INVALID;

static void send_to_client(Client *client, const char *message)
{
    if (client->active && net_send_text(client->socket, message) != 0) {
        printf("Falha ao enviar mensagem para %s\n", client->nick);
    }
}

static int same_udp_endpoint(const struct sockaddr_storage *a, socklen_t a_len,
                             const struct sockaddr_storage *b, socklen_t b_len)
{
    const struct sockaddr_in *addr_a;
    const struct sockaddr_in *addr_b;

    if (a_len != b_len || a->ss_family != b->ss_family || a->ss_family != AF_INET) {
        return 0;
    }

    addr_a = (const struct sockaddr_in *)a;
    addr_b = (const struct sockaddr_in *)b;

    return addr_a->sin_port == addr_b->sin_port &&
           addr_a->sin_addr.s_addr == addr_b->sin_addr.s_addr;
}

static const char *room_name_by_id_unlocked(int room_id)
{
    if (room_id < 0 || room_id >= KC_MAX_ROOMS || !rooms[room_id].active) {
        return "desconhecida";
    }

    return rooms[room_id].name;
}

static int find_room_by_name_unlocked(const char *name)
{
    int i;

    for (i = 0; i < KC_MAX_ROOMS; i++) {
        if (rooms[i].active && strcmp(rooms[i].name, name) == 0) {
            return i;
        }
    }

    return -1;
}

static int count_clients_in_room_unlocked(int room_id)
{
    int count = 0;
    int i;

    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].room_id == room_id) {
            count++;
        }
    }

    return count;
}

static int nick_exists_unlocked(const char *nick, const Client *self)
{
    int i;

    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active && &clients[i] != self && strcmp(clients[i].nick, nick) == 0) {
            return 1;
        }
    }

    return 0;
}

static void init_rooms(void)
{
    memset(rooms, 0, sizeof(rooms));
    rooms[DEFAULT_ROOM_ID].active = 1;
    rooms[DEFAULT_ROOM_ID].id = DEFAULT_ROOM_ID;
    snprintf(rooms[DEFAULT_ROOM_ID].name, sizeof(rooms[DEFAULT_ROOM_ID].name), "Lobby");
}

static void broadcast_room(int room_id, const char *message, const Client *sender)
{
    int i;

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (!clients[i].active || clients[i].room_id != room_id) {
            continue;
        }

        if (sender != NULL && &clients[i] == sender) {
            continue;
        }

        send_to_client(&clients[i], message);
    }
    mutex_unlock(&state_mutex);
}

static void send_notice(Client *client, const char *message)
{
    char packet[KC_MAX_PACKET];

    protocol_format_notice(packet, sizeof(packet), message);
    mutex_lock(&state_mutex);
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);
}

static Client *add_client(socket_t socket)
{
    int i;
    Client *client = NULL;

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (!clients[i].active) {
            clients[i].active = 1;
            clients[i].socket = socket;
            clients[i].nick[0] = '\0';
            clients[i].room_id = DEFAULT_ROOM_ID;
            clients[i].udp_registered = 0;
            clients[i].udp_addr_len = 0;
            client = &clients[i];
            break;
        }
    }
    mutex_unlock(&state_mutex);

    return client;
}

static void remove_client(Client *client)
{
    mutex_lock(&state_mutex);
    client->active = 0;
    client->socket = SOCKET_INVALID;
    client->nick[0] = '\0';
    client->room_id = DEFAULT_ROOM_ID;
    client->udp_registered = 0;
    client->udp_addr_len = 0;
    mutex_unlock(&state_mutex);
}

static void sanitize_name(char *text, size_t max_len)
{
    size_t i;

    protocol_trim_newline(text);

    for (i = 0; text[i] != '\0' && i + 1 < max_len; i++) {
        if (text[i] == ' ' || text[i] == '\t' || text[i] == ':') {
            text[i] = '_';
        }
    }

    text[max_len - 1] = '\0';
}

static void sanitize_nick(char *nick)
{
    sanitize_name(nick, KC_MAX_NICK);

    if (nick[0] == '\0') {
        snprintf(nick, KC_MAX_NICK, "anonimo");
    }
}

static void sanitize_room_name(char *room_name)
{
    sanitize_name(room_name, KC_MAX_ROOM_NAME);
}

static int looks_like_http_request(const char *line)
{
    return strncmp(line, "GET ", 4) == 0 ||
           strncmp(line, "POST ", 5) == 0 ||
           strncmp(line, "HEAD ", 5) == 0 ||
           strncmp(line, "PUT ", 4) == 0 ||
           strncmp(line, "DELETE ", 7) == 0;
}

static const char *skip_spaces(const char *text)
{
    while (*text == ' ' || *text == '\t') {
        text++;
    }

    return text;
}

static void copy_limited(char *dest, size_t dest_size, const char *src)
{
    size_t i;

    if (dest_size == 0) {
        return;
    }

    for (i = 0; i + 1 < dest_size && src[i] != '\0'; i++) {
        dest[i] = src[i];
    }

    dest[i] = '\0';
}

static void send_help(Client *client)
{
    send_notice(client, "Comandos: /ajuda, /salas, /criar <sala>, /entrar <sala>, /sair-sala, /usuarios, /onde, /voz on, /sair");
}

static void list_rooms(Client *client)
{
    char packet[KC_MAX_PACKET];
    size_t used = 0;
    int i;

    used += (size_t)snprintf(packet + used, sizeof(packet) - used, "[servidor] Salas: ");

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_ROOMS && used + 1 < sizeof(packet); i++) {
        if (!rooms[i].active) {
            continue;
        }

        used += (size_t)snprintf(packet + used, sizeof(packet) - used, "%s(%d)%s",
                                 rooms[i].name,
                                 count_clients_in_room_unlocked(i),
                                 i + 1 < KC_MAX_ROOMS ? " " : "");
    }
    mutex_unlock(&state_mutex);

    if (used + 2 < sizeof(packet)) {
        snprintf(packet + used, sizeof(packet) - used, "\n");
    } else {
        packet[sizeof(packet) - 2] = '\n';
        packet[sizeof(packet) - 1] = '\0';
    }

    mutex_lock(&state_mutex);
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);
}

static void list_users(Client *client)
{
    char packet[KC_MAX_PACKET];
    size_t used = 0;
    int room_id;
    int i;

    mutex_lock(&state_mutex);
    room_id = client->room_id;
    used += (size_t)snprintf(packet + used, sizeof(packet) - used,
                             "[servidor] Usuarios em %s: ", room_name_by_id_unlocked(room_id));

    for (i = 0; i < KC_MAX_CLIENTS && used + 1 < sizeof(packet); i++) {
        if (clients[i].active && clients[i].room_id == room_id) {
            used += (size_t)snprintf(packet + used, sizeof(packet) - used, "%s ", clients[i].nick);
        }
    }

    snprintf(packet + used, sizeof(packet) - used, "\n");
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);
}

static int create_room(Client *client, const char *raw_name)
{
    char room_name[KC_MAX_ROOM_NAME];
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int i;
    int new_room_id = -1;
    int old_room_id;

    copy_limited(room_name, sizeof(room_name), raw_name);
    sanitize_room_name(room_name);

    if (room_name[0] == '\0') {
        send_notice(client, "Uso: /criar <nome-da-sala>");
        return 1;
    }

    mutex_lock(&state_mutex);

    if (find_room_by_name_unlocked(room_name) >= 0) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Essa sala ja existe. Use /entrar <nome-da-sala>.");
        return 1;
    }

    for (i = 1; i < KC_MAX_ROOMS; i++) {
        if (!rooms[i].active) {
            rooms[i].active = 1;
            rooms[i].id = i;
            snprintf(rooms[i].name, sizeof(rooms[i].name), "%s", room_name);
            new_room_id = i;
            break;
        }
    }

    if (new_room_id < 0) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Limite de salas atingido.");
        return 1;
    }

    old_room_id = client->room_id;
    client->room_id = new_room_id;

    snprintf(packet, sizeof(packet), "[servidor] Sala criada: %s. Voce entrou nela.\n", room_name);
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);

    snprintf(notice, sizeof(notice), "%s saiu da sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(old_room_id, packet, client);

    snprintf(notice, sizeof(notice), "%s entrou na sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(new_room_id, packet, client);
    return 1;
}

static int join_room(Client *client, const char *raw_name)
{
    char room_name[KC_MAX_ROOM_NAME];
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int old_room_id;
    int new_room_id;

    copy_limited(room_name, sizeof(room_name), raw_name);
    sanitize_room_name(room_name);

    if (room_name[0] == '\0') {
        send_notice(client, "Uso: /entrar <nome-da-sala>");
        return 1;
    }

    mutex_lock(&state_mutex);
    new_room_id = find_room_by_name_unlocked(room_name);
    if (new_room_id < 0) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Sala nao encontrada. Use /salas ou crie com /criar <nome>.");
        return 1;
    }

    old_room_id = client->room_id;
    if (old_room_id == new_room_id) {
        snprintf(packet, sizeof(packet), "[servidor] Voce ja esta na sala %s.\n", room_name_by_id_unlocked(new_room_id));
        send_to_client(client, packet);
        mutex_unlock(&state_mutex);
        return 1;
    }

    client->room_id = new_room_id;
    snprintf(packet, sizeof(packet), "[servidor] Voce entrou na sala %s.\n", room_name_by_id_unlocked(new_room_id));
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);

    snprintf(notice, sizeof(notice), "%s saiu da sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(old_room_id, packet, client);

    snprintf(notice, sizeof(notice), "%s entrou na sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(new_room_id, packet, client);
    return 1;
}

static int leave_room(Client *client)
{
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int old_room_id;

    mutex_lock(&state_mutex);
    old_room_id = client->room_id;
    if (old_room_id == DEFAULT_ROOM_ID) {
        send_to_client(client, "[servidor] Voce ja esta no Lobby.\n");
        mutex_unlock(&state_mutex);
        return 1;
    }

    client->room_id = DEFAULT_ROOM_ID;
    send_to_client(client, "[servidor] Voce voltou para o Lobby.\n");
    mutex_unlock(&state_mutex);

    snprintf(notice, sizeof(notice), "%s saiu da sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(old_room_id, packet, client);

    snprintf(notice, sizeof(notice), "%s entrou no Lobby.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(DEFAULT_ROOM_ID, packet, client);
    return 1;
}

static int handle_command(Client *client, const char *message)
{
    const char *arg;
    char packet[KC_MAX_PACKET];

    if (strcmp(message, "/ajuda") == 0 || strcmp(message, "/help") == 0) {
        send_help(client);
        return 1;
    }

    if (strcmp(message, "/salas") == 0) {
        list_rooms(client);
        return 1;
    }

    if (strncmp(message, "/criar", 6) == 0) {
        arg = skip_spaces(message + 6);
        return create_room(client, arg);
    }

    if (strncmp(message, "/entrar", 7) == 0) {
        arg = skip_spaces(message + 7);
        return join_room(client, arg);
    }

    if (strcmp(message, "/sair-sala") == 0 || strcmp(message, "/leave") == 0) {
        return leave_room(client);
    }

    if (strcmp(message, "/usuarios") == 0) {
        list_users(client);
        return 1;
    }

    if (strcmp(message, "/onde") == 0) {
        mutex_lock(&state_mutex);
        snprintf(packet, sizeof(packet), "[servidor] Voce esta na sala %s.\n", room_name_by_id_unlocked(client->room_id));
        send_to_client(client, packet);
        mutex_unlock(&state_mutex);
        return 1;
    }

    if (strcmp(message, "/voz on") == 0) {
        snprintf(packet, sizeof(packet),
                 "[servidor] Voz pronta no UDP 5555. Frontend deve enviar primeiro: %s %s\n",
                 KC_AUDIO_MAGIC, client->nick);
        mutex_lock(&state_mutex);
        send_to_client(client, packet);
        mutex_unlock(&state_mutex);
        return 1;
    }

    if (message[0] == '/') {
        send_notice(client, "Comando desconhecido. Use /ajuda.");
        return 1;
    }

    return 0;
}

static void register_audio_endpoint(const char *packet,
                                    const struct sockaddr_storage *addr,
                                    socklen_t addr_len)
{
    char nick[KC_MAX_NICK];
    int i;

    if (sscanf(packet, "KCVOICE %31s", nick) != 1) {
        return;
    }

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active && strcmp(clients[i].nick, nick) == 0) {
            clients[i].udp_registered = 1;
            memcpy(&clients[i].udp_addr, addr, addr_len);
            clients[i].udp_addr_len = addr_len;
            printf("[voz] endpoint UDP registrado para %s\n", clients[i].nick);
            break;
        }
    }
    mutex_unlock(&state_mutex);
}

static void relay_audio_packet(const char *packet, int packet_len,
                               const struct sockaddr_storage *addr,
                               socklen_t addr_len)
{
    int i;
    int sender_index = -1;
    int room_id = DEFAULT_ROOM_ID;

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].udp_registered &&
            same_udp_endpoint(&clients[i].udp_addr, clients[i].udp_addr_len, addr, addr_len)) {
            sender_index = i;
            room_id = clients[i].room_id;
            break;
        }
    }

    if (sender_index < 0) {
        mutex_unlock(&state_mutex);
        return;
    }

    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (!clients[i].active || !clients[i].udp_registered || clients[i].room_id != room_id || i == sender_index) {
            continue;
        }

        sendto(audio_socket, packet, packet_len, 0,
               (struct sockaddr *)&clients[i].udp_addr, clients[i].udp_addr_len);
    }
    mutex_unlock(&state_mutex);
}

static thread_return_t THREAD_CALL audio_relay_loop(void *arg)
{
    (void)arg;

    while (1) {
        char packet[1500];
        struct sockaddr_storage addr;
        socklen_t addr_len = sizeof(addr);
        int received = recvfrom(audio_socket, packet, sizeof(packet), 0,
                                (struct sockaddr *)&addr, &addr_len);

        if (received <= 0) {
            continue;
        }

        if (received >= 7 && memcmp(packet, KC_AUDIO_MAGIC, strlen(KC_AUDIO_MAGIC)) == 0) {
            char text[KC_MAX_MESSAGE];
            int copy_len = received < (int)sizeof(text) - 1 ? received : (int)sizeof(text) - 1;

            memcpy(text, packet, (size_t)copy_len);
            text[copy_len] = '\0';
            register_audio_endpoint(text, &addr, addr_len);
            continue;
        }

        relay_audio_packet(packet, received, &addr, addr_len);
    }

    return THREAD_RETURN;
}

static thread_return_t THREAD_CALL handle_client(void *arg)
{
    Client *client = (Client *)arg;
    char message[KC_MAX_MESSAGE];
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int received;
    int room_id;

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

    mutex_lock(&state_mutex);
    if (nick_exists_unlocked(client->nick, client)) {
        send_to_client(client, "[servidor] Esse nickname ja esta em uso. Conecte novamente com outro nome.\n");
        mutex_unlock(&state_mutex);
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }
    mutex_unlock(&state_mutex);

    snprintf(notice, sizeof(notice), "%s entrou no Lobby.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    printf("%s", packet);
    broadcast_room(DEFAULT_ROOM_ID, packet, client);
    net_send_text(client->socket, "[servidor] Voce entrou no Lobby. Use /ajuda para ver comandos.\n");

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

        if (handle_command(client, message)) {
            continue;
        }

        mutex_lock(&state_mutex);
        room_id = client->room_id;
        snprintf(packet, sizeof(packet), "[%s] %s: %s\n",
                 room_name_by_id_unlocked(room_id), client->nick, message);
        mutex_unlock(&state_mutex);

        printf("%s", packet);
        broadcast_room(room_id, packet, client);
    }

    mutex_lock(&state_mutex);
    room_id = client->room_id;
    snprintf(notice, sizeof(notice), "%s saiu do chat.", client->nick);
    mutex_unlock(&state_mutex);

    protocol_format_notice(packet, sizeof(packet), notice);
    printf("%s", packet);
    broadcast_room(room_id, packet, client);

    net_close(client->socket);
    remove_client(client);
    return THREAD_RETURN;
}

int server_run(const char *port)
{
    socket_t server_socket;
    thread_t audio_thread;

    setvbuf(stdout, NULL, _IONBF, 0);

    if (net_init() != 0) {
        fprintf(stderr, "Erro ao inicializar rede.\n");
        return 1;
    }

    if (mutex_init(&state_mutex) != 0) {
        fprintf(stderr, "Erro ao inicializar mutex.\n");
        net_cleanup();
        return 1;
    }

    init_rooms();

    server_socket = net_create_server_socket(port, KC_MAX_CLIENTS);
    if (server_socket == SOCKET_INVALID) {
        fprintf(stderr, "Erro ao abrir servidor TCP na porta %s. Codigo: %d\n", port, net_last_error());
        mutex_destroy(&state_mutex);
        net_cleanup();
        return 1;
    }

    audio_socket = net_create_udp_server_socket(port);
    if (audio_socket == SOCKET_INVALID) {
        fprintf(stderr, "Erro ao abrir servidor UDP de voz na porta %s. Codigo: %d\n", port, net_last_error());
        net_close(server_socket);
        mutex_destroy(&state_mutex);
        net_cleanup();
        return 1;
    }

    if (thread_create(&audio_thread, audio_relay_loop, NULL) != 0) {
        fprintf(stderr, "Falha ao criar thread de voz.\n");
        net_close(audio_socket);
        net_close(server_socket);
        mutex_destroy(&state_mutex);
        net_cleanup();
        return 1;
    }
    thread_detach(audio_thread);

    printf("KelpsChat servidor online\n");
    printf("Porta TCP texto: %s\n", port);
    printf("Porta UDP voz:   %s\n", port);
    printf("Clientes devem conectar usando o IP deste servidor e a porta %s.\n", port);
    printf("Comandos: /ajuda, /salas, /criar <sala>, /entrar <sala>, /sair-sala, /voz on\n");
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

    net_close(audio_socket);
    net_close(server_socket);
    mutex_destroy(&state_mutex);
    net_cleanup();
    return 0;
}
