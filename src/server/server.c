/**
 * server.c — Núcleo do servidor de chat KelpsChat
 *
 * Implementa um servidor TCP multiplataforma com suporte a múltiplos
 * clientes simultâneos (um thread por cliente) e retransmissão de áudio
 * via UDP para salas de voz.
 *
 * ─── Arquitetura ─────────────────────────────────────────────────────────
 *
 *   Thread principal (accept loop)
 *     │
 *     ├── Thread de voz (audio_relay_loop) — UDP, 1 thread global
 *     │     recvfrom → identifica emissor → sendto para todos da sala
 *     │
 *     ├── Thread cliente 1 (handle_client) — TCP
 *     ├── Thread cliente 2 (handle_client) — TCP
 *     └── …
 *
 * ─── Sincronização ───────────────────────────────────────────────────────
 *   Toda leitura ou escrita nos arrays globais `clients[]` e `rooms[]`
 *   deve ser feita com state_mutex bloqueado. As funções cujo nome
 *   termina em "_unlocked" assumem que o mutex JÁ está bloqueado pelo
 *   chamador — nunca as chame sem ter adquirido o lock antes.
 *
 * ─── Protocolo TCP ───────────────────────────────────────────────────────
 *   1. Cliente conecta → servidor envia "Digite seu nickname:\n"
 *   2. Cliente envia nick → servidor registra e anuncia no Lobby
 *   3. Cliente envia mensagens de texto ou comandos "/" em loop
 *   4. Ao receber "/sair" (ou conexão fechada), servidor remove o cliente
 *
 * ─── Protocolo UDP (voz) ─────────────────────────────────────────────────
 *   1. Cliente envia "KCVOICE <nick>" para registrar seu endpoint
 *   2. Servidor associa o par (IP, porta) ao cliente de mesmo nick
 *   3. Pacotes UDP subsequentes são retransmitidos para todos os clientes
 *      da mesma sala que também tenham registro UDP ativo
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#include "server.h"

#include "net.h"
#include "protocol.h"
#include "thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Para TCP_KEEPALIVE (macOS) / TCP_KEEPIDLE (Linux) */
#ifndef _WIN32
#   include <netinet/tcp.h>
#   include <sys/stat.h>   /* mkdir — criação do diretório de logs */
#else
#   include <direct.h>     /* _mkdir (Windows) */
#endif

/* ── Constantes internas ─────────────────────────────────────────────────── */

/**
 * ID da sala padrão (Lobby). Sempre presente e nunca removível.
 * Os IDs das salas criadas pelos usuários começam em 1.
 */
enum {
    DEFAULT_ROOM_ID = 0
};

/* ── Estruturas de dados ─────────────────────────────────────────────────── */

/**
 * Room — Representa uma sala de bate-papo.
 *
 * @param active      1 se a sala existe; 0 se o slot está livre para reuso.
 * @param id          Índice do slot no array rooms[] (== posição no array).
 * @param name        Nome da sala (até KC_MAX_ROOM_NAME - 1 caracteres).
 * @param admin_nick  Nick do criador da sala (admin). Vazio no Lobby.
 */
typedef struct Room {
    int  active;
    int  id;
    char name[KC_MAX_ROOM_NAME];
    char admin_nick[KC_MAX_NICK];
} Room;

/**
 * Client — Representa um cliente conectado.
 *
 * @param active          1 se o slot está em uso; 0 se livre.
 * @param socket          Descritor TCP do cliente.
 * @param nick            Nickname escolhido pelo usuário.
 * @param room_id         ID da sala onde o cliente se encontra.
 * @param udp_registered  1 se o cliente registrou endpoint UDP de voz.
 * @param udp_addr        Endereço UDP registrado (struct sockaddr_storage).
 * @param udp_addr_len    Comprimento de udp_addr.
 * @param thread          Handle/id da thread dedicada a este cliente.
 * @param rate_window     Timestamp do início da janela de rate limiting.
 * @param rate_count      Mensagens enviadas na janela de 1 segundo atual.
 */
typedef struct Client {
    int                      active;
    socket_t                 socket;
    char                     nick[KC_MAX_NICK];
    int                      room_id;
    int                      udp_registered;
    struct sockaddr_storage  udp_addr;
    socklen_t                udp_addr_len;
    thread_t                 thread;
    time_t                   rate_window;
    int                      rate_count;
} Client;

/* ── Estado global do servidor ───────────────────────────────────────────── */

/** Array de slots de clientes. Acesso protegido por state_mutex. */
static Client  clients[KC_MAX_CLIENTS];

/** Array de salas. Acesso protegido por state_mutex. */
static Room    rooms[KC_MAX_ROOMS];

/**
 * Mutex que protege os arrays clients[] e rooms[].
 * Deve ser adquirido antes de qualquer leitura ou escrita nesses arrays.
 */
static mutex_t state_mutex;

/**
 * Socket UDP global para o serviço de voz.
 * Inicializado por server_run() e usado pela thread audio_relay_loop.
 */
static socket_t audio_socket = SOCKET_INVALID;

/** Timestamp de início do servidor — usado pelo comando /stats. */
static time_t g_start_time    = 0;

/** Total de mensagens de chat processadas — usado pelo comando /stats. */
static long   g_total_messages = 0;

/* ═══════════════════════════════════════════════════════════════════════════
 * Funções utilitárias internas
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * send_to_client — Envia uma string para o cliente via TCP.
 *
 * Imprime aviso no console do servidor em caso de falha, mas não
 * encerra a sessão — isso é responsabilidade do laço handle_client().
 *
 * Pré-condição: state_mutex PODE ou NÃO estar bloqueado (a função não
 *               adquire o mutex; assume que o chamador gerencia o lock).
 */
static void send_to_client(Client *client, const char *message)
{
    if (client->active && net_send_text(client->socket, message) != 0) {
        printf("[servidor] Falha ao enviar mensagem para %s\n", client->nick);
    }
}

/**
 * same_udp_endpoint — Compara dois endereços UDP IPv4.
 *
 * Retorna 1 se IP e porta forem iguais, 0 caso contrário.
 * Suporta apenas AF_INET (IPv4); endereços IPv6 retornam 0.
 *
 * Usado pela thread de voz para identificar o cliente remetente de
 * um datagrama a partir do par (endereço IP, porta UDP).
 */
static int same_udp_endpoint(const struct sockaddr_storage *a, socklen_t a_len,
                             const struct sockaddr_storage *b, socklen_t b_len)
{
    const struct sockaddr_in *addr_a;
    const struct sockaddr_in *addr_b;

    /* Família de endereços deve ser igual e ser IPv4. */
    if (a_len != b_len || a->ss_family != b->ss_family ||
        a->ss_family != AF_INET) {
        return 0;
    }

    addr_a = (const struct sockaddr_in *)a;
    addr_b = (const struct sockaddr_in *)b;

    /* Compara endereço IP (sin_addr) e número de porta (sin_port). */
    return addr_a->sin_port        == addr_b->sin_port &&
           addr_a->sin_addr.s_addr == addr_b->sin_addr.s_addr;
}

/* ── Funções "_unlocked": chamador deve ter state_mutex ──────────────────── */

/**
 * room_name_by_id_unlocked — Retorna o nome da sala pelo ID.
 *
 * Retorna "desconhecida" se o ID for inválido ou a sala estiver inativa.
 *
 * ATENÇÃO: state_mutex deve estar bloqueado pelo chamador.
 */
static const char *room_name_by_id_unlocked(int room_id)
{
    if (room_id < 0 || room_id >= KC_MAX_ROOMS || !rooms[room_id].active) {
        return "desconhecida";
    }

    return rooms[room_id].name;
}

/**
 * find_room_by_name_unlocked — Busca uma sala pelo nome (case-sensitive).
 *
 * Percorre o array de salas e compara com strcmp().
 *
 * ATENÇÃO: state_mutex deve estar bloqueado pelo chamador.
 *
 * @return  Índice da sala encontrada, ou -1 se não houver.
 */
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

/**
 * count_clients_in_room_unlocked — Conta clientes ativos em uma sala.
 *
 * Percorre o array clients[] verificando room_id.
 *
 * ATENÇÃO: state_mutex deve estar bloqueado pelo chamador.
 */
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

/**
 * nick_exists_unlocked — Verifica se um nickname já está em uso.
 *
 * Ignora o próprio cliente (self) para permitir renomeação futura
 * sem considerar o nick atual como conflito.
 *
 * ATENÇÃO: state_mutex deve estar bloqueado pelo chamador.
 *
 * @return  1 se o nick já está em uso por outro cliente, 0 caso contrário.
 */
static int nick_exists_unlocked(const char *nick, const Client *self)
{
    int i;

    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active &&
            &clients[i] != self &&
            strcmp(clients[i].nick, nick) == 0) {
            return 1;
        }
    }

    return 0;
}

/**
 * find_client_by_nick_unlocked — Retorna o cliente ativo com o nick informado.
 *
 * ATENÇÃO: state_mutex deve estar bloqueado pelo chamador.
 */
static Client *find_client_by_nick_unlocked(const char *nick)
{
    int i;

    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active && strcmp(clients[i].nick, nick) == 0) {
            return &clients[i];
        }
    }

    return NULL;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Inicialização
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * init_rooms — Zera o array de salas e cria o Lobby (ID 0).
 *
 * O Lobby é a sala padrão para a qual todos os clientes entram ao
 * conectar e para onde retornam ao deixar uma sala criada pelo usuário.
 * O Lobby não pode ser removido.
 */
static void init_rooms(void)
{
    memset(rooms, 0, sizeof(rooms));
    rooms[DEFAULT_ROOM_ID].active        = 1;
    rooms[DEFAULT_ROOM_ID].id            = DEFAULT_ROOM_ID;
    rooms[DEFAULT_ROOM_ID].admin_nick[0] = '\0';  /* Lobby não tem admin */
    snprintf(rooms[DEFAULT_ROOM_ID].name,
             sizeof(rooms[DEFAULT_ROOM_ID].name),
             "Lobby");
}

/* ═══════════════════════════════════════════════════════════════════════════
 * broadcast_room — Envia mensagem para todos (ou quase todos) de uma sala
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Itera sobre o array clients[] e envia a mensagem para todo cliente
 * ativo na sala `room_id`.
 *
 * Design: o parâmetro `sender` pode ser NULL (envia para todos) ou
 * apontar para um cliente específico a ser excluído do envio.
 *
 * Por que excluir o remetente? O cliente macOS (KelpsChatMac) adiciona a
 * própria mensagem à lista local antes de enviá-la ao servidor. Se o
 * servidor também devolvesse a mensagem ao remetente, ela apareceria em
 * duplicata na interface. O cliente de terminal em C não precisa ver a
 * própria mensagem: ela já foi exibida pelo próprio echo do terminal.
 *
 * Pré-condição: state_mutex NÃO deve estar bloqueado (adquirido aqui).
 */
static void broadcast_room(int room_id, const char *message,
                           const Client *sender)
{
    int i;

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        /* Pula slots inativos ou de outras salas. */
        if (!clients[i].active || clients[i].room_id != room_id) {
            continue;
        }

        /* Se sender != NULL, pula o remetente para evitar echo duplo. */
        if (sender != NULL && &clients[i] == sender) {
            continue;
        }

        send_to_client(&clients[i], message);
    }
    mutex_unlock(&state_mutex);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Gerenciamento de clientes
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * send_notice — Formata um aviso "[servidor] ..." e o envia ao cliente.
 *
 * Adquire state_mutex internamente para o envio.
 */
static void send_notice(Client *client, const char *message)
{
    char packet[KC_MAX_PACKET];

    protocol_format_notice(packet, sizeof(packet), message);
    mutex_lock(&state_mutex);
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);
}

/**
 * add_client — Registra um novo cliente no primeiro slot disponível.
 *
 * Percorre clients[] em busca de um slot inativo (active == 0),
 * inicializa seus campos e retorna ponteiro para o slot.
 *
 * @return  Ponteiro para o Cliente alocado, ou NULL se não houver vagas.
 */
static Client *add_client(socket_t socket)
{
    int i;
    Client *client = NULL;

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (!clients[i].active) {
            clients[i].active         = 1;
            clients[i].socket         = socket;
            clients[i].nick[0]        = '\0';
            clients[i].room_id        = DEFAULT_ROOM_ID;
            clients[i].udp_registered = 0;
            clients[i].udp_addr_len   = 0;
            clients[i].rate_window    = 0;
            clients[i].rate_count     = 0;
            client = &clients[i];
            break;
        }
    }
    mutex_unlock(&state_mutex);

    return client;
}

/**
 * remove_client — Marca o slot do cliente como inativo e zera seus campos.
 *
 * Após esta chamada, o slot fica disponível para futuros clientes.
 * O socket TCP deve ser fechado ANTES de chamar esta função.
 */
static void remove_client(Client *client)
{
    mutex_lock(&state_mutex);
    client->active         = 0;
    client->socket         = SOCKET_INVALID;
    client->nick[0]        = '\0';
    client->room_id        = DEFAULT_ROOM_ID;
    client->udp_registered = 0;
    client->udp_addr_len   = 0;
    mutex_unlock(&state_mutex);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Sanitização de entradas
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * sanitize_name — Remove newlines e substitui caracteres proibidos.
 *
 * Espaços, tabulações e ':' são substituídos por '_' para evitar
 * ambiguidades no formato "[sala] nick: mensagem".
 * O terminador '\0' é garantido na posição max_len - 1.
 */
static void sanitize_name(char *text, size_t max_len)
{
    size_t i;

    /* Remove '\n' e '\r' ao final. */
    protocol_trim_newline(text);

    /* Substitui caracteres que quebrariam o formato do protocolo. */
    for (i = 0; text[i] != '\0' && i + 1 < max_len; i++) {
        if (text[i] == ' ' || text[i] == '\t' || text[i] == ':') {
            text[i] = '_';
        }
    }

    /* Garante terminação segura mesmo se o buffer chegou cheio. */
    text[max_len - 1] = '\0';
}

/**
 * sanitize_nick — Sanitiza o nickname; atribui "anonimo" se ficar vazio.
 */
static void sanitize_nick(char *nick)
{
    sanitize_name(nick, KC_MAX_NICK);

    /* Fallback para garantir que o nick nunca seja vazio. */
    if (nick[0] == '\0') {
        snprintf(nick, KC_MAX_NICK, "anonimo");
    }
}

/**
 * sanitize_room_name — Sanitiza o nome de sala (sem fallback).
 */
static void sanitize_room_name(char *room_name)
{
    sanitize_name(room_name, KC_MAX_ROOM_NAME);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Proteção contra conexões HTTP acidentais
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * looks_like_http_request — Detecta se a primeira linha parece HTTP.
 *
 * Quando alguém abre a porta 5555 em um navegador, o browser envia um
 * pedido HTTP (GET / HTTP/1.1). Esta verificação identifica o padrão e
 * permite retornar uma mensagem amigável antes de fechar a conexão.
 */
static int looks_like_http_request(const char *line)
{
    return strncmp(line, "GET ",    4) == 0 ||
           strncmp(line, "POST ",   5) == 0 ||
           strncmp(line, "HEAD ",   5) == 0 ||
           strncmp(line, "PUT ",    4) == 0 ||
           strncmp(line, "DELETE ", 7) == 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Funções auxiliares de string
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * skip_spaces — Avança o ponteiro além de espaços e tabulações iniciais.
 *
 * Usado para extrair o argumento de comandos como "/criar <sala>".
 * Não modifica a string original.
 */
static const char *skip_spaces(const char *text)
{
    while (*text == ' ' || *text == '\t') {
        text++;
    }

    return text;
}

/**
 * copy_limited — Cópia de string com limite de tamanho garantido.
 *
 * Alternativa portável a strlcpy() (não disponível em todas as
 * plataformas, especialmente com -std=c99 no Linux sem extensões GNU).
 * Sempre adiciona '\0' ao final.
 */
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

/* ═══════════════════════════════════════════════════════════════════════════
 * Histórico de mensagens — I/O de arquivo por sala
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * init_log_dir — Cria o diretório "logs/" para armazenar os históricos.
 *
 * Executado uma vez em server_run(). Falha silenciosa se o diretório
 * já existir.
 */
static void init_log_dir(void)
{
#ifdef _WIN32
    _mkdir("logs");
#else
    mkdir("logs", 0755);
#endif
}

/**
 * history_append — Acrescenta uma mensagem ao arquivo de log da sala.
 *
 * Cada linha salva tem o formato "[sala] nick: texto" (sem newline duplo).
 * Usa fopen(append) para que múltiplas escritas sejam serializadas pelo SO.
 *
 * @param room_name  Nome da sala (já sanitizado).
 * @param message    Linha formatada no protocolo ("[sala] nick: texto\n").
 */
static void history_append(const char *room_name, const char *message)
{
    char  path[512];
    FILE *f;
    char  clean[KC_MAX_PACKET];
    int   len;

    if (!room_name || !message || room_name[0] == '\0') return;

    snprintf(path, sizeof(path), "logs/%s.log", room_name);
    f = fopen(path, "a");
    if (!f) return;

    copy_limited(clean, sizeof(clean), message);
    len = (int)strlen(clean);
    if (len > 0 && clean[len - 1] == '\n') clean[len - 1] = '\0';

    fprintf(f, "%s\n", clean);
    fclose(f);
}

/**
 * history_send — Envia as últimas KC_MAX_HISTORY_LINES mensagens ao cliente.
 *
 * Usa um buffer circular de KC_MAX_HISTORY_LINES slots para manter apenas
 * as linhas mais recentes sem alocação dinâmica. Envia um cabeçalho e
 * rodapé para que o cliente possa identificar o bloco de histórico.
 *
 * @param client     Cliente que acabou de entrar na sala.
 * @param room_name  Nome da sala cujo histórico será enviado.
 */
static void history_send(Client *client, const char *room_name)
{
    char  path[512];
    FILE *f;
    char  lines[KC_MAX_HISTORY_LINES][KC_MAX_PACKET];
    int   count = 0;
    char  buf[KC_MAX_PACKET];
    int   i, total, start;
    char  packet[KC_MAX_PACKET];

    if (!room_name || room_name[0] == '\0') return;

    snprintf(path, sizeof(path), "logs/%s.log", room_name);
    f = fopen(path, "r");
    if (!f) return;

    while (fgets(buf, sizeof(buf), f) != NULL) {
        int slot = count % KC_MAX_HISTORY_LINES;
        protocol_trim_newline(buf);
        copy_limited(lines[slot], sizeof(lines[slot]), buf);
        count++;
    }
    fclose(f);

    if (count == 0) return;

    mutex_lock(&state_mutex);
    send_to_client(client, "[servidor] --- Historico da sala ---\n");
    mutex_unlock(&state_mutex);

    total = count < KC_MAX_HISTORY_LINES ? count : KC_MAX_HISTORY_LINES;
    start = count < KC_MAX_HISTORY_LINES ? 0 : (count % KC_MAX_HISTORY_LINES);

    for (i = 0; i < total; i++) {
        int idx = (start + i) % KC_MAX_HISTORY_LINES;
        snprintf(packet, sizeof(packet), "%s\n", lines[idx]);
        mutex_lock(&state_mutex);
        send_to_client(client, packet);
        mutex_unlock(&state_mutex);
    }

    mutex_lock(&state_mutex);
    send_to_client(client, "[servidor] --- Fim do historico ---\n");
    mutex_unlock(&state_mutex);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Moderação — remoção de usuário (kick)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * handle_kick — Remove um usuário da sala atual (apenas o admin pode usar).
 *
 * O admin é o criador da sala (armazenado em rooms[].admin_nick).
 * Fechar o socket do alvo faz a thread de atendimento dele receber erro
 * em recv() e encerrar naturalmente, acionando a limpeza do slot.
 *
 * @param client    Admin que executou o comando.
 * @param raw_nick  Nick do usuário a ser removido.
 * @return          1 (comando tratado).
 */
static int handle_kick(Client *client, const char *raw_nick)
{
    char     target_nick[KC_MAX_NICK];
    char     packet[KC_MAX_PACKET];
    char     notice[KC_MAX_PACKET];
    int      my_room;
    int      i;
    socket_t target_socket = SOCKET_INVALID;

    copy_limited(target_nick, sizeof(target_nick), raw_nick);
    sanitize_nick(target_nick);

    if (target_nick[0] == '\0') {
        send_notice(client, "Uso: /kick <nick>");
        return 1;
    }

    mutex_lock(&state_mutex);
    my_room = client->room_id;

    if (my_room == DEFAULT_ROOM_ID) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Kick so e permitido em salas criadas por usuarios.");
        return 1;
    }

    if (strcmp(rooms[my_room].admin_nick, client->nick) != 0) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Apenas o admin da sala pode usar /kick.");
        return 1;
    }

    if (strcmp(target_nick, client->nick) == 0) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Voce nao pode se remover da propria sala.");
        return 1;
    }

    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active &&
            clients[i].room_id == my_room &&
            strcmp(clients[i].nick, target_nick) == 0) {
            send_to_client(&clients[i],
                "[servidor] Voce foi removido da sala pelo admin.\n");
            target_socket = clients[i].socket;
            break;
        }
    }
    mutex_unlock(&state_mutex);

    if (target_socket == SOCKET_INVALID) {
        send_notice(client, "Usuario nao encontrado nesta sala.");
        return 1;
    }

    net_close(target_socket);

    snprintf(notice, sizeof(notice),
             "%s foi removido da sala pelo admin.", target_nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(my_room, packet, NULL);

    return 1;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Estatísticas do servidor
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * send_stats — Envia ao cliente um painel com métricas do servidor.
 *
 * Calcula o uptime a partir de g_start_time (definido em server_run).
 * Conta clientes e salas ativos iterando os arrays sob o mutex.
 */
static void send_stats(Client *client)
{
    char   packet[KC_MAX_PACKET];
    time_t now     = time(NULL);
    long   elapsed = (long)(now - g_start_time);
    long   hours   = elapsed / 3600;
    long   minutes = (elapsed % 3600) / 60;
    long   seconds = elapsed % 60;
    int    active_clients = 0;
    int    active_rooms   = 0;
    int    i;

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active) active_clients++;
    }
    for (i = 0; i < KC_MAX_ROOMS; i++) {
        if (rooms[i].active) active_rooms++;
    }

    send_to_client(client, "[servidor] === Status do servidor ===\n");

    snprintf(packet, sizeof(packet),
             "[servidor] Uptime: %ldh %02ldm %02lds\n",
             hours, minutes, seconds);
    send_to_client(client, packet);

    snprintf(packet, sizeof(packet),
             "[servidor] Clientes conectados: %d/%d\n",
             active_clients, KC_MAX_CLIENTS);
    send_to_client(client, packet);

    snprintf(packet, sizeof(packet),
             "[servidor] Salas ativas: %d/%d\n",
             active_rooms, KC_MAX_ROOMS);
    send_to_client(client, packet);

    snprintf(packet, sizeof(packet),
             "[servidor] Mensagens enviadas: %ld\n",
             g_total_messages);
    send_to_client(client, packet);

    send_to_client(client, "[servidor] ==========================\n");
    mutex_unlock(&state_mutex);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Handlers de comandos do cliente
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * send_help — Envia a lista de comandos disponíveis ao cliente.
 */
static void send_help(Client *client)
{
    send_notice(client,
        "Comandos: /ajuda, /salas, /criar <sala>, /entrar <sala>, "
        "/msg <nick> <texto>, /sair-sala, /usuarios, /onde, /voz on, "
        "/stats, /kick <nick>, /sair");
}

/**
 * send_private_message — Envia uma mensagem privada para um nick conectado.
 *
 * Comandos aceitos pelo chamador: /msg, /pm e /privado.
 * Formato entregue ao destinatário:
 *   [privado] remetente -> voce: texto
 */
static int send_private_message(Client *client, const char *raw_arg)
{
    char target_nick[KC_MAX_NICK];
    char packet[KC_MAX_PACKET];
    const char *cursor;
    const char *body;
    size_t i = 0;
    Client *target = NULL;

    cursor = skip_spaces(raw_arg);
    while (cursor[i] != '\0' &&
           cursor[i] != ' ' &&
           cursor[i] != '\t' &&
           i + 1 < sizeof(target_nick)) {
        target_nick[i] = cursor[i];
        i++;
    }
    target_nick[i] = '\0';
    body = skip_spaces(cursor + i);

    if (target_nick[0] == '\0' || body[0] == '\0') {
        send_notice(client, "Uso: /msg <nick> <mensagem>");
        return 1;
    }

    if (strcmp(target_nick, client->nick) == 0) {
        send_notice(client, "Voce nao pode enviar mensagem privada para si mesmo.");
        return 1;
    }

    mutex_lock(&state_mutex);
    target = find_client_by_nick_unlocked(target_nick);
    if (target == NULL) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Usuario nao encontrado para mensagem privada.");
        return 1;
    }

    snprintf(packet, sizeof(packet), "[privado] %s -> voce: %s\n",
             client->nick, body);
    send_to_client(target, packet);
    mutex_unlock(&state_mutex);

    snprintf(packet, sizeof(packet), "Privado enviado para %s.", target_nick);
    send_notice(client, packet);
    return 1;
}

/**
 * list_rooms — Envia ao cliente a lista de salas com contagem de usuários.
 *
 * Formato da resposta: "[servidor] Salas: Lobby(3) Sala1(1)\n"
 * O cliente macOS (KelpsChatMac) parseia esse formato para exibir o
 * painel lateral de salas.
 */
static void list_rooms(Client *client)
{
    char   packet[KC_MAX_PACKET];
    size_t used = 0;
    int    i;

    /* Início do pacote de resposta. */
    used += (size_t)snprintf(packet + used, sizeof(packet) - used,
                             "[servidor] Salas: ");

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_ROOMS && used + 1 < sizeof(packet); i++) {
        if (!rooms[i].active) {
            continue;  /* pula slots vazios */
        }

        /* Formato: "NomeDaSala(contagem) " — espaço como separador */
        used += (size_t)snprintf(packet + used, sizeof(packet) - used,
                                 "%s(%d) ",
                                 rooms[i].name,
                                 count_clients_in_room_unlocked(i));
    }
    mutex_unlock(&state_mutex);

    /* Adiciona newline ao final ou trunca com segurança. */
    if (used + 2 <= sizeof(packet)) {
        snprintf(packet + used, sizeof(packet) - used, "\n");
    } else {
        packet[sizeof(packet) - 2] = '\n';
        packet[sizeof(packet) - 1] = '\0';
    }

    mutex_lock(&state_mutex);
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);
}

/**
 * list_users — Envia ao cliente a lista de usuários na sala atual.
 *
 * Formato: "[servidor] Usuarios em <sala>: nick1 nick2 \n"
 * O cliente macOS parseia esse formato para exibir o painel de membros.
 */
static void list_users(Client *client)
{
    char   packet[KC_MAX_PACKET];
    size_t used = 0;
    int    room_id;
    int    i;

    mutex_lock(&state_mutex);
    room_id = client->room_id;

    /* Cabeçalho da resposta. */
    used += (size_t)snprintf(packet + used, sizeof(packet) - used,
                             "[servidor] Usuarios em %s: ",
                             room_name_by_id_unlocked(room_id));

    /* Adiciona cada nickname com espaço separador. */
    for (i = 0; i < KC_MAX_CLIENTS && used + 1 < sizeof(packet); i++) {
        if (clients[i].active && clients[i].room_id == room_id) {
            used += (size_t)snprintf(packet + used, sizeof(packet) - used,
                                     "%s ", clients[i].nick);
        }
    }

    snprintf(packet + used, sizeof(packet) - used, "\n");
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);
}

/**
 * list_voice_users — Envia ao cliente a lista de usuários com voz ativa
 *                    na sala atual.
 *
 * Formato: "[servidor] Voz em <sala>: nick1 nick2 \n"
 */
static void list_voice_users(Client *client)
{
    char   packet[KC_MAX_PACKET];
    size_t used = 0;
    int    room_id;
    int    i;

    mutex_lock(&state_mutex);
    room_id = client->room_id;

    used += (size_t)snprintf(packet + used, sizeof(packet) - used,
                             "[servidor] Voz em %s: ",
                             room_name_by_id_unlocked(room_id));

    for (i = 0; i < KC_MAX_CLIENTS && used + 1 < sizeof(packet); i++) {
        if (clients[i].active &&
            clients[i].udp_registered &&
            clients[i].room_id == room_id) {
            used += (size_t)snprintf(packet + used, sizeof(packet) - used,
                                     "%s ", clients[i].nick);
        }
    }

    snprintf(packet + used, sizeof(packet) - used, "\n");
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);
}

/**
 * create_room — Cria uma nova sala e move o cliente para ela.
 *
 * Passos:
 *   1. Sanitiza o nome para remover caracteres problemáticos.
 *   2. Verifica se a sala já existe (nome duplicado).
 *   3. Encontra um slot livre no array rooms[].
 *   4. Move o cliente para a nova sala.
 *   5. Anuncia a saída da sala anterior e a entrada na nova para os peers.
 *
 * @return  1 (indica que o comando foi tratado e não é uma mensagem normal).
 */
static int create_room(Client *client, const char *raw_name)
{
    char room_name[KC_MAX_ROOM_NAME];
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int  i;
    int  new_room_id = -1;
    int  old_room_id;

    /* Copia e sanitiza o nome fornecido pelo usuário. */
    copy_limited(room_name, sizeof(room_name), raw_name);
    sanitize_room_name(room_name);

    if (room_name[0] == '\0') {
        send_notice(client, "Uso: /criar <nome-da-sala>");
        return 1;
    }

    mutex_lock(&state_mutex);

    /* Impede criação de sala com nome duplicado. */
    if (find_room_by_name_unlocked(room_name) >= 0) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Essa sala ja existe. Use /entrar <nome-da-sala>.");
        return 1;
    }

    /* Busca um slot livre (começa em 1 para preservar o Lobby no slot 0). */
    for (i = 1; i < KC_MAX_ROOMS; i++) {
        if (!rooms[i].active) {
            rooms[i].active = 1;
            rooms[i].id     = i;
            snprintf(rooms[i].name, sizeof(rooms[i].name), "%s", room_name);
            copy_limited(rooms[i].admin_nick, sizeof(rooms[i].admin_nick),
                         client->nick);
            new_room_id = i;
            break;
        }
    }

    if (new_room_id < 0) {
        mutex_unlock(&state_mutex);
        send_notice(client, "Limite de salas atingido.");
        return 1;
    }

    /* Move o cliente para a nova sala enquanto o mutex está bloqueado. */
    old_room_id    = client->room_id;
    client->room_id = new_room_id;

    snprintf(packet, sizeof(packet),
             "[servidor] Sala criada: %s. Voce entrou nela.\n", room_name);
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);

    /* Envia histórico da nova sala (geralmente vazio na criação). */
    history_send(client, room_name);

    /* Anuncia saída da sala anterior aos que ficaram. */
    snprintf(notice, sizeof(notice), "%s saiu da sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(old_room_id, packet, client);

    /* Anuncia entrada na nova sala. */
    snprintf(notice, sizeof(notice), "%s entrou na sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(new_room_id, packet, client);

    return 1;
}

/**
 * join_room — Move o cliente para uma sala existente.
 *
 * Verifica se a sala existe e se o cliente já não está nela.
 * Anuncia a movimentação para os clientes das salas de origem e destino.
 *
 * @return  1 (indica que o comando foi tratado).
 */
static int join_room(Client *client, const char *raw_name)
{
    char room_name[KC_MAX_ROOM_NAME];
    char snap_name[KC_MAX_ROOM_NAME];
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int  old_room_id;
    int  new_room_id;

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

    /* Cliente já está nessa sala: informa sem mover. */
    if (old_room_id == new_room_id) {
        snprintf(packet, sizeof(packet),
                 "[servidor] Voce ja esta na sala %s.\n",
                 room_name_by_id_unlocked(new_room_id));
        send_to_client(client, packet);
        mutex_unlock(&state_mutex);
        return 1;
    }

    /* Move o cliente e confirma a entrada. */
    client->room_id = new_room_id;
    copy_limited(snap_name, sizeof(snap_name),
                 room_name_by_id_unlocked(new_room_id));
    snprintf(packet, sizeof(packet),
             "[servidor] Voce entrou na sala %s.\n", snap_name);
    send_to_client(client, packet);
    mutex_unlock(&state_mutex);

    /* Envia histórico das últimas KC_MAX_HISTORY_LINES mensagens da sala. */
    history_send(client, snap_name);

    /* Notifica sala de origem. */
    snprintf(notice, sizeof(notice), "%s saiu da sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(old_room_id, packet, client);

    /* Notifica sala de destino. */
    snprintf(notice, sizeof(notice), "%s entrou na sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(new_room_id, packet, client);

    return 1;
}

/**
 * leave_room — Retorna o cliente para o Lobby.
 *
 * Se o cliente já está no Lobby, apenas avisa. Caso contrário, move
 * para o Lobby e anuncia a movimentação aos peers de ambas as salas.
 *
 * @return  1 (indica que o comando foi tratado).
 */
static int leave_room(Client *client)
{
    char packet[KC_MAX_PACKET];
    char notice[KC_MAX_PACKET];
    int  old_room_id;

    mutex_lock(&state_mutex);
    old_room_id = client->room_id;

    if (old_room_id == DEFAULT_ROOM_ID) {
        /* Já está no Lobby — sem estado a mudar, apenas informa. */
        send_to_client(client, "[servidor] Voce ja esta no Lobby.\n");
        mutex_unlock(&state_mutex);
        return 1;
    }

    /* Move de volta para o Lobby. */
    client->room_id = DEFAULT_ROOM_ID;
    send_to_client(client, "[servidor] Voce voltou para o Lobby.\n");
    mutex_unlock(&state_mutex);

    /* Notifica sala que foi deixada. */
    snprintf(notice, sizeof(notice), "%s saiu da sala.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(old_room_id, packet, client);

    /* Notifica o Lobby sobre o retorno. */
    snprintf(notice, sizeof(notice), "%s entrou no Lobby.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    broadcast_room(DEFAULT_ROOM_ID, packet, client);

    return 1;
}

/**
 * handle_command — Identifica e executa um comando do cliente.
 *
 * Roteia a linha recebida para a função de tratamento correspondente.
 * Comandos com argumento (ex.: "/criar <nome>") usam skip_spaces()
 * para isolar o argumento.
 *
 * @return  1 se a linha era um comando (e foi tratada),
 *          0 se não é comando (deve ser tratada como mensagem de chat).
 */
static int handle_command(Client *client, const char *message)
{
    const char *arg;
    char        packet[KC_MAX_PACKET];

    /* /ajuda ou /help — lista de comandos */
    if (strcmp(message, "/ajuda") == 0 || strcmp(message, "/help") == 0) {
        send_help(client);
        return 1;
    }

    /* /salas — lista todas as salas com contagem de usuários */
    if (strcmp(message, "/salas") == 0) {
        list_rooms(client);
        return 1;
    }

    /* /criar <nome> — cria nova sala e entra nela */
    if (strncmp(message, "/criar", 6) == 0) {
        arg = skip_spaces(message + 6);
        return create_room(client, arg);
    }

    /* /entrar <nome> — entra em sala existente */
    if (strncmp(message, "/entrar", 7) == 0) {
        arg = skip_spaces(message + 7);
        return join_room(client, arg);
    }

    /* /sair-sala ou /leave — retorna ao Lobby */
    if (strcmp(message, "/sair-sala") == 0 ||
        strcmp(message, "/leave") == 0) {
        return leave_room(client);
    }

    /* /usuarios — lista usuários da sala atual */
    if (strcmp(message, "/usuarios") == 0) {
        list_users(client);
        return 1;
    }

    /* /onde — informa em qual sala o cliente está */
    if (strcmp(message, "/onde") == 0) {
        mutex_lock(&state_mutex);
        snprintf(packet, sizeof(packet),
                 "[servidor] Voce esta na sala %s.\n",
                 room_name_by_id_unlocked(client->room_id));
        send_to_client(client, packet);
        mutex_unlock(&state_mutex);
        return 1;
    }

    /* /msg <nick> <texto> — mensagem privada */
    if (strcmp(message, "/msg") == 0 ||
        strncmp(message, "/msg ", 5) == 0 ||
        strncmp(message, "/msg\t", 5) == 0) {
        arg = skip_spaces(message + 4);
        return send_private_message(client, arg);
    }

    /* /pm <nick> <texto> — alias de mensagem privada */
    if (strcmp(message, "/pm") == 0 ||
        strncmp(message, "/pm ", 4) == 0 ||
        strncmp(message, "/pm\t", 4) == 0) {
        arg = skip_spaces(message + 3);
        return send_private_message(client, arg);
    }

    /* /privado <nick> <texto> — alias em português */
    if (strcmp(message, "/privado") == 0 ||
        strncmp(message, "/privado ", 9) == 0 ||
        strncmp(message, "/privado\t", 9) == 0) {
        arg = skip_spaces(message + 8);
        return send_private_message(client, arg);
    }

    /* /voz usuarios — lista usuarios com endpoint UDP ativo na sala atual */
    if (strcmp(message, "/voz usuarios") == 0) {
        list_voice_users(client);
        return 1;
    }

    /* /voz off — remove o endpoint UDP e avisa a sala */
    if (strcmp(message, "/voz off") == 0) {
        int was_registered;
        int old_room_id;
        char notice[KC_MAX_PACKET];

        mutex_lock(&state_mutex);
        was_registered = client->udp_registered;
        old_room_id = client->room_id;
        client->udp_registered = 0;
        client->udp_addr_len = 0;
        send_to_client(client, "[servidor] Voz desligada.\n");
        mutex_unlock(&state_mutex);

        if (was_registered) {
            snprintf(notice, sizeof(notice), "%s saiu do chat de voz.", client->nick);
            protocol_format_notice(packet, sizeof(packet), notice);
            broadcast_room(old_room_id, packet, client);
        }
        return 1;
    }

    /* /voz on — informa ao cliente como registrar o endpoint UDP de voz */
    if (strcmp(message, "/voz on") == 0) {
        snprintf(packet, sizeof(packet),
                 "[servidor] Voz pronta no UDP 5555. "
                 "Frontend deve enviar primeiro: %s %s\n",
                 KC_AUDIO_MAGIC, client->nick);
        mutex_lock(&state_mutex);
        send_to_client(client, packet);
        mutex_unlock(&state_mutex);
        return 1;
    }

    /* /stats — exibe métricas do servidor (uptime, clientes, salas, mensagens) */
    if (strcmp(message, "/stats") == 0) {
        send_stats(client);
        return 1;
    }

    /* /kick <nick> — remove usuário da sala (somente admin) */
    if (strncmp(message, "/kick", 5) == 0) {
        arg = skip_spaces(message + 5);
        return handle_kick(client, arg);
    }

    /* /digitando — notifica a sala que o remetente está digitando.
     * Enviado automaticamente pelo app macOS; não é salvo no histórico. */
    if (strcmp(message, "/digitando") == 0) {
        char   notice_text[KC_MAX_PACKET];
        int    rid;

        mutex_lock(&state_mutex);
        rid = client->room_id;
        mutex_unlock(&state_mutex);

        snprintf(notice_text, sizeof(notice_text), "Digitando:%s", client->nick);
        protocol_format_notice(packet, sizeof(packet), notice_text);
        broadcast_room(rid, packet, client);
        return 1;
    }

    /* Comando desconhecido: começa com '/' mas não foi reconhecido. */
    if (message[0] == '/') {
        send_notice(client, "Comando desconhecido. Use /ajuda.");
        return 1;
    }

    /* Não é um comando. */
    return 0;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Thread de voz (UDP)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * register_audio_endpoint — Associa um endereço UDP ao cliente de dado nick.
 *
 * Chamada quando um datagrama "KCVOICE <nick>" é recebido.
 * Percorre clients[] procurando o nick e registra o par (IP, porta UDP).
 * A partir daí, pacotes de áudio enviados por esse endereço são
 * retransmitidos para os demais membros da sala.
 *
 * Usa sscanf() com largura máxima (%31s) para evitar overflow no buffer.
 */
static void register_audio_endpoint(const char *packet,
                                    const struct sockaddr_storage *addr,
                                    socklen_t addr_len)
{
    char nick[KC_MAX_NICK];
    char notice[KC_MAX_PACKET];
    char message[KC_MAX_PACKET];
    int  i;
    int  room_id = DEFAULT_ROOM_ID;
    int  should_broadcast = 0;
    Client *sender = NULL;

    /* Extrai o nickname do pacote de registro. */
    if (sscanf(packet, "KCVOICE %31s", nick) != 1) {
        return;  /* formato inválido: ignora o pacote */
    }

    mutex_lock(&state_mutex);
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active && strcmp(clients[i].nick, nick) == 0) {
            should_broadcast = !clients[i].udp_registered;
            clients[i].udp_registered = 1;
            memcpy(&clients[i].udp_addr, addr, addr_len);
            clients[i].udp_addr_len = addr_len;
            room_id = clients[i].room_id;
            sender = &clients[i];
            printf("[voz] endpoint UDP registrado para %s\n", clients[i].nick);
            break;
        }
    }
    mutex_unlock(&state_mutex);

    if (should_broadcast && sender != NULL) {
        snprintf(notice, sizeof(notice), "%s entrou no chat de voz.", nick);
        protocol_format_notice(message, sizeof(message), notice);
        broadcast_room(room_id, message, sender);
    }
}

/**
 * relay_audio_packet — Retransmite um pacote de áudio para os demais membros
 *                      da sala do remetente.
 *
 * Identificação do remetente: compara o endereço UDP do datagrama com
 * os endpoints UDP registrados em clients[]. Se não encontrar o remetente,
 * descarta o pacote (cliente não registrou endpoint ainda).
 *
 * Retransmissão: envia para todos os clientes da mesma sala que tenham
 * endpoint UDP registrado, exceto o próprio remetente.
 */
static void relay_audio_packet(const char *packet, int packet_len,
                               const struct sockaddr_storage *addr,
                               socklen_t addr_len)
{
    int i;
    int sender_index = -1;
    int room_id      = DEFAULT_ROOM_ID;

    mutex_lock(&state_mutex);

    /* Localiza o índice do remetente pelo endereço UDP. */
    for (i = 0; i < KC_MAX_CLIENTS; i++) {
        if (clients[i].active && clients[i].udp_registered &&
            same_udp_endpoint(&clients[i].udp_addr, clients[i].udp_addr_len,
                              addr, addr_len)) {
            sender_index = i;
            room_id      = clients[i].room_id;
            break;
        }
    }

    if (sender_index < 0) {
        /* Pacote de endereço desconhecido: descarta sem retransmitir. */
        mutex_unlock(&state_mutex);
        return;
    }

    /*
     * Monta pacote etiquetado com o nick do emissor para que os clientes
     * possam identificar visualmente quem está falando (indicador de voz).
     *
     * Formato do pacote retransmitido:
     *   [ nick do emissor : KC_MAX_NICK bytes, preenchido com '\0' ]
     *   [ dados PCM brutos do cliente                              ]
     *
     * O receptor extrai os primeiros KC_MAX_NICK bytes como string
     * (terminada em '\0') para obter o nick, e o restante como PCM.
     */
    {
        char tagged[KC_MAX_NICK + 1500];  /* nick (32) + MTU máximo (1500) */
        int  tagged_len;

        if (packet_len > 1500) packet_len = 1500;  /* trunca se necessário */

        memset(tagged, 0, KC_MAX_NICK);
        strncpy(tagged, clients[sender_index].nick, KC_MAX_NICK - 1);
        memcpy(tagged + KC_MAX_NICK, packet, (size_t)packet_len);
        tagged_len = KC_MAX_NICK + packet_len;

        /* Retransmite para os demais membros registrados da mesma sala. */
        for (i = 0; i < KC_MAX_CLIENTS; i++) {
            if (!clients[i].active         ||
                !clients[i].udp_registered ||
                clients[i].room_id != room_id ||
                i == sender_index) {
                continue;  /* pula: inativo, sem voz, outra sala ou remetente */
            }

            sendto(audio_socket, tagged, tagged_len, 0,
                   (struct sockaddr *)&clients[i].udp_addr,
                   clients[i].udp_addr_len);
        }
    }

    mutex_unlock(&state_mutex);
}

/**
 * audio_relay_loop — Thread dedicada ao serviço de voz UDP.
 *
 * Fica em laço infinito chamando recvfrom() no socket UDP.
 * Cada datagrama recebido é classificado em:
 *   • Pacote de registro ("KCVOICE <nick>"): associa endereço ao nick.
 *   • Pacote de áudio (PCM bruto):           retransmite para a sala.
 *
 * A verificação por strlen(KC_AUDIO_MAGIC) garante que o buffer contém
 * bytes suficientes antes de usar memcmp().
 */
static thread_return_t THREAD_CALL audio_relay_loop(void *arg)
{
    (void)arg;  /* argumento não utilizado */

    while (1) {
        char                   packet[1500];   /* MTU Ethernet típico */
        struct sockaddr_storage addr;
        socklen_t               addr_len = sizeof(addr);

        int received = recvfrom(audio_socket, packet, sizeof(packet), 0,
                                (struct sockaddr *)&addr, &addr_len);

        if (received <= 0) {
            continue;  /* erro de rede ou pacote vazio: tenta novamente */
        }

        /* Verifica se é um pacote de registro de endpoint de voz. */
        if (received >= (int)strlen(KC_AUDIO_MAGIC) &&
            memcmp(packet, KC_AUDIO_MAGIC, strlen(KC_AUDIO_MAGIC)) == 0) {

            /* Converte para string com terminador antes de processar. */
            char text[KC_MAX_MESSAGE];
            int  copy_len = received < (int)sizeof(text) - 1
                            ? received
                            : (int)sizeof(text) - 1;

            memcpy(text, packet, (size_t)copy_len);
            text[copy_len] = '\0';
            register_audio_endpoint(text, &addr, addr_len);
            continue;
        }

        /* Pacote de áudio PCM bruto: retransmite para a sala. */
        relay_audio_packet(packet, received, &addr, addr_len);
    }

    return THREAD_RETURN;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Thread de cliente TCP (handle_client)
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * handle_client — Thread de atendimento de um cliente TCP.
 *
 * Ciclo de vida:
 *   1. Solicita nickname → valida (único, não-HTTP, sanitizado).
 *   2. Anuncia entrada no Lobby.
 *   3. Loop de mensagens: recebe linha → comanda ou transmite.
 *   4. Ao sair (comando /sair ou conexão fechada): anuncia saída e limpa.
 *
 * Cada cliente possui sua própria thread; o estado compartilhado
 * (clients[], rooms[]) é sempre acessado com state_mutex bloqueado.
 */
static thread_return_t THREAD_CALL handle_client(void *arg)
{
    Client *client  = (Client *)arg;
    char    message[KC_MAX_MESSAGE];
    char    packet[KC_MAX_PACKET];
    char    notice[KC_MAX_PACKET];
    char    room_name_snap[KC_MAX_ROOM_NAME];
    int     received;
    int     room_id;

    /* ── Fase 1: obtenção do nickname ───────────────────────────────────── */

    /* Solicita nickname ao cliente recém-conectado. */
    if (net_send_text(client->socket, "Digite seu nickname:\n") != 0) {
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }

    /* Lê o nickname enviado pelo cliente. */
    received = net_recv_line(client->socket, client->nick, sizeof(client->nick));
    if (received <= 0) {
        /* Conexão fechada antes de enviar nick. */
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }

    /* Rejeita conexões HTTP acidentais (navegadores, healthchecks). */
    if (looks_like_http_request(client->nick)) {
        net_send_text(client->socket,
            "KelpsChat usa TCP texto puro. "
            "Conecte com o cliente do projeto.\n");
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }

    /* Remove caracteres inválidos e garante nick não-vazio. */
    sanitize_nick(client->nick);

    /* Verifica unicidade do nick antes de anunciar a entrada. */
    mutex_lock(&state_mutex);
    if (nick_exists_unlocked(client->nick, client)) {
        send_to_client(client,
            "[servidor] Esse nickname ja esta em uso. "
            "Conecte novamente com outro nome.\n");
        mutex_unlock(&state_mutex);
        net_close(client->socket);
        remove_client(client);
        return THREAD_RETURN;
    }
    mutex_unlock(&state_mutex);

    /* ── Fase 2: anúncio de entrada no Lobby ────────────────────────────── */

    /* Anuncia a chegada para os demais membros do Lobby. */
    snprintf(notice, sizeof(notice), "%s entrou no Lobby.", client->nick);
    protocol_format_notice(packet, sizeof(packet), notice);
    printf("%s", packet);   /* log no console do servidor */
    broadcast_room(DEFAULT_ROOM_ID, packet, client);

    /* Envia boas-vindas ao próprio cliente. */
    net_send_text(client->socket,
        "[servidor] Voce entrou no Lobby. Use /ajuda para ver comandos.\n");

    /* Envia as últimas mensagens do Lobby (histórico persistido em disco). */
    history_send(client, "Lobby");

    /* ── Fase 3: laço principal de mensagens ────────────────────────────── */

    while (client->active) {
        received = net_recv_line(client->socket, message, sizeof(message));

        if (received <= 0) {
            break;  /* conexão encerrada pelo cliente ou erro de rede */
        }

        /* Remove newlines residuais e ignora linhas vazias. */
        protocol_trim_newline(message);
        if (message[0] == '\0') {
            continue;
        }

        /* Comando de desconexão explícita: encerra o laço. */
        if (protocol_is_quit_command(message)) {
            break;
        }

        /* Tenta tratar como comando; se não for, transmite como chat. */
        if (handle_command(client, message)) {
            continue;
        }

        /* ── Rate limiting: máximo KC_RATE_LIMIT_PER_SEC msgs/seg ────────── */
        {
            time_t now = time(NULL);
            if (now != client->rate_window) {
                client->rate_window = now;
                client->rate_count  = 0;
            }
            client->rate_count++;
            if (client->rate_count > KC_RATE_LIMIT_PER_SEC) {
                send_notice(client,
                    "Limite de mensagens atingido. Aguarde um instante.");
                continue;
            }
        }

        /* Formata a mensagem no padrão "[sala] nick: texto\n". */
        mutex_lock(&state_mutex);
        room_id = client->room_id;
        copy_limited(room_name_snap, sizeof(room_name_snap),
                     room_name_by_id_unlocked(room_id));
        snprintf(packet, sizeof(packet), "[%s] %s: %s\n",
                 room_name_snap, client->nick, message);
        mutex_unlock(&state_mutex);

        printf("%s", packet);
        broadcast_room(room_id, packet, client);
        g_total_messages++;
        history_append(room_name_snap, packet);
        /* Nota: o remetente é excluído do broadcast porque:
         *  - O cliente terminal já viu a própria mensagem via echo do stdin.
         *  - O cliente macOS adiciona a mensagem localmente ao enviá-la,
         *    evitando duplicata se o servidor devolvesse o echo. */
    }

    /* ── Fase 4: desconexão e limpeza ───────────────────────────────────── */

    mutex_lock(&state_mutex);
    room_id = client->room_id;
    snprintf(notice, sizeof(notice), "%s saiu do chat.", client->nick);
    mutex_unlock(&state_mutex);

    protocol_format_notice(packet, sizeof(packet), notice);
    printf("%s", packet);           /* log no servidor */
    broadcast_room(room_id, packet, client);  /* notifica a sala */

    net_close(client->socket);
    remove_client(client);

    return THREAD_RETURN;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * server_run — Ponto de entrada do servidor
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Inicializa a rede, cria os sockets TCP e UDP, inicia a thread de voz
 * e entra no laço de aceitação de novas conexões TCP.
 *
 * Sequência de inicialização:
 *   1. net_init()          — Winsock / SIGPIPE
 *   2. mutex_init()        — protege clients[] e rooms[]
 *   3. init_rooms()        — cria o Lobby
 *   4. net_create_server_socket()     — TCP na porta especificada
 *   5. net_create_udp_server_socket() — UDP na mesma porta
 *   6. thread_create(audio_relay_loop) — thread de voz
 *   7. Loop accept() → add_client() → thread_create(handle_client)
 *
 * @param port  String com o número de porta (ex.: "5555").
 * @return      0 em saída normal, 1 em erro de inicialização.
 */
int server_run(const char *port)
{
    socket_t server_socket;
    thread_t audio_thread;

    /* Desabilita buffer de saída para que logs apareçam imediatamente. */
    setvbuf(stdout, NULL, _IONBF, 0);

    /* Passo 1: inicializa subsistema de rede (Winsock / SIGPIPE). */
    if (net_init() != 0) {
        fprintf(stderr, "Erro ao inicializar rede.\n");
        return 1;
    }

    /* Passo 2: inicializa o mutex de estado compartilhado. */
    if (mutex_init(&state_mutex) != 0) {
        fprintf(stderr, "Erro ao inicializar mutex.\n");
        net_cleanup();
        return 1;
    }

    /* Passo 3: cria o Lobby e inicializa infraestrutura de histórico. */
    g_start_time = time(NULL);
    init_rooms();
    init_log_dir();

    /* Passo 4: cria socket TCP e coloca em listen. */
    server_socket = net_create_server_socket(port, KC_MAX_CLIENTS);
    if (server_socket == SOCKET_INVALID) {
        fprintf(stderr, "Erro ao abrir servidor TCP na porta %s. Codigo: %d\n",
                port, net_last_error());
        mutex_destroy(&state_mutex);
        net_cleanup();
        return 1;
    }

    /* Passo 5: cria socket UDP para o serviço de voz. */
    audio_socket = net_create_udp_server_socket(port);
    if (audio_socket == SOCKET_INVALID) {
        fprintf(stderr,
                "Erro ao abrir servidor UDP de voz na porta %s. Codigo: %d\n",
                port, net_last_error());
        net_close(server_socket);
        mutex_destroy(&state_mutex);
        net_cleanup();
        return 1;
    }

    /* Passo 6: inicia thread dedicada ao relay de áudio UDP. */
    if (thread_create(&audio_thread, audio_relay_loop, NULL) != 0) {
        fprintf(stderr, "Falha ao criar thread de voz.\n");
        net_close(audio_socket);
        net_close(server_socket);
        mutex_destroy(&state_mutex);
        net_cleanup();
        return 1;
    }
    thread_detach(audio_thread);  /* thread de voz roda indefinidamente */

    /* Exibe informações de inicialização. */
    printf("KelpsChat servidor online\n");
    printf("Porta TCP texto: %s\n", port);
    printf("Porta UDP voz:   %s\n", port);
    printf("Clientes devem conectar usando o IP deste servidor e a porta %s.\n",
           port);
    printf("Comandos: /ajuda, /salas, /criar <sala>, /entrar <sala>, "
           "/sair-sala, /voz on\n");
    printf("Aguardando clientes...\n");

    /* Passo 7: laço de aceitação de novas conexões TCP. */
    while (1) {
        struct sockaddr_storage client_addr;
        socklen_t client_addr_len = sizeof(client_addr);
        Client   *client;

        socket_t client_socket = accept(server_socket,
                                        (struct sockaddr *)&client_addr,
                                        &client_addr_len);

        if (client_socket == SOCKET_INVALID) {
            /* accept() falhou (ex.: sinal recebido); tenta novamente. */
            fprintf(stderr, "Falha no accept. Codigo: %d\n", net_last_error());
            continue;
        }

        /* ── TCP Keepalive ──────────────────────────────────────────────
         * Ativa sondagem periódica da conexão para detectar clientes que
         * desapareceram sem enviar FIN (ex.: queda de rede, processo
         * morto abruptamente, terminal fechado com força).
         *
         * Sem keepalive, recv() bloquearia para sempre em um socket cuja
         * outra ponta sumiu — o cliente ficaria "fantasma" no servidor.
         *
         * Parâmetros escolhidos (POSIX):
         *   idle    = 15 s  → inicia sondagem após 15 s de inatividade
         *   intvl   =  5 s  → intervalo entre sondas
         *   cnt     =  3    → declara morto após 3 falhas consecutivas
         *
         * Tempo total de detecção: 15 + (5 × 3) = 30 s no pior caso.
         */
        {
            int keepalive = 1;
            setsockopt(client_socket, SOL_SOCKET, SO_KEEPALIVE,
                       (const char *)&keepalive, sizeof(keepalive));
#ifndef _WIN32
            {
                int keepidle  = 15;   /* segundos de inatividade antes da 1ª sonda */
                int keepintvl =  5;   /* segundos entre sondas                     */
                int keepcnt   =  3;   /* número de sondas antes de declarar morto  */
#  ifdef TCP_KEEPALIVE          /* macOS / BSD                                */
                setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPALIVE,
                           &keepidle, sizeof(keepidle));
#  elif defined(TCP_KEEPIDLE)   /* Linux                                      */
                setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPIDLE,
                           &keepidle, sizeof(keepidle));
#  endif
                setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPINTVL,
                           &keepintvl, sizeof(keepintvl));
                setsockopt(client_socket, IPPROTO_TCP, TCP_KEEPCNT,
                           &keepcnt, sizeof(keepcnt));
            }
#endif
        }

        /* Registra o cliente no array global. */
        client = add_client(client_socket);
        if (client == NULL) {
            /* Servidor cheio: informa o cliente e fecha a conexão. */
            net_send_text(client_socket,
                "[servidor] Chat cheio. Tente novamente mais tarde.\n");
            net_close(client_socket);
            continue;
        }

        /* Cria thread de atendimento para o novo cliente. */
        if (thread_create(&client->thread, handle_client, client) != 0) {
            fprintf(stderr, "Falha ao criar thread do cliente.\n");
            net_close(client_socket);
            remove_client(client);
            continue;
        }

        /* Detach: recursos liberados automaticamente ao término da thread. */
        thread_detach(client->thread);
    }

    /* Código de limpeza (inalcançável no servidor sem sinal de parada,
     * mas presente para boa prática e análise estática). */
    net_close(audio_socket);
    net_close(server_socket);
    mutex_destroy(&state_mutex);
    net_cleanup();
    return 0;
}
