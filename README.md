# KelpsChat

MVP de chat cliente/servidor em C para a disciplina Programacao de Software Basico em C.

O projeto implementa:

- servidor TCP em C;
- multiplos clientes simultaneos;
- uma thread por cliente conectado;
- nickname por cliente;
- broadcast das mensagens para os demais clientes;
- comando `/sair`;
- camada de compatibilidade para Linux, macOS e Windows;
- Docker para executar o servidor.

## Estrutura

```text
src/
  common/    Codigo compartilhado de rede, threads e protocolo
  server/    Servidor TCP multi-cliente
  client/    Cliente terminal
docs/        Documentacao tecnica inicial
```

## Compilar no macOS ou Linux

```sh
make
```

Executar servidor:

```sh
./build/server 5555
```

Executar cliente em outro terminal:

```sh
./build/client 127.0.0.1 5555
```

## Compilar no Windows

Com MinGW:

```bat
gcc -std=c11 -Wall -Wextra -Isrc/common src/client/main.c src/common/net.c src/common/thread.c src/common/protocol.c -lws2_32 -o client.exe
```

Depois:

```bat
client.exe IP_DO_SERVIDOR 5555
```

## Rodar o servidor com Docker

```sh
docker compose up --build
```

O servidor ficara disponivel na porta `5555`.

## Comandos do cliente

- Digite mensagens normalmente para enviar ao chat.
- Use `/sair` para encerrar a conexao.

## Proximas evolucoes

- salas de texto;
- mensagens privadas;
- persistencia de historico;
- canal UDP para voz;
- compressao de audio com Opus;
- frontend desktop em Python ou Electron.
