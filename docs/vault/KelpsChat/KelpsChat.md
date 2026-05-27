# KelpsChat

## Visao Geral

KelpsChat e um projeto academico em C para demonstrar arquitetura cliente/servidor, sockets TCP, multiplos clientes e uso de threads. O MVP atual implementa um chat em terminal com servidor TCP e clientes multiplataforma.

O objetivo final e evoluir o MVP para um prototipo inspirado em TeamSpeak/Discord: salas de texto, salas de voz em tempo real e um frontend desktop.

## Repositorio

```text
/Volumes/Davi SSD 1/PROJETOS/KelpsChat
```

## Mapa Rapido

- [[Contexto - KelpsChat]]: entrada curta para humanos e agentes
- [[STATUS - KelpsChat]]: estado atual e proximas acoes
- [[Arquitetura - KelpsChat]]: desenho tecnico e decisoes
- [[Protocolo - KelpsChat]]: protocolo textual do MVP
- [[Roadmap - KelpsChat]]: evolucao ate apresentacao
- [[Notas para Agentes - KelpsChat]]: orientacoes para futuros agentes

## Identidade do Projeto

Backend obrigatoriamente em C puro, com foco em explicar bem sockets, threads/processos e comunicacao em rede. O projeto deve crescer sem perder clareza didatica.

## Stack

- Linguagem principal: C
- Rede: sockets TCP
- Concorrencia: pthreads em POSIX e WinAPI em Windows por camada de compatibilidade
- Cliente atual: terminal
- Servidor: terminal ou Docker
- Build local: Makefile
- Container: Docker e Docker Compose

## Estado Atual

MVP funcional:

- servidor TCP aceita multiplos clientes;
- cliente terminal conecta por IP/porta;
- cada cliente informa nickname;
- servidor retransmite mensagens para os demais clientes;
- comando `/sair` encerra a conexao;
- build local validado no macOS;
- build Docker validado.

## Pontos de Atencao

- Manter o backend em C como nucleo do projeto.
- Evitar adicionar frontend antes de solidificar salas de texto.
- Voz em tempo real deve ser tratada como fase posterior, preferencialmente com UDP.
- O professor pode perguntar detalhes individuais; priorizar codigo simples de explicar.

## Tags

#projeto #c #sockets #cliente-servidor #faculdade
