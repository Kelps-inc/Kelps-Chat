# STATUS - KelpsChat

> Estado operacional curto. Atualizar depois de trabalho relevante ou revisao.

## Resumo

- **Estado:** ativo
- **Ultima atualizacao:** 2026-05-26
- **Foco atual:** MVP de chat TCP em C funcionando por terminal
- **Proximo passo:** implementar salas de texto com comandos `/salas`, `/criar`, `/entrar` e `/usuarios`
- **Bloqueios:** nenhum

## O que mudou recentemente

- Estrutura inicial do projeto criada.
- Servidor TCP multi-cliente implementado em C.
- Cliente terminal implementado em C.
- Camada multiplataforma para sockets e threads criada.
- Dockerfile e Docker Compose adicionados.
- Documentacao tecnica inicial criada em `docs/`.
- Build local e build Docker validados.

## Proximas acoes

- [ ] Adicionar modelo `Room` no servidor.
- [ ] Associar cada cliente a uma sala.
- [ ] Implementar comandos de sala.
- [ ] Melhorar logs do servidor.
- [ ] Adicionar roteiro de apresentacao.
- [ ] Preparar relatorio tecnico.
- [ ] Avaliar frontend Python ou Electron depois do MVP com salas.
- [ ] Prototipar voz via UDP somente depois de texto/salas estarem estaveis.

## Riscos / atencao

- Voz em tempo real pode consumir muito tempo; tratar como extra.
- Frontend cedo demais pode atrasar os requisitos obrigatorios.
- Windows precisa de validacao real com MinGW/Winsock.

## Comandos uteis de verificacao

```bash
make clean
make
./build/server 5555
./build/client 127.0.0.1 5555
docker build -t kelpschat-server .
docker compose up --build
```

## Links

- [[Contexto - KelpsChat]]
- [[Roadmap - KelpsChat]]
- [[Arquitetura - KelpsChat]]

## Tags

#status #projeto #contexto-agente
