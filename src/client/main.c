/**
 * main.c — Cliente de linha de comando do KelpsChat
 *
 * Implementa um cliente TCP simples que se comunica com o servidor
 * KelpsChat. Usa duas threads para permitir envio e recebimento
 * de mensagens de forma simultânea (I/O concorrente):
 *
 *   Thread principal  → lê stdin com fgets() e envia ao servidor via TCP.
 *   Thread receptora  → lê do socket TCP e imprime na saída padrão.
 *
 * ─── Uso ─────────────────────────────────────────────────────────────────
 *   ./client                     — solicita IP e usa porta padrão 5555
 *   ./client <host>              — usa host informado e porta padrão 5555
 *   ./client <host> <porta>      — usa host e porta informados
 *
 * ─── Fluxo de conexão ────────────────────────────────────────────────────
 *   1. Conecta ao servidor via TCP.
 *   2. Inicia thread receptora (receive_messages).
 *   3. Lê linhas do stdin e as envia ao servidor.
 *   4. Ao digitar "/sair" (ou fechar o stdin), encerra a conexão.
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#include "net.h"
#include "protocol.h"
#include "thread.h"

#include <signal.h>   /* signal, SIGINT, SIGTERM          */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Variáveis globais para o handler de sinal ───────────────────────────── */

/**
 * g_signal_socket — socket a fechar quando SIGINT/SIGTERM for recebido.
 *
 * Acessado pelo handler de sinal (contexto assíncrono/async-signal-safe).
 * Declarado volatile para evitar que o compilador faça cache em registrador.
 * Inicializado como SOCKET_INVALID; atualizado pelo main() antes de conectar.
 */
static volatile socket_t g_signal_socket = SOCKET_INVALID;

/**
 * signal_handler — Handler de SIGINT (Ctrl+C) e SIGTERM.
 *
 * Fecha o socket TCP para que:
 *   1. O SO envie FIN ao servidor (desconexão graciosa).
 *   2. A thread receptora (bloqueada em recv()) receba erro/0 e encerre.
 *   3. O servidor detecte a desconexão e notifique os demais clientes.
 *
 * close() / closesocket() é async-signal-safe no POSIX.
 * Em seguida, restaura o handler padrão e re-envia o sinal para que o
 * processo termine normalmente (sem precisar chamar exit() diretamente).
 */
static void signal_handler(int sig)
{
    if (g_signal_socket != SOCKET_INVALID) {
        net_close((socket_t)g_signal_socket);
        g_signal_socket = SOCKET_INVALID;
    }
    /* Restaura handler padrão e re-envia para encerramento normal. */
    signal(sig, SIG_DFL);
    raise(sig);
}

/* ── Estrutura de contexto compartilhado entre as threads ────────────────── */

/**
 * ClientContext — Dados compartilhados entre a thread principal e a receptora.
 *
 * @param socket   Descritor TCP da conexão com o servidor.
 * @param running  Flag de controle do laço de recebimento.
 *                 Declarado como `volatile` para garantir que a thread
 *                 principal sempre leia o valor mais recente da memória,
 *                 evitando que o compilador o mantenha em registrador.
 */
typedef struct ClientContext {
    socket_t     socket;
    volatile int running;  /* lido por duas threads: main e receptora */
} ClientContext;

/* ═══════════════════════════════════════════════════════════════════════════
 * Thread receptora — recebe e exibe mensagens do servidor
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * receive_messages — Thread que lê mensagens do servidor e as imprime.
 *
 * Fica em laço enquanto ctx->running for verdadeiro e a conexão
 * TCP estiver aberta. Cada linha recebida é impressa na saída padrão
 * seguida de newline.
 *
 * Ao detectar o fechamento da conexão (recv retorna <= 0), sinaliza
 * encerramento definindo ctx->running = 0, o que fará a thread principal
 * sair do laço de entrada do usuário.
 *
 * fflush(stdout) após cada print garante que a mensagem apareça
 * imediatamente, mesmo quando a saída está redirecionada para arquivo.
 */
static thread_return_t THREAD_CALL receive_messages(void *arg)
{
    ClientContext *ctx = (ClientContext *)arg;
    char           line[KC_MAX_PACKET];

    while (ctx->running) {
        int received = net_recv_line(ctx->socket, line, sizeof(line));

        if (received <= 0) {
            /* Conexão encerrada pelo servidor ou erro de rede. */
            printf("\n[cliente] Conexao com o servidor encerrada.\n");
            ctx->running = 0;  /* sinaliza à thread principal para parar */
            break;
        }

        /* Exibe a linha recebida com newline e limpa o buffer. */
        printf("%s\n", line);
        fflush(stdout);
    }

    return THREAD_RETURN;
}

/* ═══════════════════════════════════════════════════════════════════════════
 * Função auxiliar — uso correto do programa
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * print_usage — Exibe instruções de uso no fluxo de erro padrão (stderr).
 *
 * Mensagens de uso devem ir para stderr (não stdout) para que possam
 * ser redirecionadas independentemente da saída normal do programa.
 *
 * @param program  Nome do executável (argv[0]).
 */
static void print_usage(const char *program)
{
    fprintf(stderr, "Uso: %s [host] [porta]\n", program);
    fprintf(stderr, "Exemplo: %s 127.0.0.1 %s\n", program, KC_DEFAULT_PORT);
}

/* ═══════════════════════════════════════════════════════════════════════════
 * main — Ponto de entrada do cliente
 * ═══════════════════════════════════════════════════════════════════════════ */

/**
 * Fluxo principal:
 *   1. Processa argumentos de linha de comando (host e porta).
 *   2. Se o host não for fornecido, solicita ao usuário via stdin.
 *   3. Inicializa a rede e conecta ao servidor TCP.
 *   4. Cria a thread receptora.
 *   5. Laço de entrada: lê stdin, envia ao servidor, verifica /sair.
 *   6. Aguarda a thread receptora e libera recursos.
 *
 * @return  0 em encerramento normal, 1 em erro.
 */
int main(int argc, char **argv)
{
    char       host_input[128];   /* buffer para o host digitado pelo usuário */
    char       port_input[16];    /* buffer para a porta (string)             */
    const char *host = NULL;
    const char *port = KC_DEFAULT_PORT;
    ClientContext ctx;
    thread_t      receiver_thread;
    char          input[KC_MAX_MESSAGE];

    /* ── Validação de argumentos ─────────────────────────────────────────── */

    if (argc > 3) {
        /* Mais de dois argumentos: uso incorreto. */
        print_usage(argv[0]);
        return 1;
    }

    /* ── Obtém o host (argumento ou entrada interativa) ──────────────────── */

    if (argc >= 2) {
        /* Host fornecido como argumento de linha de comando. */
        host = argv[1];
    } else {
        /* Solicita o endereço do servidor ao usuário. */
        printf("IP ou host do servidor: ");
        if (fgets(host_input, sizeof(host_input), stdin) == NULL) {
            return 1;  /* stdin fechado inesperadamente */
        }
        protocol_trim_newline(host_input);

        /* Se o usuário pressionar Enter sem digitar, usa localhost. */
        if (host_input[0] == '\0') {
            snprintf(host_input, sizeof(host_input), "127.0.0.1");
        }
        host = host_input;
    }

    /* ── Obtém a porta ───────────────────────────────────────────────────── */

    if (argc == 3) {
        /* Porta fornecida como segundo argumento. */
        port = argv[2];
    } else {
        /* Usa a porta padrão e informa ao usuário. */
        snprintf(port_input, sizeof(port_input), "%s", KC_DEFAULT_PORT);
        port = port_input;
        printf("Porta: %s\n", port);
    }

    /* ── Inicialização da rede ───────────────────────────────────────────── */

    if (net_init() != 0) {
        fprintf(stderr, "Erro ao inicializar rede.\n");
        return 1;
    }

    /* ── Handlers de sinal para desconexão graciosa ──────────────────────── */

    /*
     * Registra handlers para SIGINT (Ctrl+C) e SIGTERM (kill / encerramento
     * pelo SO). Sem esses handlers, o processo morreria abruptamente sem
     * fechar o socket TCP — o servidor levaria até 30 s para detectar a
     * saída via TCP keepalive. Com o handler, o socket é fechado antes de
     * o processo terminar: o SO envia FIN ao servidor imediatamente, e o
     * servidor anuncia a desconexão aos outros clientes em < 1 s.
     */
    signal(SIGINT,  signal_handler);
    signal(SIGTERM, signal_handler);

    /* ── Conexão ao servidor ─────────────────────────────────────────────── */

    ctx.socket  = net_connect_to_server(host, port);
    ctx.running = 1;

    if (ctx.socket == SOCKET_INVALID) {
        fprintf(stderr,
                "Nao foi possivel conectar em %s:%s. Codigo: %d\n",
                host, port, net_last_error());
        net_cleanup();
        return 1;
    }

    /* Expõe o socket ao handler de sinal após confirmar conexão bem-sucedida. */
    g_signal_socket = ctx.socket;

    printf("Conectado em %s:%s\n", host, port);
    printf("Digite /ajuda para ver os comandos.\n");

    /* ── Criação da thread receptora ─────────────────────────────────────── */

    if (thread_create(&receiver_thread, receive_messages, &ctx) != 0) {
        fprintf(stderr, "Erro ao criar thread receptora.\n");
        net_close(ctx.socket);
        net_cleanup();
        return 1;
    }

    /* ── Laço principal: lê stdin e envia ao servidor ────────────────────── */

    /*
     * fgets() bloqueia até que o usuário pressione Enter ou stdin feche.
     * O laço verifica ctx.running para sair caso o servidor encerre a
     * conexão (sinalizado pela thread receptora).
     */
    while (ctx.running && fgets(input, sizeof(input), stdin) != NULL) {
        /* Remove '\n' do final para enviar o texto limpo. */
        protocol_trim_newline(input);

        /* Envia o texto e um newline separados para compatibilidade. */
        if (net_send_text(ctx.socket, input)   != 0 ||
            net_send_text(ctx.socket, "\n")    != 0) {
            printf("[cliente] Falha ao enviar mensagem.\n");
            ctx.running = 0;
            break;
        }

        /* Verifica se o usuário digitou um comando de saída. */
        if (protocol_is_quit_command(input)) {
            ctx.running = 0;
            break;
        }
    }

    /* ── Encerramento e limpeza ──────────────────────────────────────────── */

    /* Invalida o ponteiro global antes de fechar para evitar double-close
     * caso um sinal chegue exatamente neste momento. */
    g_signal_socket = SOCKET_INVALID;

    /* Fecha o socket para que recv() na thread receptora retorne 0. */
    net_close(ctx.socket);

    /* Aguarda a thread receptora terminar antes de limpar a rede. */
    thread_join(receiver_thread);

    net_cleanup();
    return 0;
}
