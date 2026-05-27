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
Kelps: Ola, turma!
```

## Encerramento

```text
/sair
```

O servidor remove o cliente da lista e avisa os demais.

## Limites atuais

- nickname: ate 31 caracteres;
- mensagem: ate 511 caracteres;
- clientes simultaneos: ate 32 no MVP.
