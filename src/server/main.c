#include "server.h"

#include <stdio.h>

int main(int argc, char **argv)
{
    const char *port = "5555";

    if (argc >= 2) {
        port = argv[1];
    }

    return server_run(port);
}
