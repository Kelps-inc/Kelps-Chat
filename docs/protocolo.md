# Protocolo do MVP

O protocolo atual e propositalmente simples: cada mensagem e uma linha de texto.

## Handshake

Ao conectar, o servidor pergunta pelo nickname.

```text
Servidor: Digite seu nickname:
Cliente: Kelps
```

## Mensagens

Mensagem enviada por um cliente:

```text
Ola, turma!
```

Mensagem retransmitida pelo servidor:

```text
[Lobby] Kelps: Ola, turma!
```

Mensagem privada:

```text
/msg Alice Ola, Alice!
[privado] Kelps -> voce: Ola, Alice!
```

## Salas

Listar salas:

```text
/salas
```

Criar sala e entrar nela:

```text
/criar Estudos
```

Entrar em sala existente:

```text
/entrar Estudos
```

Voltar para o Lobby:

```text
/sair-sala
```

Listar usuarios da sala atual:

```text
/usuarios
```

Ver sala atual:

```text
/onde
```

## Encerramento

```text
/sair
```

O servidor remove o cliente da lista e avisa os demais.

## Limites atuais

- nickname: ate 31 caracteres;
- mensagem: ate 511 caracteres;
- clientes simultaneos: ate 32 no MVP;
- salas simultaneas: ate 16 no MVP.

## Voz UDP para frontends futuros

O servidor abre UDP na mesma porta numerica `5555`. O frontend deve registrar seu endpoint UDP enviando:

```text
KCVOICE <nickname>
```

Depois disso, qualquer pacote UDP enviado por esse endpoint e retransmitido para os clientes com UDP registrado na mesma sala. O cliente terminal atual nao captura audio; essa camada foi criada para o futuro frontend Python/app macOS.

## Cliente macOS 1.0

O app macOS usa o mesmo protocolo TCP textual do cliente terminal. Ao conectar, ele envia o nickname automaticamente quando o socket fica pronto.

Os botoes de salas enviam exatamente os mesmos comandos:

```text
/salas
/criar <sala>
/entrar <sala>
/sair-sala
/usuarios
```

O botao de voz envia `/voz on` por TCP e registra o endpoint UDP com:

```text
KCVOICE <nickname>
```
