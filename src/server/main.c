/**
 * main.c — Ponto de entrada do servidor KelpsChat
 *
 * Analisa os argumentos de linha de comando e delega a execução para
 * server_run(), que encapsula toda a lógica de rede e threading.
 *
 * Uso:
 *   ./server            — inicia na porta padrão (5555)
 *   ./server <porta>    — inicia na porta especificada
 *
 * Exemplos:
 *   ./server
 *   ./server 8080
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#include "server.h"

#include <stdio.h>   /* fprintf */

/**
 * main — Ponto de entrada do processo servidor.
 *
 * Aceita opcionalmente um número de porta como primeiro argumento.
 * Se não fornecido, usa a porta padrão definida em KC_DEFAULT_PORT ("5555").
 *
 * @param argc  Número de argumentos (incluindo o nome do programa).
 * @param argv  Vetor de argumentos: argv[0] = programa, argv[1] = porta.
 * @return      Código de saída: 0 em execução normal, 1 em erro de inicialização.
 */
int main(int argc, char **argv)
{
    /* Porta padrão: pode ser substituída pelo primeiro argumento. */
    const char *port = "5555";

    if (argc >= 2) {
        port = argv[1];   /* usa a porta fornecida pelo usuário */
    }

    if (argc > 2) {
        fprintf(stderr, "Uso: %s [porta]\n", argv[0]);
        fprintf(stderr, "Exemplo: %s 5555\n", argv[0]);
        return 1;
    }

    return server_run(port);
}
