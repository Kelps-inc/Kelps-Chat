#include "protocol.h"

#include <stdio.h>
#include <string.h>

void protocol_trim_newline(char *text)
{
    size_t len = strlen(text);

    while (len > 0 && (text[len - 1] == '\n' || text[len - 1] == '\r')) {
        text[len - 1] = '\0';
        len--;
    }
}

int protocol_is_quit_command(const char *text)
{
    return strcmp(text, "/sair") == 0 || strcmp(text, "/quit") == 0 || strcmp(text, "/exit") == 0;
}

void protocol_format_chat(char *out, size_t out_size, const char *nick, const char *message)
{
    snprintf(out, out_size, "%s: %s\n", nick, message);
}

void protocol_format_notice(char *out, size_t out_size, const char *message)
{
    snprintf(out, out_size, "[servidor] %s\n", message);
}
