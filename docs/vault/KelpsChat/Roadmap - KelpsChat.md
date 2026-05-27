# Roadmap - KelpsChat

## Fase 1 - MVP Obrigatorio

Status: concluido

- [x] Criar estrutura de projeto.
- [x] Implementar servidor TCP.
- [x] Aceitar multiplos clientes.
- [x] Criar uma thread por cliente.
- [x] Implementar cliente terminal.
- [x] Adicionar nickname.
- [x] Implementar broadcast.
- [x] Implementar `/sair`.
- [x] Adicionar Docker para servidor.

## Fase 2 - Salas de Texto

Status: proxima fase

- [ ] Criar struct `Room`.
- [ ] Criar sala padrao `Lobby`.
- [ ] Adicionar `room_id` ao cliente.
- [ ] Implementar `/salas`.
- [ ] Implementar `/criar <nome>`.
- [ ] Implementar `/entrar <nome>`.
- [ ] Implementar `/usuarios`.
- [ ] Fazer broadcast por sala.

## Fase 3 - Polimento para Apresentacao

- [ ] Melhorar logs do servidor.
- [ ] Criar roteiro de demonstracao.
- [ ] Capturar prints para relatorio.
- [ ] Documentar funcoes principais.
- [ ] Validar cliente no Windows.
- [ ] Validar servidor em Docker em uma maquina separada ou rede local.

## Fase 4 - Frontend

Decidir depois das salas de texto:

- Python: mais simples para prototipo rapido.
- Electron/JavaScript: melhor visual e mais proximo de app moderno.
- C com SDL2/raylib/ImGui: mais alinhado com C, mas pode consumir mais tempo.

## Fase 5 - Voz em Tempo Real

Opcional e arriscada para o prazo.

- [ ] Separar canal UDP.
- [ ] Capturar audio no cliente.
- [ ] Encaminhar audio por sala.
- [ ] Avaliar PortAudio.
- [ ] Avaliar Opus.

## Tags

#roadmap #projeto #faculdade
