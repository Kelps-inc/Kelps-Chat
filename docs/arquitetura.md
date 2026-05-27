# Arquitetura do MVP

O KelpsChat usa uma arquitetura cliente/servidor com comunicacao via sockets TCP.

## Componentes

- Servidor: recebe conexoes, registra nicknames, gerencia salas e retransmite mensagens.
- Cliente: conecta no servidor, envia nickname e troca mensagens pelo terminal.
- App macOS: frontend nativo em Swift para conectar no servidor C.
- Common: camada compartilhada com rede, threads e protocolo.

## Concorrencia

O servidor cria uma thread para cada cliente aceito. Cada thread fica responsavel por ler mensagens daquele cliente. Quando uma mensagem chega, o servidor percorre a lista de clientes conectados e envia a mensagem apenas para usuarios da mesma sala.

O cliente tambem usa duas threads:

- thread principal: le entrada do terminal e envia para o servidor;
- thread receptora: escuta mensagens vindas do servidor e imprime no terminal.

## Salas

Todo cliente entra no `Lobby` por padrao. O servidor mantem uma lista de salas e cada cliente possui um `room_id`. O broadcast de texto usa esse `room_id` para isolar conversas.

Comandos atuais:

```text
/salas
/criar Estudos
/entrar Estudos
/sair-sala
/usuarios
/onde
```

## Protocolo

O MVP usa mensagens de texto terminadas por quebra de linha. Essa escolha facilita debug, apresentacao em sala e evolucao futura para comandos como `/criar`, `/entrar` e `/usuarios`.

Fluxo inicial:

```text
Cliente -> Servidor: nickname
Servidor -> Todos: aviso de entrada
Cliente -> Servidor: mensagem
Servidor -> Sala atual: [Sala] nickname: mensagem
Cliente -> Servidor: /sair
Servidor -> Todos: aviso de saida
```

## Evolucao planejada

As salas de texto ja usam `room_id`. A proxima evolucao natural e adicionar historico por sala e mensagens privadas.

Para voz, a arquitetura devera adicionar UDP:

- TCP para login, comandos e mensagens de texto;
- UDP para audio em tempo real na mesma porta numerica `5555`;
- frontend registra o endpoint UDP enviando `KCVOICE <nickname>`;
- servidor encaminha pacotes de audio aos clientes da mesma sala.

## App macOS 1.0

O app nativo fica em `apps/macos/KelpsChatMac` e usa SwiftUI com Network.framework.

Ele oferece:

- tela minimalista de conexao;
- campo de IP/host e nickname;
- chat em tempo real;
- controles para criar, listar, entrar e sair de salas;
- botao para preparar voz, registrando o endpoint UDP no backend.

O bundle e gerado em `build/macos/KelpsChat.app` pelo script `scripts/build_macos_app.sh`.
