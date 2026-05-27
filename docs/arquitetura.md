# Arquitetura do MVP

O KelpsChat usa uma arquitetura cliente/servidor com comunicacao via sockets TCP.

## Componentes

- Servidor: recebe conexoes, registra nicknames e retransmite mensagens.
- Cliente: conecta no servidor, envia nickname e troca mensagens pelo terminal.
- Common: camada compartilhada com rede, threads e protocolo.

## Concorrencia

O servidor cria uma thread para cada cliente aceito. Cada thread fica responsavel por ler mensagens daquele cliente. Quando uma mensagem chega, o servidor percorre a lista de clientes conectados e envia a mensagem para todos os demais.

O cliente tambem usa duas threads:

- thread principal: le entrada do terminal e envia para o servidor;
- thread receptora: escuta mensagens vindas do servidor e imprime no terminal.

## Protocolo

O MVP usa mensagens de texto terminadas por quebra de linha. Essa escolha facilita debug, apresentacao em sala e evolucao futura para comandos como `/criar`, `/entrar` e `/usuarios`.

Fluxo inicial:

```text
Cliente -> Servidor: nickname
Servidor -> Todos: aviso de entrada
Cliente -> Servidor: mensagem
Servidor -> Outros: nickname: mensagem
Cliente -> Servidor: /sair
Servidor -> Todos: aviso de saida
```

## Evolucao planejada

Para salas de texto, cada cliente recebera um `room_id`. O broadcast deixara de enviar para todos e passara a enviar apenas para clientes da mesma sala.

Para voz, a arquitetura devera adicionar UDP:

- TCP para login, comandos e mensagens de texto;
- UDP para audio em tempo real;
- servidor encaminha pacotes de audio aos clientes da mesma sala.
