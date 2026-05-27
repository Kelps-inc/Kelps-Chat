# Arquitetura - KelpsChat

## Visao Geral

KelpsChat segue uma arquitetura cliente/servidor. O servidor e o ponto central: aceita conexoes, registra clientes, recebe mensagens e retransmite aos demais.

```text
Cliente A ---- TCP ----+
                       |
Cliente B ---- TCP ----+---- Servidor C
                       |
Cliente C ---- TCP ----+
```

## Componentes

- `src/server`: servidor TCP e controle de clientes.
- `src/client`: cliente terminal.
- `src/common`: codigo compartilhado de rede, threads e protocolo.
- `docs`: documentacao tecnica dentro do repositorio.
- Docker: empacota o servidor para demonstracao.

## Concorrencia

O servidor usa uma thread por cliente conectado. Cada thread bloqueia em `recv` esperando mensagens daquele cliente. Quando chega uma mensagem, o servidor envia para os demais clientes.

O cliente usa uma thread receptora para imprimir mensagens vindas do servidor enquanto a thread principal le o terminal e envia mensagens.

## Modelo atual

```text
Client
- active
- socket
- nick
- thread
```

O servidor possui um array fixo de ate 32 clientes no MVP. O acesso ao array e protegido por mutex.

## Rede

- TCP para conexao confiavel.
- Uma mensagem por linha.
- `net_send_all` garante envio completo.
- `net_recv_line` le ate quebra de linha.

## Compatibilidade

`src/common/net.*` abstrai:

- Winsock no Windows;
- POSIX sockets em macOS/Linux.

`src/common/thread.*` abstrai:

- WinAPI threads/mutex no Windows;
- pthreads/mutex em macOS/Linux.

## Evolucao para salas

Adicionar:

```text
Room
- id
- name
- clients[]
```

Depois, cada `Client` ganha:

```text
room_id
```

O broadcast passa a enviar somente para clientes da mesma sala.

## Evolucao para voz

Arquitetura recomendada:

- TCP: login, nicknames, comandos e texto.
- UDP: audio em tempo real.
- Opus: compressao de audio.
- PortAudio: captura e reproducao no cliente.

## Tags

#arquitetura #c #sockets #threads
