# Notas para Agentes - KelpsChat

## Antes de mexer

Leia primeiro:

1. [[Contexto - KelpsChat]]
2. [[STATUS - KelpsChat]]
3. [[Arquitetura - KelpsChat]]
4. [[Protocolo - KelpsChat]]

Depois abra o repositorio:

```text
/Volumes/Davi SSD 1/PROJETOS/KelpsChat
```

## Regras do projeto

- Backend deve continuar em C.
- Priorizar requisitos do PDF da faculdade.
- Preservar o MVP funcionando antes de adicionar features.
- Manter codigo explicavel para apresentacao oral.
- Atualizar esta pasta do vault quando houver decisao relevante.

## Validacao minima apos mudancas

```bash
make clean
make
docker build -t kelpschat-server .
```

Quando mexer em comportamento de rede, testar com pelo menos dois clientes.

## Cuidados

- Nao assumir que o servidor e HTTP.
- Nao acoplar frontend ao servidor antes de estabilizar o protocolo.
- Se tocar na camada `net`, lembrar de POSIX e Winsock.
- Se tocar na camada `thread`, lembrar de pthreads e WinAPI.

## Atualizar o vault quando

- mudar arquitetura;
- adicionar comandos;
- concluir uma fase do roadmap;
- descobrir uma limitacao;
- tomar decisao sobre frontend ou voz.

## Tags

#agentes #contexto-agente #kelpschat
