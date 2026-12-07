# Primeira versão — mensageiro local por CLI

## Escopo

A primeira versão entrega um mensageiro local de duas pessoas, sem rede (nem local), sem salas e apenas com cliente de linha de comando. O daemon coordena a conversa e mantém o estado compartilhado; a CLI é a única forma de interagir. “Ponto a ponto” aqui significa conversa direta entre dois usuários, mas as mensagens passam pelo daemon para que os dois clientes enxerguem o mesmo estado.

## Objetivo

Permitir que duas pessoas, cada uma com sua própria sessão na mesma máquina, conversem enquanto o daemon está em execução. Basta um apelido por pessoa e um comando para iniciar a conversa.

## Funcionalidades da CLI

- **Identificação por apelido:** cada usuário escolhe um nome ao conectar; o daemon recusa apelidos já em uso.
- **Lista de usuários conectados:** para saber com quem é possível iniciar uma conversa.
- **Conversa direta:** o usuário seleciona outro pelo apelido e passa a trocar mensagens privadas com ele.
- **Mensagens em tempo real:** o destinatário recebe as mensagens sem precisar consultar a conversa repetidamente.
- **Avisos de presença:** informar quando alguém entra ou desconecta, pelo menos para quem está conversando com essa pessoa.
- **Saída explícita:** encerrar a sessão com um comando simples, tratando também desconexões inesperadas.

## Fluxo de uso esperado

Iniciar o daemon; abrir a CLI em dois terminais; conectar cada usuário com um apelido; consultar quem está disponível; iniciar uma conversa e trocar mensagens. Nada além disso: sem salas, sem histórico persistente, sem contas, sem criptografia própria, sem envio de arquivos, sem suporte a outras máquinas.

## Decisões de comportamento a fixar desde já

- Se uma mensagem enviada a alguém desconectado deve ser recusada (proposta: recusar com erro claro, já que não há entrega offline nesta versão).
- Se o apelido pode ser reaproveitado após uma desconexão (proposta: sim, assim que a sessão anterior terminar).
- Como a CLI separa comandos de mensagens comuns (proposta: barra inicial reservada a comandos, como `/usuarios`, `/conversar bob` e `/sair`; tudo o que não começar com `/` é tratado como mensagem da conversa atual).

---

# Ideias para o protocolo e o daemon

Este texto complementa o anterior: descreve **o que o protocolo precisa carregar** para a primeira versão funcionar e **como o daemon pode ser organizado** internamente. Não é uma especificação fechada — a ideia é reunir as decisões que o `PROTOCOLO.md` e o `daemon/main.c` vão precisar tomar.

## 1. Modelo de conexão

- Um cliente por conexão no socket Unix: cada CLI que abre o socket ganha uma sessão própria, com seu próprio descritor.
- O daemon atende **vários clientes ao mesmo tempo**, mas o estado é compartilhado (quem está conectado, quem está falando com quem).
- Cada sessão tem um estado: `aguardando_apelido` → `ocioso` → `em_conversa`. Comandos fora de hora (por exemplo, mandar mensagem antes de se identificar) respondem erro.

## 2. Comandos do cliente para o daemon

| Comando | Argumentos | Efeito |
|---|---|---|
| `IDENTIFICAR` | `<apelido>` | Associa a sessão ao apelido; recusa se já estiver em uso |
| `USUARIOS` | — | Lista os apelidos conectados, exceto o próprio |
| `CONVERSAR` | `<apelido>` | Abre (ou retoma) uma conversa direta com outro usuário |
| `MSG` | `<texto>` | Envia texto para o interlocutor atual |
| `ENCERRAR` | — | Encerra a conversa atual e volta a ocioso |
| `SAIR` | — | Desconecta a sessão |
| `PING` | — | Verificação de vida (já previsto no modelo) |

Observações:

- `IDENTIFICAR` deve ser o primeiro comando aceito; qualquer outro antes disso retorna erro.
- `MSG` só é válido em estado `em_conversa`; fora dele, erro de argumentos.
- `CONVERSAR` com apelido inexistente ou desconectado retorna erro específico, não erro genérico.

## 3. Notificações assíncronas do daemon

O daemon precisa falar com o cliente **sem ter sido perguntado**. O protocolo já admite avisos (“respostas que o daemon envia sem ter sido perguntado”), então vale padronizá-los desde o início:

| Aviso | Argumentos | Quando |
|---|---|---|
| `ENTROU` | `<apelido>` | Um usuário acabou de se identificar |
| `SAIU` | `<apelido>` | Um usuário se desconectou (comando ou queda) |
| `RECEBIDA` | `<apelido> <texto>` | Chegou mensagem de alguém para esta sessão |
| `INTERLOCUTOR_SAIU` | `<apelido>` | A pessoa com quem se está conversando saiu |

A CLI precisa saber distinguir **resposta a comando** de **aviso assíncrono**. Uma convenção possível: respostas começam com `OK` ou `ERRO`; avisos começam com o nome do aviso em maiúsculas. Assim a CLI decide se aquilo é retorno do comando que ela acabou de mandar ou um evento que precisa ser exibido no terminal.

## 4. Códigos de erro a considerar

Além dos já previstos (`1` comando desconhecido, `2` argumentos inválidos, `9` erro interno), a primeira versão provavelmente precisa de:

| Código | Significado |
|---|---|
| `3` | apelido já em uso |
| `4` | sessão ainda não identificada |
| `5` | usuário não encontrado / desconectado |
| `6` | não há conversa ativa (para `MSG` fora de contexto) |
| `7` | já existe conversa ativa (para `CONVERSAR` durante outra) |

Esses códigos deixam a CLI capaz de reagir de forma diferente a cada falha, em vez de mostrar sempre a mesma mensagem genérica.

## 5. Estrutura sugerida do daemon

- **Thread principal:** cria o socket Unix, faz `bind`/`listen` e fica em `accept`. Para cada conexão aceita, cria uma thread de atendimento.
- **Uma thread por cliente:** lê linhas do descritor, interpreta o comando, chama a lógica de estado e escreve a resposta (ou o aviso) de volta.
- **Estado compartilhado:** uma estrutura única, protegida por um `pthread_mutex_t`, contendo:
  - lista de sessões ativas (apelido, descritor, estado, interlocutor atual);
  - a “conversa” atual como par de apelidos, se houver.
- **Envio de mensagens e avisos:** quem envia precisa escrever no descritor de outra sessão (ou da própria). Como cada thread só lê o seu descritor, o envio precisa de um `pthread_mutex_t` por sessão (ou um mutex global de escrita) para evitar que duas threads escrevam no mesmo descritor ao mesmo tempo.
- **Desconexão:** ao detectar `SAIR` ou `read` retornando 0/erro, a thread remove a sessão da lista, libera o apelido, avisa o interlocutor (se houver) e encerra.
- **Encerramento gracioso:** `SIGTERM`/`SIGINT` devem parar o `accept` (por exemplo, fechando o socket de escuta ou via `signalfd`/`self-pipe`), avisar as sessões e desmontar o estado com os mutexes travados. O socket em `$XDG_RUNTIME_DIR` deve ser removido no `atexit` ou no fim do `main`.

## 6. Decisões em aberto para a próxima iteração

- **Bloqueio do apelido:** o apelido é liberado imediatamente ao sair, ou fica reservado por alguns segundos? (A proposta inicial é liberar imediatamente, já que não há contas.)
- **Mensagem para interlocutor desconectado:** recusar com erro `5` no momento do `MSG` (proposta) ou aceitar e descartar? Recusar é mais honesto nesta versão.
- **Concorrência na conversa:** o que acontece se `A` estiver conversando com `B` e `C` mandar `CONVERSAR A`? Bloquear com erro `7` (proposta) ou permitir múltiplas conversas desde já? A primeira versão deixa mais simples bloquear.
- **Formato do aviso de entrada/saída:** informar a todos, ou só a quem está em conversa com o usuário? A proposta é avisar só quem precisa, para não poluir a CLI de quem está ocioso — mas essa decisão pode ser revista.
- **Limite de linha:** `MAX_LINHA` já é 512 bytes; vale confirmar se mensagens maiores são truncadas ou recusadas com erro de argumentos (proposta: recusar, para o cliente saber que perdeu conteúdo).

Com essas ideias, o `PROTOCOLO.md` consegue sair do esqueleto e virar uma especificação mínima da primeira versão, e o `daemon/main.c` já tem um desenho de threads e de estado para começar a implementar.
