/**
 * protocol.h — Constantes e funções do protocolo KelpsChat
 *
 * Define todas as constantes compartilhadas entre servidor e cliente,
 * além das funções auxiliares de formatação de mensagens.
 *
 * ─── Protocolo TCP (texto) ───────────────────────────────────────────────
 *  • Toda linha termina com '\n' (line-feed, LF).
 *  • Mensagem de bate-papo : "[<sala>] <nick>: <texto>\n"
 *  • Aviso do servidor     : "[servidor] <texto>\n"
 *  • Comandos do cliente   : iniciam com '/'  (ex.: /ajuda, /criar, /entrar)
 *  • Encerramento de sessão: "/sair", "/quit" ou "/exit"
 *
 * ─── Protocolo UDP (voz) ─────────────────────────────────────────────────
 *  • Registro de endpoint  : "KCVOICE <nickname>" (sem '\n')
 *  • Pacotes de áudio      : PCM 16-bit com sinal, 16 kHz, mono
 *                            320 amostras por pacote = 640 bytes = 20 ms
 *
 * Disciplina : ARA0363 – Programação de Software Básico em C
 * Instituição: Estácio do Amazonas — Prof. Fabio Brasil
 */

#ifndef KELPSCHAT_PROTOCOL_H
#define KELPSCHAT_PROTOCOL_H

#include <stddef.h>   /* size_t */

/* ── Limites de tamanho ──────────────────────────────────────────────────── */

/** Comprimento máximo de um nickname, incluindo o '\0' terminador. */
#define KC_MAX_NICK        32

/** Comprimento máximo do nome de uma sala, incluindo o '\0' terminador. */
#define KC_MAX_ROOM_NAME   32

/** Comprimento máximo de uma mensagem de bate-papo (texto puro). */
#define KC_MAX_MESSAGE     512

/** Comprimento máximo de um pacote formatado pronto para envio pela rede. */
#define KC_MAX_PACKET      768

/* ── Capacidades do servidor ─────────────────────────────────────────────── */

/** Número máximo de clientes conectados simultaneamente. */
#define KC_MAX_CLIENTS     32

/** Número máximo de salas criadas simultaneamente (inclui o Lobby). */
#define KC_MAX_ROOMS       16

/* ── Porta padrão ────────────────────────────────────────────────────────── */

/**
 * Porta padrão usada tanto pelo TCP (bate-papo) quanto pelo UDP (voz).
 * Ambos os sockets escutam na mesma porta; o SO distingue pelo protocolo.
 */
#define KC_DEFAULT_PORT    "5555"

/* ── Histórico, moderação e rate limiting ────────────────────────────────── */

/** Número de mensagens enviadas ao cliente ao entrar em uma sala. */
#define KC_MAX_HISTORY_LINES   20

/** Limite de mensagens de chat por segundo por cliente (anti-spam). */
#define KC_RATE_LIMIT_PER_SEC   5

/* ── Identificador de pacote de voz ─────────────────────────────────────── */

/**
 * Prefixo mágico que identifica um pacote UDP de voz ou de registro.
 * Um datagrama começando com "KCVOICE" é interpretado como pedido de
 * registro de endpoint (ex.: "KCVOICE alice"); caso contrário, é tratado
 * como PCM bruto a ser retransmitido.
 */
#define KC_AUDIO_MAGIC     "KCVOICE"

/* ── Funções auxiliares do protocolo ─────────────────────────────────────── */

/**
 * protocol_trim_newline — Remove '\n' e '\r' do final da string.
 *
 * Útil para limpar linhas lidas com fgets() antes de processá-las.
 *
 * @param text  String a ser modificada in-place.
 */
void protocol_trim_newline(char *text);

/**
 * protocol_is_quit_command — Verifica se o texto é um comando de saída.
 *
 * Aceita "/sair", "/quit" e "/exit" como comandos equivalentes.
 *
 * @param text  Linha de comando a verificar (sem '\n').
 * @return      1 se for um comando de saída, 0 caso contrário.
 */
int protocol_is_quit_command(const char *text);

/**
 * protocol_format_chat — Formata uma mensagem de bate-papo simples.
 *
 * Produz a string "nick: mensagem\n" em out.
 * Nota: o servidor usa o formato estendido "[sala] nick: mensagem\n"
 * gerado diretamente no módulo server.c.
 *
 * @param out       Buffer de saída.
 * @param out_size  Tamanho do buffer (bytes).
 * @param nick      Nickname do remetente.
 * @param message   Texto da mensagem.
 */
void protocol_format_chat(char *out, size_t out_size,
                          const char *nick, const char *message);

/**
 * protocol_format_notice — Formata um aviso do servidor.
 *
 * Produz a string "[servidor] mensagem\n" em out.
 *
 * @param out       Buffer de saída.
 * @param out_size  Tamanho do buffer (bytes).
 * @param message   Texto do aviso.
 */
void protocol_format_notice(char *out, size_t out_size, const char *message);

#endif /* KELPSCHAT_PROTOCOL_H */
