# Alteracoes na integracao assincrona de CGI

Este documento descreve as alteracoes feitas para executar scripts CGI sem
bloquear o loop principal do servidor. O `README.md` do projeto nao foi
alterado para documentar esta implementacao.

## Objetivo

Antes da integracao, a execucao de CGI podia esperar pelo envio completo do
corpo, pela leitura da saida do script e pelo termino do processo. Enquanto
isso, o loop do servidor nao conseguia atender outros eventos. A implementacao
atual representa cada CGI em execucao como um trabalho persistente e trata seus
pipes pelo mesmo loop `poll()` que monitora os sockets.

## Fluxo de execucao

1. O servidor resolve os caminhos do script e do interpretador, cria os pipes
   e inicia o processo filho usando `fork()` e `execve()`.
2. No processo filho, os pipes sao conectados a `stdin` e `stdout`. O filho
   muda o diretorio de trabalho para a pasta do script e entao executa o
   interpretador. Os caminhos absolutos sao resolvidos antes do `chdir()`,
   preservando o acesso ao script e ao interpretador.
3. No processo pai, as extremidades dos pipes usadas pelo servidor sao
   configuradas como nao bloqueantes e adicionadas ao conjunto de descritores
   do `poll()`.
4. O pipe de entrada do CGI e monitorado para `POLLOUT`; o pipe de saida, para
   `POLLIN`. Quando ha prontidao, o servidor envia ou le uma parte dos dados e
   retorna ao loop, permitindo que outros clientes continuem sendo atendidos.
5. Quando todo o corpo da requisicao foi enviado, o servidor fecha o pipe de
   entrada para sinalizar fim dos dados. A saida e coletada ate EOF, e o
   processo filho e verificado sem uma espera bloqueante.
6. Quando o filho terminou e a saida foi lida, o conteudo e interpretado como
   resposta CGI e enviado ao cliente pelo fluxo normal de resposta HTTP.

O envio e a leitura sao incrementais: cada operacao processa no maximo 64 KiB.
Uma leitura ou escrita negativa em um pipe nao bloqueante nao encerra
imediatamente o trabalho; o descritor continua monitorado pelo `poll()`.
Erros de pipe reportados pelos eventos do `poll()` sao tratados como falha do
CGI. O fluxo nao usa `errno` para decidir se deve repetir uma operacao.

## Estado e ciclo de vida do trabalho

`CGIJob` guarda o estado necessario entre iteracoes do loop:

- PID do processo filho e estado de recolhimento (`waitpid`).
- Descritores dos pipes de entrada e saida.
- Corpo da requisicao e quantidade de bytes ja enviados.
- Saida acumulada do script.
- Prazo limite e indicadores de timeout, falha e excesso de saida.

O servidor associa cada pipe ao cliente que iniciou o trabalho. Ao concluir,
remove os pipes do conjunto do `poll()`, prepara a resposta e encerra o estado
do CGI. Se o cliente desconectar antes da conclusao, os pipes sao fechados e
o processo filho e terminado e recolhido. Isso evita deixar processos ou
descritores ativos sem cliente associado.

## Caminho completo de uma requisicao

O caminho principal no codigo e:

```text
Server::handleRead
  -> CGIHandler::handle
     -> CGIHandler::launch
  -> CGIHandler::takeJob
  -> Server::registerCgiJob
  -> Server::run
     -> Server::handleCgiPipe
        -> CGIHandler::writeInput ou CGIHandler::readOutput
     -> Server::processCgiJobs
        -> CGIHandler::makeResponse
        -> Server::queueResponse
  -> Server::handleWrite
```

`Server::handleRead` so chega ao handler depois de receber e analisar os
cabecalhos e o corpo completo da requisicao. Se o handler retorna
`Handler::NEED_CGI`, o servidor retira o `CGIJob` temporario de
`CGIHandler`, guarda-o indexado pelo descritor do cliente e nao envia uma
resposta ainda. A resposta so e criada quando o CGI termina ou falha. Depois,
`Server::queueResponse` prepara os bytes HTTP e o socket do cliente volta a
ser monitorado para escrita.

O `Server` escolhe `CGIHandler` quando a location correspondente tem
`cgi_extension` ou `cgi_path` configurado. O corpo ja foi validado contra o
limite da requisicao antes de chegar a `CGIHandler::handle`.

O objeto `CGIHandler` usado em `handleRead` e local e de curta duracao. Isso
nao perde o estado do processo: `takeJob` transfere o estado de
`_pendingJob` para o mapa persistente `_cgiJobs` do `Server` e reinicia o
estado temporario.

## Estrutura `CGIJob`

`CGIJob` e o registro compartilhado entre `CGIHandler` e `Server`. Seus campos
representam:

| Campo | Funcao |
| --- | --- |
| `pid` | PID do processo filho; `-1` indica que nao ha processo ativo a acompanhar. |
| `stdinFd` | Extremidade do pipe no processo pai usada para enviar o corpo ao `stdin` do CGI. |
| `stdoutFd` | Extremidade do pipe no processo pai usada para ler o `stdout` do CGI. |
| `requestBody` | Corpo HTTP ja analisado pelo servidor e que sera entregue ao script. |
| `bytesSent` | Deslocamento no corpo; permite continuar uma escrita parcial sem reenviar bytes. |
| `output` | Bytes acumulados lidos do `stdout` do script. |
| `deadlineMs` | Instante limite do trabalho, em milissegundos. |
| `waitStatus` | Estado preenchido por `waitpid()` quando o filho termina. |
| `childReaped` | Indica que o processo filho ja foi recolhido ou que nao deve mais ser aguardado. |
| `timedOut` | Marca que o prazo do trabalho expirou. |
| `failed` | Marca falha de pipe, processo ou recolhimento. |
| `outputTooLarge` | Marca que a saida ultrapassou o limite configurado. |

O construtor inicializa PID e descritores como `-1`, contadores e prazos como
zero, e flags como `false`. Esses valores permitem que a limpeza seja chamada
mesmo durante uma inicializacao parcial.

## Funcoes de `CGIHandler`

### Entrada e preparacao

- **`CGIHandler::handle`** e o ponto de entrada do handler. Ignora `SIGPIPE`
  uma unica vez para que o servidor nao termine se o filho fechar o pipe
  enquanto o pai ainda tenta escrever. Aceita somente GET e POST; para outros
  metodos prepara `405` e `Allow: GET, POST`. Escolhe o `root` da location ou,
  se ausente, o `root` do servidor; resolve o caminho do recurso; confere a
  extensao CGI; verifica a existencia do script em rotas comuns; e exige um
  interpretador configurado. Em caso de validacao, prepara o erro
  correspondente (`400`, `403`, `404` ou `500`). Se `launch` funcionar,
  retorna `NEED_CGI` para indicar que a resposta ainda esta pendente.
- **`isScript`** compara a extensao do caminho com as extensoes CGI
  configuradas, sem diferenciar maiusculas de minusculas. Se a extensao
  configurada nao comecar com ponto, a funcao acrescenta o ponto antes da
  comparacao.
- **`buildEnv`** monta o ambiente que sera passado explicitamente a
  `execve()`. Inclui variaveis CGI como `GATEWAY_INTERFACE`,
  `SERVER_PROTOCOL`, `SERVER_PORT`, `REQUEST_METHOD`, `QUERY_STRING`,
  `REQUEST_URI`, `PATH_INFO`, `SCRIPT_NAME`, `SCRIPT_FILENAME` e
  `CONTENT_LENGTH`. Inclui `CONTENT_TYPE` quando enviado e converte os demais
  cabecalhos HTTP para nomes `HTTP_*` (por exemplo, `user-agent` vira
  `HTTP_USER_AGENT`). Cabecalhos de enquadramento do corpo nao sao duplicados
  como `HTTP_CONTENT_LENGTH` ou `HTTP_TRANSFER_ENCODING`.
- **`launch`** prepara e inicia o processo, detalhado na secao seguinte.
- **`takeJob`** copia o estado pronto para o `CGIJob` fornecido pelo servidor
  e reinicia `_pendingJob`. Assim, o destrutor do handler temporario nao
  encerra o processo que agora pertence ao `Server`.

### Criacao do processo: `launch`

`launch` realiza as seguintes etapas, nesta ordem:

1. **Resolve caminhos.** `absolutePath` usa `realpath()` para obter caminhos
   absolutos existentes para script e interpretador. Se algum caminho nao
   puder ser resolvido, a inicializacao falha.
2. **Cria os pipes.** `inputPipe` transporta dados do pai para o `stdin` do
   filho; `outputPipe` transporta o `stdout` do filho para o pai. Se a criacao
   de um pipe falha, os descritores ja abertos sao fechados.
3. **Prepara o ambiente.** `buildEnv` cria as strings e o vetor terminado em
   `NULL` exigido por `execve()`.
4. **Cria o filho.** Se `fork()` falha, libera o vetor de ambiente e fecha
   todos os pipes.
5. **Configura o processo filho.** `dup2()` liga a entrada do pipe a
   `STDIN_FILENO` e a saida do pipe a `STDOUT_FILENO`. O filho fecha as copias
   dos descritores de pipe que nao precisa, fecha descritores adicionais a
   partir de 3 e prepara `argv` com interpretador e script. Em seguida,
   executa `chdir()` para a pasta do script e chama `execve()`. Falhas antes
   da execucao terminam o filho com `_exit(126)`; falha de `execve()` termina
   com `_exit(127)`.
6. **Configura o pai.** O pai libera o vetor de ponteiros do ambiente e fecha
   as extremidades que pertencem ao filho. `setNonBlocking` define
   `O_NONBLOCK` nos descritores que o pai vai usar. Se essa configuracao
   falhar, o filho e terminado e recolhido e os pipes sao fechados.
7. **Registra o trabalho.** O PID, os descritores do pai, uma copia do corpo
   e o prazo sao guardados no `CGIJob`. Se o corpo estiver vazio, o pai fecha
   imediatamente o pipe de entrada, sinalizando EOF ao filho.

O timeout comeca a contar depois da preparacao bem-sucedida dos descritores.
O valor padrao vem de `CGI_TIMEOUT_MS` (5.000 ms). Um valor positivo em
`WEBSERV_CGI_TIMEOUT_MS` substitui o padrao; valores ausentes, vazios ou nao
positivos nao o substituem.

### Transferencia de dados e finalizacao

- **`writeInput`** envia no maximo 65.536 bytes por chamada, partindo de
  `requestBody + bytesSent`. Uma escrita parcial atualiza `bytesSent`; a
  proxima chamada continua desse deslocamento. Quando todo o corpo foi
  enviado, `closeEnd` fecha o pipe de entrada. Um retorno negativo nao marca
  imediatamente a requisicao como falha; o descritor continua aguardando
  eventos. Um retorno zero inesperado marca falha e fecha a entrada.
- **`readOutput`** le ate 65.536 bytes por chamada. EOF fecha o pipe de saida.
  Um retorno negativo deixa o pipe registrado para uma proxima notificacao.
  Antes de anexar os dados, a funcao confere se o total ultrapassaria
  `CGI_MAX_OUTPUT` (128 MiB). Se ultrapassar, marca `outputTooLarge` e fecha
  a saida; caso contrario, acrescenta os bytes a `output`.
- **`reapChild`** chama `waitpid(pid, ..., WNOHANG)`. `WNOHANG` evita esperar
  pelo processo: se ainda estiver em execucao, a funcao retorna ao loop. Se
  terminou, guarda o estado e marca o PID como recolhido. Um erro de
  recolhimento marca a tarefa como falha.
- **`isComplete`** considera o trabalho concluido apenas quando o pipe de
  saida foi fechado e o processo filho foi recolhido. O pipe de entrada pode
  ter sido fechado antes, assim que o corpo terminou de ser enviado.
- **`makeResponse`** converte o estado final em resposta HTTP. Timeout tem
  precedencia e gera `504`. Falha, saida excessiva, processo ainda nao
  recolhido, termino por sinal, codigo de saida diferente de zero ou saida
  vazia gera `502`. Caso contrario, chama `parseCgiOutput`.
- **`abort`** e usado para cancelamento ou falha. Se ainda ha um processo
  ativo, envia `SIGKILL` e o recolhe; em seguida fecha os descritores dos
  pipes. Nao e usado para esperar pelo trabalho no caminho normal: no fluxo
  normal, `reapChild` e chamado com `WNOHANG`.

### Interpretacao da resposta CGI e auxiliares

- **`parseCgiOutput`** separa os cabecalhos do corpo usando `CRLF CRLF` ou,
  como alternativa, `LF LF`. Cada linha de cabecalho precisa conter `:`.
  Reconhece `Status`, `Content-Type` e `Location`; ignora `Content-Length` e
  `Transfer-Encoding`, pois o servidor serializa sua propria resposta. Outros
  cabecalhos sao copiados para a resposta. Exige `Content-Type`; caso a
  resposta nao tenha separador, tenha cabecalho malformado ou nao tenha esse
  campo, a resposta CGI e considerada invalida.
- **`toLowerCopy`** cria uma copia em minusculas, usada para comparar nomes de
  cabecalho e extensoes sem diferenciar capitalizacao.
- **`trimCopy`** remove espacos e tabulacoes no inicio e no fim de campos da
  resposta CGI.
- **`absolutePath`** resolve um caminho existente com `realpath()`.
- **`directoryName`** extrai a pasta do caminho absoluto do script para o
  `chdir()` do filho.
- **`setNonBlocking`** le as flags atuais com `fcntl(F_GETFL)` e acrescenta
  `O_NONBLOCK` com `fcntl(F_SETFL)`.
- **`closeEnd`** fecha somente descritores validos e sempre os redefine para
  `-1`, tornando a limpeza repetida segura.
- **`freeEnv`** libera o vetor de ponteiros criado para `execve()`; as strings
  apontadas pertencem a `_envStore`.
- **`nowMs`** obtem o horario atual em milissegundos e e compartilhada com o
  servidor para calcular prazos e tempo restante.
- **Construtor e destrutor.** O construtor inicia `_pendingJob` vazio. O
  destrutor chama `abort` nesse estado temporario; depois de `takeJob`, ele nao
  contem mais o trabalho que foi transferido ao servidor.

## Funcoes do `Server` que coordenam o CGI

### Registro e interesse de eventos

- **`registerCgiJob`** guarda o trabalho em `_cgiJobs`, usando o FD do cliente
  como chave. Tambem registra em `_cgiPipeOwners` qual cliente e dono de cada
  pipe. Se o corpo nao estiver vazio, inclui o pipe de entrada em
  `_pollfds` com `POLLOUT`; sempre inclui a saida com `POLLIN`.
- **`isCgiPipeFd`** consulta `_cgiPipeOwners` para distinguir pipes CGI de
  sockets de cliente quando eventos retornam do `poll()`.
- **`enablePollOut`** atualiza os eventos antes de cada `poll()`. Listeners
  ficam em `POLLIN`; pipe de entrada CGI fica em `POLLOUT`; pipe de saida CGI
  fica em `POLLIN`; sockets de cliente ficam monitorados para leitura e
  recebem `POLLOUT` quando ha resposta pronta. Assim, os FDs de pipe CGI nunca
  sao tratados como sockets de cliente.
- **`pollTimeoutMs`** escolhe quanto tempo o loop pode dormir. Sem trabalho
  CGI ou cliente em drenagem, pode esperar sem limite. Com CGI ativo, limita
  a espera a 100 ms e tambem considera o prazo mais proximo entre os trabalhos.
  Assim, um processo que terminou sem gerar evento adicional e um timeout
  continuam sendo percebidos.

### Dispatch dentro de `run`

- **`run`** executa o ciclo principal. Antes de bloquear, remove clientes
  vencidos, processa timeouts e trabalhos CGI concluidos, aplica remocoes
  pendentes e atualiza os eventos de cada descritor. Depois chama `poll()`.
  Para cada evento retornado, direciona listeners a `acceptClient`, pipes CGI
  a `handleCgiPipe` e sockets de clientes a `handleRead` ou `handleWrite`.
  Ao fim da rodada, volta a verificar timeouts e conclusoes e aplica as
  remocoes adiadas.
- **`handleCgiPipe`** procura o cliente dono do pipe e o `CGIJob`
  correspondente. Para o pipe de entrada, trata `POLLOUT` chamando
  `writeInput`; `POLLERR`, `POLLHUP` ou `POLLNVAL` marcam falha. Para a saida,
  trata `POLLIN` e `POLLHUP` chamando `readOutput`; `POLLERR` e `POLLNVAL`
  marcam falha. Se um descritor foi fechado, remove sua associacao e agenda
  sua retirada de `_pollfds`. A funcao tambem tenta recolher o filho sem
  bloquear e aborta os outros recursos do trabalho se houver falha.
- **`processCgiTimeouts`** compara o horario atual com `deadlineMs` de cada
  trabalho incompleto. Ao vencer o prazo, marca `timedOut`, aborta o processo,
  fecha os pipes e agenda a retirada dos descritores. A resposta `504` e
  montada logo depois por `processCgiJobs`.
- **`processCgiJobs`** verifica o estado do filho mesmo quando nenhum pipe
  acabou de sinalizar, trata falhas e aguarda a condicao de conclusao. Quando
  o trabalho esta completo, encontra o cliente, pede ao handler que monte a
  resposta, chama `queueResponse` e limpa o trabalho.

### Remocao, resposta e encerramento

- **`queuePollFdRemoval`** adiciona um descritor a uma lista de remocao, sem
  duplicatas. A remocao e adiada para evitar alterar `_pollfds` enquanto
  `run` ainda percorre os eventos retornados.
- **`applyPollFdRemovals`** processa essa lista depois do dispatch.
- **`removePollFd`** remove efetivamente um descritor de `_pollfds`.
- **`cleanupCgiJob`** fecha os pipes, remove o mapeamento de dono e os FDs do
  poll set; quando solicitado, ou se o filho ainda nao foi recolhido, chama
  `abort`. Por fim, apaga o trabalho do mapa.
- **`queueResponse`** limpa o estado da requisicao, define
  `Connection: close`, serializa a resposta e marca o buffer do cliente como
  pronto. A escrita real fica para o evento `POLLOUT`.
- **`handleWrite`** envia a resposta ao socket em escritas parciais. Quando
  termina, desativa `POLLOUT` e agenda o cliente para remocao, de acordo com
  o comportamento normal de conexao do servidor.
- **`removeClients`** chama `cleanupCgiJob` antes de fechar um socket. Isso
  cobre desconexao durante CGI e remove tambem o estado da requisicao.
- **`shut_down`** percorre os trabalhos CGI restantes e os cancela antes de
  fechar sockets e os descritores ainda no poll set.

## Limites e tratamento de erros

- O timeout padrao do CGI e de 5 segundos.
- Um valor positivo na variavel `WEBSERV_CGI_TIMEOUT_MS` substitui esse prazo.
- A saida do CGI e limitada a 128 MiB.
- Timeout retorna `504 Gateway Timeout`.
- Falha de processo ou pipe, saida excessiva, termino diferente de zero ou
  resposta CGI invalida retorna `502 Bad Gateway`.
- Enquanto houver trabalhos CGI, o tempo de espera do `poll()` e limitado
  para que o servidor verifique periodicamente os prazos e o estado dos filhos.

Exemplo para configurar timeout de 10 segundos:

```sh
WEBSERV_CGI_TIMEOUT_MS=10000 ./webserv configurations/config.config
```

## Arquivos alterados

| Arquivo | Alteracao |
| --- | --- |
| `includes/CGIJob.hpp` | Novo estado persistente usado para acompanhar cada processo CGI e seus pipes. |
| `includes/CGIHandler.hpp` | Adiciona operacoes para transferir dados, recolher o processo, montar a resposta e cancelar um trabalho. |
| `srcs/CGIHandler.cpp` | Inicia o CGI de forma assincrona, configura pipes nao bloqueantes, define o diretorio do script e trata timeout, limite de saida e respostas de erro. |
| `includes/Server.hpp` | Armazena os trabalhos ativos e a associacao entre pipes e clientes; declara os auxiliares do loop de eventos. |
| `srcs/Server.cpp` | Registra e despacha eventos dos pipes no `poll()`, verifica timeouts e processos, envia respostas concluidas e limpa trabalhos interrompidos. |
| `Makefile` | Remove `srcs/trim.cpp` da lista de compilacao, pois esse arquivo foi removido e `trim()` esta definido em `srcs/Request.cpp`. |

## Testes realizados

Foi feita uma compilacao usando as flags C++98 e de avisos configuradas no
Makefile. Foram verificados pedidos CGI GET e POST com o script demonstrativo.
Tambem foram testados acesso a arquivos relativos ao diretorio do script,
atendimento de requisicao estatica enquanto um CGI executava, timeout, codigo
de saida diferente de zero, corpo maior que a capacidade do pipe e saida CGI
maior que a capacidade do pipe. O `git diff --check` tambem passou.

Com o servidor de demonstracao ativo, os pedidos GET e POST podem ser
reproduzidos com:

```sh
curl -i 'http://localhost:8081/cgi-bin/hello.py?source=teste'
curl -i -X POST -H 'Content-Type: text/plain' \
  --data 'corpo de teste' \
  'http://localhost:8081/cgi-bin/hello.py?source=teste'
```
