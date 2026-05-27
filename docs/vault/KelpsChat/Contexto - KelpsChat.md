# Contexto - KelpsChat

> Entrada curta e confiavel para humanos e agentes entenderem o projeto antes de mexer.

## Objetivo

Construir um chat cliente/servidor em C para trabalho avaliativo da disciplina Programacao de Software Basico em C. A entrega precisa demonstrar sockets, arquitetura cliente/servidor, multiplos clientes, threads/processos, codigo comentado, relatorio tecnico e apresentacao pratica.

## Repositorios / caminhos

```text
Projeto: /Volumes/Davi SSD 1/PROJETOS/KelpsChat
Vault: /Volumes/Davi SSD 1/SegundoCerebroObsidian/Segundo Cerebro dev/01 - Projetos/KelpsChat
PDF do enunciado: /Users/ghoul/Downloads/TRABALHO-AVALIATIVO.pdf
```

## Stack

- C puro no backend
- TCP sockets
- Threads
- Terminal como cliente inicial
- Docker para rodar o servidor

## Como rodar / validar

```bash
cd "/Volumes/Davi SSD 1/PROJETOS/KelpsChat"
make
./build/server 5555
./build/client 127.0.0.1 5555
docker compose up --build
```

## Onde comecar

- Servidor: `src/server/server.c`
- Cliente terminal: `src/client/main.c`
- Compatibilidade de sockets: `src/common/net.c`
- Compatibilidade de threads: `src/common/thread.c`
- Constantes/protocolo: `src/common/protocol.h`

## Decisoes importantes

- O MVP usa TCP textual com uma mensagem por linha.
- O servidor cria uma thread por cliente.
- O broadcast atual envia mensagens para todos os outros clientes.
- O codigo comum encapsula diferencas POSIX/Windows.
- Docker roda apenas o servidor; clientes podem rodar no terminal do macOS, Linux ou Windows.

## Pontos de atencao

- Nao transformar o servidor em HTTP; ele usa TCP texto puro.
- Nao quebrar compatibilidade Windows ao mexer em sockets ou threads.
- Se adicionar salas, preservar o MVP funcionando.
- Se adicionar voz, separar TCP para controle/texto e UDP para audio.

## Links

- [[KelpsChat]]
- [[STATUS - KelpsChat]]
- [[Arquitetura - KelpsChat]]
- [[Roadmap - KelpsChat]]

## Tags

#projeto #contexto-agente #c #sockets
