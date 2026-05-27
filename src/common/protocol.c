/**
 * protocol.c — Implementação das funções auxiliares do protocolo KelpsChat
 *
 * Contém as rotinas de manipulação de strings usadas tanto pelo servidor
 * quanto pelo cliente para formatar e validar mensagens.
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#include "protocol.h"

#include <stdio.h>   /* snprintf  */
#include <string.h>  /* strlen, strcmp */

/* ─────────────────────────────────────────────────────────────────────────
 * protocol_trim_newline
 * ───────────────────────────────────────────────────────────────────────── */

/**
 * Remove os caracteres de nova linha '\n' e retorno de carro '\r' que
 * fgets() costuma deixar ao final da string lida do terminal ou da rede.
 * A remoção é feita in-place, substituindo esses caracteres por '\0'.
 */
void protocol_trim_newline(char *text)
{
    size_t len = strlen(text);

    /* Percorre o final da string removendo '\n' e '\r' em sequência. */
    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r')) {
        text[len - 1] = '\0';
        len--;
    }
}

/* ─────────────────────────────────────────────────────────────────────────
 * protocol_is_quit_command
 * ───────────────────────────────────────────────────────────────────────── */

/**
 * Compara a string recebida com os três aliases de desconexão suportados.
 * Retorna 1 (verdadeiro) se for um comando de saída, 0 caso contrário.
 *
 * Aceitar múltiplos aliases ("/sair", "/quit", "/exit") torna o cliente
 * mais intuitivo para usuários de diferentes origens culturais.
 */
int protocol_is_quit_command(const char *text)
{
    return strcmp(text, "/sair") == 0 ||
           strcmp(text, "/quit") == 0 ||
           strcmp(text, "/exit") == 0;
}

/* ─────────────────────────────────────────────────────────────────────────
 * protocol_format_chat
 * ───────────────────────────────────────────────────────────────────────── */

/**
 * Gera uma mensagem de bate-papo no formato simples "nick: mensagem\n".
 *
 * Observação: o servidor utiliza o formato estendido "[sala] nick: texto\n"
 * construído diretamente em server.c para incluir o contexto da sala.
 * Esta função é usada como utilitário genérico e em possíveis extensões
 * futuras (ex.: cliente com interface TUI).
 */
void protocol_format_chat(char *out, size_t out_size,
                          const char *nick, const char *message)
{
    snprintf(out, out_size, "%s: %s\n", nick, message);
}

/* ─────────────────────────────────────────────────────────────────────────
 * protocol_format_notice
 * ───────────────────────────────────────────────────────────────────────── */

/**
 * Gera um aviso do servidor no formato "[servidor] mensagem\n".
 *
 * O prefixo "[servidor]" permite que o cliente distinga visualmente as
 * mensagens de sistema (entradas/saídas, erros) das mensagens normais
 * de bate-papo enviadas por outros usuários.
 */
void protocol_format_notice(char *out, size_t out_size, const char *message)
{
    snprintf(out, out_size, "[servidor] %s\n", message);
}
