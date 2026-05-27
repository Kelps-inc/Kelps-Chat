#ifndef KELPSCHAT_PROTOCOL_H
#define KELPSCHAT_PROTOCOL_H

#include <stddef.h>

#define KC_MAX_NICK 32
#define KC_MAX_ROOM_NAME 32
#define KC_MAX_MESSAGE 512
#define KC_MAX_PACKET 768
#define KC_MAX_CLIENTS 32
#define KC_MAX_ROOMS 16
#define KC_DEFAULT_PORT "5555"
#define KC_AUDIO_MAGIC "KCVOICE"

void protocol_trim_newline(char *text);
int protocol_is_quit_command(const char *text);
void protocol_format_chat(char *out, size_t out_size, const char *nick, const char *message);
void protocol_format_notice(char *out, size_t out_size, const char *message);

#endif
