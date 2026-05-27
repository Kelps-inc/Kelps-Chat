# Protocolo - KelpsChat

## MVP Atual

O protocolo atual e texto puro sobre TCP. Cada mensagem termina com `\n`.

## Handshake

```text
Servidor -> Cliente: Digite seu nickname:
Cliente -> Servidor: Kelps
Servidor -> Cliente: [servidor] Voce entrou no chat. Use /sair para encerrar.
Servidor -> Outros: [servidor] Kelps entrou no chat.
```

## Mensagem normal

```text
Cliente -> Servidor: Ola, turma!
Servidor -> Outros: Kelps: Ola, turma!
```

## Encerramento

```text
Cliente -> Servidor: /sair
Servidor -> Outros: [servidor] Kelps saiu do chat.
```

Comandos equivalentes aceitos:

- `/sair`
- `/quit`
- `/exit`

## Limites

- Nickname: 31 caracteres uteis.
- Mensagem: 511 caracteres uteis.
- Pacote formatado: 767 caracteres uteis.
- Clientes simultaneos: 32 no MVP.

## Protocolo futuro para salas

Comandos planejados:

```text
/salas
/criar Geral
/entrar Geral
/usuarios
/msg texto
```

Respostas possiveis:

```text
[servidor] Sala criada: Geral
[servidor] Voce entrou na sala Geral
[servidor] Salas: Lobby, Geral, Estudos
```

## Protocolo futuro para voz

Manter TCP para controle e adicionar UDP para audio.

```text
TCP: /voz on
TCP: servidor confirma endpoint UDP
UDP: pacotes de audio codificados
```

## Tags

#protocolo #tcp #sockets
