<div align="center">

<img src="apps/macos/KelpsChatMac/Resources/Assets/KelpsChatIcon.png" width="120" alt="KelpsChat icon"/>

# KelpsChat

**Chat cliente/servidor multiplataforma com salas de voz em tempo real**

[![Versão](https://img.shields.io/badge/versão-1.0-blue)](#)
[![Plataformas](https://img.shields.io/badge/plataformas-macOS%20%7C%20Linux%20%7C%20Windows-lightgrey)](#download)
[![Licença](https://img.shields.io/badge/licença-MIT-green)](#)

</div>

---

## Visão geral

O KelpsChat é um sistema de chat cliente/servidor implementado inteiramente em **C padrão (C11)**, com suporte a múltiplos clientes simultâneos, salas de texto independentes e **voz em tempo real via UDP** — tudo com uma única porta para TCP e UDP (padrão: 5555).

O projeto inclui também um **app nativo para macOS** em Swift/SwiftUI com visual inspirado no Discord e TeamSpeak.

### Funcionalidades

| Recurso | Descrição |
|---|---|
| **Chat em tempo real** | Mensagens de texto entre todos os clientes de uma sala |
| **Salas independentes** | Criação e troca de salas via comandos; até 16 salas simultâneas |
| **Voz em tempo real** | Captura e reprodução de áudio PCM via UDP por sala (app macOS) |
| **Múltiplos clientes** | Até 32 clientes conectados simultaneamente |
| **Multiplataforma** | Servidor e cliente de terminal rodam em macOS, Linux e Windows |
| **TCP Keepalive** | Detecção automática de clientes desconectados (≤ 30 s) |
| **App nativo macOS** | Interface SwiftUI com sidebar de salas, painel de membros e botões de voz/mudo |

---

## Download

> **Não quer compilar?** Baixe os binários prontos da [**Página de Releases**](../../releases/latest).

| Plataforma | Arquivo |
|---|---|
| 🍎 **macOS** — App nativo (Intel + Apple Silicon) | `KelpsChat-macos-app.zip` |
| 🍎 **macOS** — Terminal CLI (Intel + Apple Silicon) | `kelpschat-cli-macos-universal.zip` |
| 🐧 **Linux** — x86\_64 | `kelpschat-cli-linux-x64.zip` |
| 🐧 **Linux** — ARM64 (Raspberry Pi 4/5, servidores ARM) | `kelpschat-cli-linux-arm64.zip` |
| 🪟 **Windows** — x64 | `kelpschat-cli-windows-x64.zip` |

---

## Início rápido

### 1 — Iniciar o servidor

**macOS / Linux** (após descompactar o arquivo CLI):

```sh
chmod +x kelpschat-server
./kelpschat-server
# ou em outra porta:
./kelpschat-server 8080
```

**Windows** (Prompt de Comando ou PowerShell):

```bat
kelpschat-server.exe
```

**Docker** (já incluso no repositório):

```sh
docker compose up --build
```

O servidor ficará disponível na porta `5555` (TCP para texto + UDP para voz).

---

### 2 — Conectar um cliente de terminal

**macOS / Linux:**

```sh
chmod +x kelpschat-client
./kelpschat-client 127.0.0.1
```

**Windows:**

```bat
kelpschat-client.exe 127.0.0.1
```

Ou execute sem argumentos para o cliente perguntar o IP:

```sh
./kelpschat-client
```

---

### 3 — App nativo macOS

1. Descompacte `KelpsChat-macos-app.zip`
2. Arraste `KelpsChat.app` para a pasta **Aplicativos**
3. Abra o app — se aparecer aviso de segurança, vá em **Ajustes → Privacidade e Segurança → Abrir assim mesmo**
4. Informe o IP do servidor, escolha um nickname e clique em **Conectar**
5. Para ativar a voz, clique no ícone de microfone na barra inferior

### 4 — App desktop Python (Windows / Linux)

O projeto também inclui uma interface desktop em Python/PySide6, sem navegador
e sem servidor web, com visual inspirado no app macOS: salas na lateral,
perfil, comandos e suporte a voz UDP.

Rodar em modo desenvolvimento:

```sh
python apps/python/kelpschat_desktop.py
```

Para suporte de voz e geração de executável, instale as dependências:

```sh
python -m pip install -r apps/python/requirements.txt
```

Gerar executável portátil para o sistema atual:

```sh
python scripts/build_python_app.py
# ou, em Linux/macOS com make:
make python-app
```

Saída esperada:

| Sistema | Arquivo gerado |
|---|---|
| Windows | `dist/KelpsChat.exe` |
| Linux | `dist/KelpsChat` |

O executável já inclui a interface e as bibliotecas Python necessárias. O
usuário final não precisa clonar o repositório nem instalar Python; basta abrir
o executável e informar o IP/porta do servidor KelpsChat.

> Observação: PyInstaller gera binários para o sistema em que está rodando. Para
> criar o executável Linux, rode o build em Linux. Para criar o `.exe`, rode em
> Windows.

---

## Comandos disponíveis

Digite diretamente no cliente de terminal ou na caixa de mensagem do app:

| Comando | Descrição |
|---|---|
| `mensagem` | Envia mensagem para todos na sala atual |
| `/ajuda` | Lista todos os comandos |
| `/salas` | Lista as salas com contagem de usuários |
| `/criar <nome>` | Cria uma nova sala e entra nela |
| `/entrar <nome>` | Entra em uma sala existente |
| `/msg <nick> <texto>` | Envia uma mensagem privada (`/pm` e `/privado` também funcionam) |
| `/sair-sala` | Volta para o Lobby |
| `/usuarios` | Lista os usuários da sala atual |
| `/onde` | Mostra em qual sala você está |
| `/voz on` | Ativa registro de voz UDP (necessário para o app macOS) |
| `/sair` | Encerra a conexão |

---

## Compilar do código-fonte

### Pré-requisitos

| Plataforma | Ferramenta |
|---|---|
| macOS / Linux | `gcc` ou `clang`, `make`, `pthread` |
| Windows | MinGW-w64 (`x86_64-w64-mingw32-gcc`) |
| Docker | Docker Engine ou OrbStack |

### macOS / Linux

```sh
git clone https://github.com/Kelps-inc/Kelps-Chat.git
cd Kelps-Chat
make
```

Saída: `build/server` e `build/client`.

### App nativo macOS

Requer **Xcode Command Line Tools** (`xcode-select --install`):

```sh
make macos-app
# ou
./scripts/build_macos_app.sh
```

Bundle gerado em `build/macos/KelpsChat.app`.

### Windows (MinGW)

```bat
gcc -std=c11 -Wall -O2 -Isrc/common ^
  src/server/main.c src/server/server.c ^
  src/common/net.c src/common/thread.c src/common/protocol.c ^
  -lws2_32 -o server.exe

gcc -std=c11 -Wall -O2 -Isrc/common ^
  src/client/main.c ^
  src/common/net.c src/common/thread.c src/common/protocol.c ^
  -lws2_32 -o client.exe
```

---

## Arquitetura

```
KelpsChat
├── src/
│   ├── common/          Código compartilhado (rede, threads, protocolo)
│   │   ├── net.c/h      Abstração TCP/UDP — POSIX e Winsock2
│   │   ├── thread.c/h   Abstração de threads/mutex — pthreads e WinAPI
│   │   └── protocol.c/h Constantes e formatação de mensagens
│   ├── server/          Servidor multi-cliente
│   │   ├── server.c     Lógica principal: accept loop, threads por cliente
│   │   └── main.c       Ponto de entrada
│   └── client/          Cliente de terminal
│       └── main.c       Loop stdin/stdout com thread receptora
├── apps/
│   └── macos/
│       └── KelpsChatMac/    App nativo Swift/SwiftUI
│           ├── ChatClient.swift   ViewModel + lógica de rede (NWConnection)
│           ├── VoiceEngine.swift  Captura/reprodução AVAudioEngine (UDP)
│           └── ContentView.swift  Interface SwiftUI
├── docker-compose.yml
├── Dockerfile
└── Makefile
```

### Fluxo de conexão

```
Cliente TCP ──────────────────────────────────► Servidor
  1. Conecta na porta 5555 (TCP)
  2. Envia nickname
  3. Entra no Lobby
  4. Envia mensagens / comandos
  5. Ctrl+C ou /sair → FIN enviado → servidor anuncia saída

Cliente UDP (voz) ────────────────────────────► Servidor UDP (porta 5555)
  1. Envia "KCVOICE <nick>" para registrar endpoint
  2. Envia pacotes PCM 16-bit, 16 kHz, mono, 320 amostras (20 ms)
  3. Servidor retransmite para todos na mesma sala com voz ativa
```

### Protocolo de texto

```
Mensagem de chat   : [sala] nick: texto\n
Aviso do servidor  : [servidor] texto\n
Comando do cliente : /comando [argumento]\n
```

---

## Rodar com Docker

```sh
docker compose up --build
```

O servidor já inclui suporte a TCP e UDP na mesma porta. Ao usar Docker no macOS (OrbStack / Docker Desktop), o servidor fica acessível em `127.0.0.1:5555`.

---

## Estrutura do protocolo UDP de voz

| Campo | Valor |
|---|---|
| Codec | PCM 16-bit com sinal, little-endian |
| Sample rate | 16.000 Hz |
| Canais | 1 (mono) |
| Tamanho do pacote | 320 amostras = 640 bytes = 20 ms |
| VAD | RMS > 0,004 (silêncio descartado) |
| Registro | Datagrama `KCVOICE <nick>` na porta UDP 5555 |

---

## Disciplina

Projeto desenvolvido para a disciplina **ARA0363 – Programação de Software Básico em C**  
Estácio do Amazonas — Prof. Fabio Brasil
