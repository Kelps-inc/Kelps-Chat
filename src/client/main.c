#include "net.h"
#include "protocol.h"
#include "thread.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ClientContext {
    socket_t socket;
    int running;
} ClientContext;

static thread_return_t THREAD_CALL receive_messages(void *arg)
{
    ClientContext *ctx = (ClientContext *)arg;
    char line[KC_MAX_PACKET];

    while (ctx->running) {
        int received = net_recv_line(ctx->socket, line, sizeof(line));
        if (received <= 0) {
            printf("\n[cliente] Conexao com o servidor encerrada.\n");
            ctx->running = 0;
            break;
        }

        printf("%s\n", line);
        fflush(stdout);
    }

    return THREAD_RETURN;
}

static void print_usage(const char *program)
{
    printf("Uso: %s [host] [porta]\n", program);
    printf("Exemplo: %s 127.0.0.1 %s\n", program, KC_DEFAULT_PORT);
}

int main(int argc, char **argv)
{
    char host_input[128];
    char port_input[16];
    const char *host = NULL;
    const char *port = KC_DEFAULT_PORT;
    ClientContext ctx;
    thread_t receiver_thread;
    char input[KC_MAX_MESSAGE];

    if (argc > 3) {
        print_usage(argv[0]);
        return 1;
    }

    if (argc >= 2) {
        host = argv[1];
    } else {
        printf("IP ou host do servidor: ");
        if (fgets(host_input, sizeof(host_input), stdin) == NULL) {
            return 1;
        }
        protocol_trim_newline(host_input);
        if (host_input[0] == '\0') {
            snprintf(host_input, sizeof(host_input), "127.0.0.1");
        }
        host = host_input;
    }

    if (argc == 3) {
        port = argv[2];
    } else {
        snprintf(port_input, sizeof(port_input), "%s", KC_DEFAULT_PORT);
        port = port_input;
        printf("Porta: %s\n", port);
    }

    if (net_init() != 0) {
        fprintf(stderr, "Erro ao inicializar rede.\n");
        return 1;
    }

    ctx.socket = net_connect_to_server(host, port);
    ctx.running = 1;

    if (ctx.socket == SOCKET_INVALID) {
        fprintf(stderr, "Nao foi possivel conectar em %s:%s. Codigo: %d\n", host, port, net_last_error());
        net_cleanup();
        return 1;
    }

    printf("Conectado em %s:%s\n", host, port);
    printf("Digite /ajuda para ver os comandos.\n");

    if (thread_create(&receiver_thread, receive_messages, &ctx) != 0) {
        fprintf(stderr, "Erro ao criar thread receptora.\n");
        net_close(ctx.socket);
        net_cleanup();
        return 1;
    }

    while (ctx.running && fgets(input, sizeof(input), stdin) != NULL) {
        protocol_trim_newline(input);

        if (net_send_text(ctx.socket, input) != 0 || net_send_text(ctx.socket, "\n") != 0) {
            printf("[cliente] Falha ao enviar mensagem.\n");
            ctx.running = 0;
            break;
        }

        if (protocol_is_quit_command(input)) {
            ctx.running = 0;
            break;
        }
    }

    net_close(ctx.socket);
    thread_join(receiver_thread);
    net_cleanup();
    return 0;
}
