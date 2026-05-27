# KelpsChat

MVP de chat cliente/servidor em C para a disciplina Programacao de Software Basico em C.

O projeto implementa:

- servidor TCP em C;
- multiplos clientes simultaneos;
- uma thread por cliente conectado;
- nickname por cliente;
- salas de texto isoladas;
- broadcast das mensagens apenas para usuarios da mesma sala;
- comando `/sair`;
- infraestrutura UDP para voz em tempo real por sala;
- camada de compatibilidade para Linux, macOS e Windows;
- Docker para executar o servidor;
- app nativo macOS em Swift, versao 1.0.

## Estrutura

```text
src/
  common/    Codigo compartilhado de rede, threads e protocolo
  server/    Servidor TCP multi-cliente
  client/    Cliente terminal
apps/
  macos/     App nativo macOS em Swift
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

Ou execute sem argumentos para o cliente perguntar o IP/host e usar a porta padrao `5555`:

```sh
./build/client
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

Ou:

```bat
client.exe
```

Nesse modo, o cliente pergunta o IP/host do servidor e usa a porta `5555`.

## Rodar o servidor com Docker

```sh
docker compose up --build
```

O servidor ficara disponivel na porta `5555` para TCP texto e UDP voz.

## App nativo macOS

O app macOS fica em `apps/macos/KelpsChatMac` e usa SwiftUI + Network.framework.

Design atual:

- interface escura com materiais translúcidos no estilo KGet;
- sidebar nativa/elastica, sem moldura interna falsa;
- detalhe principal redimensionavel ocupando a janela toda;
- identidade visual inspirada na Kelps Inc;
- ícone próprio em `apps/macos/KelpsChatMac/Resources/Assets/KelpsChatIcon.png`;
- app icon gerado em `build/macos/KelpsChat.app/Contents/Resources/KelpsChat.icns`;
- visual direcionado para uma mistura de Discord/TeamSpeak com acabamento macOS.

Compilar o app:

```sh
make macos-app
```

Ou:

```sh
./scripts/build_macos_app.sh
```

O bundle gerado fica em:

```text
build/macos/KelpsChat.app
```

Fluxo recomendado:

1. Rode o servidor com Docker.
2. Abra o `KelpsChat.app`.
3. Informe o IP/host do servidor.
4. Informe o nickname.
5. Clique em conectar.

O app 1.0 suporta texto, comandos de salas e registro inicial de voz UDP. Captura e reproducao real de audio entram na proxima etapa.

Nota de estabilidade: o app usa um layout SwiftUI manual com sidebar fixa para evitar crashes de Auto Layout observados com `NavigationSplitView` em macOS 26.x.

## Comandos do cliente

- Digite mensagens normalmente para enviar ao chat.
- Use `/ajuda` para listar comandos.
- Use `/salas` para listar salas.
- Use `/criar nome` para criar uma sala e entrar nela.
- Use `/entrar nome` para entrar em uma sala.
- Use `/sair-sala` para voltar ao Lobby.
- Use `/usuarios` para listar usuarios da sala atual.
- Use `/onde` para ver a sala atual.
- Use `/voz on` para ver as instrucoes de registro UDP de voz para futuros frontends.
- Use `/sair` para encerrar a conexao.

## Proximas evolucoes

- mensagens privadas;
- persistencia de historico;
- cliente grafico em Python;
- evolucao do app nativo macOS;
- captura/reproducao de audio no cliente;
- compressao de audio com Opus;
- frontend desktop em Python ou Electron.
