# Webserv por dentro

Este guia acompanha um pedido desde o arranque até ao fecho do socket. Para seguir o código no editor, começa em [main.cpp](srcs/main.cpp), passa para [Server.cpp](srcs/Server.cpp) e abre [Request.cpp](srcs/Request.cpp) quando chegares a `handleRead`. Os ficheiros em `includes/` declaram os tipos e as operações. Os ficheiros em `srcs/` implementam essas operações.

## 1. Compilar e experimentar

A partir da raiz do projeto, em Linux de 64 bits ou WSL com `/proc` montado, executa estes comandos.

```sh
make
mkdir -p www/uploads
./webserv configurations/config.config
```

O [Makefile](Makefile) compila em C++98 com `-Wall -Wextra -Werror -g`. Cada unidade de compilação gera um objeto em `objs/` e um ficheiro de dependências. Se alterares um header, o `make` usa essas dependências para recompilar os objetos afetados. `make clean` apaga os objetos, `make fclean` remove também o executável e `make re` reconstrói o projeto. `make v` arranca com Valgrind. O alvo `r` chama o programa sem o argumento obrigatório, por isso usa o comando acima para iniciar o servidor.

Noutro terminal, podes observar três percursos diferentes.

```sh
curl -i http://localhost:8081/
curl -i http://localhost:8081/old
curl -i 'http://localhost:8081/cgi-bin/hello.py?nome=Ana'
```

O primeiro procura um índice. O segundo devolve uma resposta com `Location`. O terceiro executa o script Python. Usa HTTP, porque o servidor não implementa TLS. A configuração principal escuta em todas as interfaces IPv4 e espera `localhost` no campo `Host`. Os caminhos relativos dependem do diretório de onde arrancaste o processo.

## 2. Mapa do programa

```text
main
 ├─ Config::parse
 │   ├─ ConfigFile::read → Tokenize::tokenize → ConfigParser::parseServers
 │   └─ ServerConfig → Locations
 ├─ Server::init → Listener por porta
 └─ Server::run → poll
     ├─ socket de escuta → acceptClient → Client + Request
     ├─ socket legível → handleRead → parseHeaders → findLocation → parseBody
     │   └─ handler → Response ou CGIJob
     ├─ pipe CGI → handleCgiPipe → processCgiJobs → Response
     └─ socket gravável → handleWrite → removeClients
```

[main.cpp](srcs/main.cpp) exige exatamente um argumento, lê a configuração e instala o tratamento de `SIGINT`. O sinal altera `g_running`, uma variável `volatile sig_atomic_t`. O ciclo principal observa essa variável e sai. O destrutor de `Server` chama `shut_down`. Erros de arranque representados por `std::runtime_error` chegam ao `catch` do `main`.

[libs.hpp](includes/libs.hpp) reúne as declarações POSIX e os tipos comuns. `Token` associa texto e linha. `DirectiveType` identifica as diretivas reconhecidas. [utils.hpp](includes/utils.hpp) define a função template `to_string` com um fluxo de texto, compatível com C++98.

## 3. Do ficheiro de configuração às rotas

[Config.cpp](srcs/Config.cpp) coordena três passos.

1. [ConfigFile.cpp](srcs/ConfigFile.cpp) abre o ficheiro com `std::ifstream` e lê blocos de 4096 bytes. O objeto fecha o ficheiro quando sai de âmbito, incluindo em caso de exceção.
2. [Tokenize.cpp](srcs/Tokenize.cpp) percorre o texto, ignora espaços e comentários iniciados por `#`, conta linhas e separa palavras, chavetas e pontos e vírgulas. A linha acompanha cada token para localizar erros.
3. [ConfigParser.cpp](srcs/ConfigParser.cpp) usa um índice partilhado por referência. `parseServers` percorre os blocos, `parseServerInfo` constrói um servidor e `handleLocation` constrói uma rota. As funções `handle...Directive` leem argumentos e atualizam o objeto em construção. Cada novo bloco começa com os valores por omissão.

Por exemplo, `listen 8081;` produz três tokens. O parser reconhece `DIRECTIVE_LISTEN`, valida o número entre 1 e 65535 e chama `ServerConfig::setPort`. A porta por omissão é 8080. O parser exige uma raiz no servidor ou na rota `/`.

| Diretiva | Efeito no programa |
|---|---|
| `listen` | Define a porta do socket de escuta. |
| `server_name` | Indica nomes que podem selecionar este servidor virtual. |
| `root` | Define o diretório base. O caminho HTTP completo é acrescentado à raiz. |
| `index` | Define a ordem de procura dos ficheiros de índice. |
| `client_max_body_size` | Define o limite em bytes. `K`, `M` e `G` usam potências de 1000. O parser verifica overflow. |
| `error_page` | Guarda uma associação entre código e caminho. O fluxo normal de erro gera HTML em memória e não carrega automaticamente esses ficheiros. |
| `location` | Define uma regra por prefixo ou extensão. |
| `allow_methods` | Restringe a rota a métodos configurados. O parser de configuração aceita GET, POST e DELETE. |
| `autoindex` | Permite listar o diretório quando não há índice disponível. |
| `upload_store` | Indica o diretório físico para guardar ficheiros. Tem de existir e permitir escrita. |
| `return` | Associa um código a um texto ou destino. |
| `cgi_extension` e `cgi_path` | Definem a extensão de script e o programa que o executa. |

[ServerConfig.cpp](srcs/ServerConfig.cpp) guarda as opções e procura a regra aplicável. [Locations.cpp](srcs/Locations.cpp) guarda os valores de cada rota. Os getters de strings, mapas e vetores devolvem referências constantes. `findLocation` devolve uma cópia porque pode completar uma regra de extensão com dados de outra rota.

### Como se escolhe a rota

- `Request::selectServer` compara o nome do `Host` sem porta e sem distinguir maiúsculas de minúsculas com os nomes da porta onde a ligação foi aceite. Um nome desconhecido resulta em `400`.
- `findLocation` procura o prefixo mais longo respeitando os limites dos segmentos. Assim, `/upload` e `/uploads` são distintos. Sem regra aplicável, devolve `404`.
- Para POST, a extensão correspondente mais longa tem prioridade. Pode herdar a raiz e o limite do prefixo. Para GET, vale o prefixo.
- `bodyLimit` usa o limite da rota quando é diferente de zero. Caso contrário usa o do servidor. Sem nenhum limite configurado, o valor interno é zero e um corpo não vazio é recusado.
- `allows` aceita uma lista vazia ou um método presente na lista. `listsMethod` verifica presença explícita, importante para DELETE. `allowHeader` junta os métodos da resposta `405`.

Na [configuração principal](configurations/config.config), a porta 8081 tem limite de 9 000 000 bytes, redirecionamento e CGI. A porta 8080 tem limite de 5 000 000 bytes. Ambas usam `www/uploads`. A [configuração do tester](configurations/tester.config) ocupa a porta 8081 e tem uma rota `/post_body` com limite de 100 bytes. Usa uma configuração de cada vez. A rota `.bla` depende do executável externo `./cgi_tester`. A regra `/directory` usa a raiz `.` e espera um diretório real acessível nesse caminho.

## 4. Ligações e ciclo de eventos

[Listener.hpp](includes/Listener.hpp) e [Listener.cpp](srcs/Listener.cpp) representam uma porta, o respetivo descritor e a lista de configurações dessa porta. `Server::init` reutiliza o listener se a porta já existir. Para uma porta nova cria um socket TCP IPv4, ativa `O_NONBLOCK`, associa o endereço com `bind` e começa a escutar com `listen`.

Um descritor, ou FD, é um inteiro que identifica um recurso aberto no processo. O servidor usa o FD do cliente como chave para relacionar o estado de várias operações.

| Estrutura em [Server.hpp](includes/Server.hpp) | Conteúdo e duração |
|---|---|
| `_listeners` | Sockets de escuta e configurações. Permanecem estáveis depois de `init`. |
| `_clients` | Mapa de FD para [Client](includes/Client.hpp). Dura até ao fecho da ligação. |
| `_requests` | Estado de parsing. É libertado quando a resposta fica pronta ou o CGI assume o pedido. |
| `_pollfds` | Descritores e eventos a vigiar. Não é responsável por fechar os recursos. |
| `_cgiJobs` | Trabalho CGI em curso por cliente. |
| `_cgiPipeOwners` | Caminho inverso do FD de um pipe para o cliente. |
| `_removeClients` e `_removePollFds` | Remoções adiadas até acabar a passagem pelos eventos. |

[Client.cpp](srcs/Client.cpp) mantém `input`, `output`, `offset`, `deadline` e `draining`. `beginResponse` liberta a entrada, recebe os bytes serializados, repõe o offset e renova o prazo. `Request` tem uma função independente e consulta as configurações do listener por ponteiro. Se implementares recarregamento de configuração, preserva a validade desses ponteiros.

### Uma volta de Server::run

1. Verifica prazos. Um pedido incompleto expirado recebe `408`. Uma escrita expirada leva ao fecho. Um CGI ativo usa o prazo próprio.
2. Aplica remoções e processa CGI. `pollTimeoutMs` limita a espera a um segundo ou, com CGI ativo, a 100 ms ou ao prazo mais próximo.
3. `poll` preenche `revents`. `watch` regista o interesse inicial e `setEvents` altera-o quando muda o estado da ligação.
4. Num listener legível, `acceptClient` cria o socket não bloqueante, o cliente e o parser. Num pipe, `handleCgiPipe` avança o trabalho. Num cliente, `POLLIN` permite ler e `POLLOUT` permite escrever.
5. O ciclo volta a tratar conclusões e remoções. O tamanho da passagem é fixado antes de percorrer os eventos, por isso um novo descritor só participa na volta seguinte.

Os cabeçalhos têm um prazo total de 30 segundos a partir da aceitação. Depois, o progresso no corpo ou na escrita renova o prazo de inatividade de 30 segundos. `SIGINT` interrompe o ciclo mesmo que chegue imediatamente antes da espera.

## 5. Como o pedido HTTP é lido

`Server::handleRead` faz uma leitura de até 65 536 bytes e acrescenta os bytes recebidos a `Client::input`. TCP pode entregar parte de uma linha, vários campos ou até o corpo inteiro numa leitura. [Request.hpp](includes/Request.hpp) mantém o estado necessário entre chamadas.

### Cabeçalhos

`parseHeaders` procura `\r\n\r\n`. Quando o separador está incompleto, guarda a posição de pesquisa com uma sobreposição de três bytes. Se a leitura seguinte começar a meio do separador, a pesquisa ainda o encontra. Depois de o detetar, `_bodyStart` indica o primeiro byte do corpo e as chamadas seguintes saltam esta fase.

`parseField` separa o nome do valor, normaliza o nome para minúsculas e verifica os caracteres. Serve tanto para os cabeçalhos iniciais como para os campos finais de um corpo chunked. O mapa permite procurar diretamente um nome em `getHeader`. `Host` é obrigatório. Duplicados de `Host`, `Content-Length` ou `Transfer-Encoding` e a combinação dos dois últimos são recusados.

`parseRequestLine` exige HTTP/1.1 e reconhece GET, HEAD, POST ou DELETE. Divide o destino no primeiro `?`. Por exemplo, em `GET /cgi-bin/hello.py?nome=Ana HTTP/1.1`, o caminho é `/cgi-bin/hello.py` e a query é `nome=Ana`. A escolha da rota usa só o caminho. A validação rejeita barras repetidas, barras invertidas e segmentos `.` ou `..`. HEAD é reconhecido pelo parser, mas pode receber `405` por causa da política da rota.

### Corpo

`parseBody` devolve `false` enquanto faltam dados. Com `Content-Length`, valida o comprimento contra o limite e copia exatamente esse número de bytes. Sem indicação de corpo, o comprimento é zero. Com `Transfer-Encoding: chunked`, delega em `readChunks`.

| Estado | Ação e transição |
|---|---|
| `CHUNK_SIZE` | Procura o fim da linha, separa extensões, lê o tamanho hexadecimal e verifica o limite acumulado. Um tamanho zero inicia os trailers. |
| `CHUNK_DATA` | Espera pelo bloco completo e pelo CRLF seguinte. Só depois acrescenta os dados a `body` e volta a ler um tamanho. |
| `CHUNK_TRAILERS` | Valida os campos finais. Não permite alterar Host nem a delimitação do corpo. Uma linha vazia termina a mensagem. |
| `CHUNK_DONE` | O corpo está pronto para o handler. |

Por exemplo, `3\r\nabc\r\n2\r\nde\r\n0\r\n\r\n` produz `abcde`. Se o primeiro bloco chegar dividido depois de `ab`, o parser permanece em `CHUNK_DATA`. A posição só avança depois da validação do bloco inteiro. Isto evita copiar o mesmo conteúdo duas vezes.

| Limite | Resultado quando é ultrapassado |
|---|---|
| 8192 bytes na linha do pedido, antes do CRLF | `414` |
| 16 384 bytes até ao fim dos cabeçalhos, incluindo o separador | `431` |
| 100 campos iniciais | `431` |
| Tamanho do corpo definido por `bodyLimit` | `413` |
| 8192 bytes por linha de metadados chunked ou 1 MiB de metadados acumulados | `413` na linha de tamanho ou `431` nos trailers |

## 6. Escolha do handler

A seleção está em `Server::handleRead`. Depois de receber o corpo, o servidor verifica a política de métodos. Em caso de recusa, gera `405` com `Allow`. A primeira condição aplicável na tabela decide o handler.

| Ordem | Condição | Implementação |
|---|---|---|
| 1 | Existe `return` | [RedirectHandler.cpp](srcs/RedirectHandler.cpp) |
| 2 | Existe extensão ou caminho CGI | [CGIHandler.cpp](srcs/CGIHandler.cpp) |
| 3 | POST com `upload_store` | [UploadHandler.cpp](srcs/UploadHandler.cpp) |
| 4 | DELETE | [DeleteHandler.cpp](srcs/DeleteHandler.cpp) |
| 5 | Restantes pedidos | [StaticHandler.cpp](srcs/StaticHandler.cpp) |

[Handler.hpp](includes/Handler.hpp) define a interface virtual `handle`. Cada implementação recebe o pedido, a resposta a preencher, o servidor virtual e a rota. `DONE` indica que a resposta está preparada, incluindo respostas de erro HTTP. `NEED_CGI` transfere a execução para o ciclo de eventos. `ERROR` indica uma falha interna. Se o handler ainda não escolheu um código de erro, o servidor usa `500`.

[Handler.cpp](srcs/Handler.cpp) centraliza `buildError`, `resolvePath`, `isFile` e `isDirectory`. A resolução junta os segmentos à raiz e usa `open` com `O_PATH | O_NOFOLLOW` e `stat` em `/proc/self/fd` para recusar links simbólicos abaixo dela. Assume que a raiz configurada é de confiança e que outro processo não troca os diretórios entre a verificação e a operação.

### Ficheiros e diretórios

`StaticHandler` procura o ficheiro, trata diretórios sem barra final com `301` e tenta os índices da rota ou do servidor. Sem índice, usa a listagem se `autoindex` estiver ativo. Para ficheiros, `guessContentType` escolhe o tipo MIME. Em HEAD, `fileResponse` conserva o tamanho original e omite o conteúdo.

A cache guarda até 32 ficheiros de no máximo 256 KiB cada. Compara os metadados antes de reutilizar conteúdo. Ao atingir o limite remove a primeira chave do mapa. Ficheiros maiores continuam a ser lidos integralmente para memória.

[DirectoryListingHandler.cpp](srcs/DirectoryListingHandler.cpp) abre o diretório, ignora `.` e `..`, ordena os nomes com `std::sort` e produz HTML. `htmlEscape` protege o texto inserido na página e `urlEncode` prepara os componentes dos links. A listagem mostra apenas links para os ficheiros.

### Upload e eliminação

`UploadHandler` recebe o corpo já descodificado. Num upload simples, usa o último segmento do URL como nome. Num formulário multipart, `getBoundary` lê o delimitador e `parseMultipart` separa as partes com nome de ficheiro. `sanitizeFilename` verifica o nome e limita-o a 200 bytes.

Antes de escrever um multipart, o servidor verifica nomes repetidos e conflitos com ficheiros existentes. `saveFile` abre o diretório e cria o ficheiro via `/proc/self/fd` com `open`, `O_EXCL` e `O_NOFOLLOW`. Um conflito detetado devolve `409`. O sucesso devolve `201`. Se a escrita falhar, podem ficar ficheiros parciais ou partes anteriores no disco.

`DeleteHandler` devolve `501` quando a rota autoriza explicitamente DELETE. Uma rota que recusa o método responde `405`. A lista de funções permitidas impede eliminar ficheiros ou diretórios.

### Respostas fixas e redirecionamentos

`RedirectHandler` lê o primeiro par código/destino. Para 2xx envia texto, salvo quando o código é 204 ou o método é HEAD. Para 3xx define `Location`. Um destino absoluto é usado diretamente. Para um destino relativo, `buildTarget` usa `http://` e o Host do pedido. A rota `/old` é um exemplo de 301. A rota `/post_body` do tester é um exemplo de resposta fixa.

## 7. CGI sem um segundo poll

[CGIJob.hpp](includes/CGIJob.hpp) contém o PID, os dois descritores usados pelo pai, o corpo de entrada, a posição já escrita, a saída acumulada, o prazo e os indicadores de conclusão. [CGIHandler.cpp](srcs/CGIHandler.cpp) gere o processo. [Server.cpp](srcs/Server.cpp) gere os eventos.

1. `handle` valida o método, o script e o intérprete. `buildEnv` prepara variáveis como `REQUEST_METHOD`, `QUERY_STRING`, `CONTENT_LENGTH` e `SCRIPT_FILENAME`. Os restantes cabeçalhos elegíveis tornam-se variáveis `HTTP_*`.
2. `launch` cria dois pipes e executa `fork`. O filho usa `dup2` para ligar stdin e stdout, muda para o diretório do script e chama `execve`. O pai fecha os extremos desnecessários e configura os seus descritores como não bloqueantes.
3. `takeJob` retira o trabalho do handler temporário. `registerCgiJob` associa os pipes ao cliente. Sem corpo de entrada, o pai fecha imediatamente a escrita para que o script veja o fim dos dados.
4. `handleCgiPipe` chama `writeInput` quando há espaço e `readOutput` quando há dados. `reapChild` usa `waitpid` com `WNOHANG`. Um processo pode terminar antes de o servidor ler toda a saída.
5. `processCgiJobs` verifica o prazo e a conclusão. `isComplete` exige a saída fechada e o filho recolhido. `abortCgiJob` interrompe o trabalho em caso de falha. `cleanupCgiJob` retira os descritores e o registo.
6. `makeResponse` interpreta os cabeçalhos e o corpo produzidos pelo CGI. Exige `Content-Type` e ignora os campos de tamanho e codificação do script. Falhas de execução ou saída inválida podem produzir `502`. Um prazo expirado produz `504`.

Por omissão, o CGI dispõe de 5 segundos sem progresso e de 120 segundos no total. Cada transferência de bytes pelos pipes renova apenas o prazo de inatividade. Um valor positivo em `WEBSERV_CGI_TIMEOUT_MS` define os dois limites em milissegundos. O limite de saída é 128 MiB por trabalho. Consulta também [a implementação CGI](CGI_IMPLEMENTATION.md).

### 7.1. Porque funciona um POST para um ficheiro que não existe?

O tester envia `POST /directory/youpla.bla` com 100 000 000 bytes. Na pasta existe `youpi.bla`, com um nome diferente. A configuração manda executar `./cgi_tester` para os pedidos POST terminados em `.bla`. Esse programa lê o corpo da entrada padrão e consegue responder mesmo que o último nome do caminho seja virtual. O servidor não cria `youpla.bla`.

Há dois modelos de execução no projeto.

| Passo | Script Python | Rota do tester |
|---|---|---|
| Pedido | `GET /cgi-bin/hello.py` | `POST /directory/youpla.bla` |
| Regra escolhida | Prefixo `/cgi-bin` | Extensão `.bla` |
| Programa executado | `/usr/bin/python3` | `./cgi_tester` |
| Argumento em `argv[1]` | Caminho do script Python existente | Caminho calculado para `youpla.bla` |
| `SCRIPT_NAME` | `/cgi-bin/hello.py` | String vazia |
| Requisito no disco | O script tem de ser um ficheiro regular | O diretório pai tem de existir. O nome final pode ser virtual. |

A possibilidade de usar um nome virtual depende também do programa CGI. Se esse programa tentar abrir o ficheiro indicado em `argv[1]`, a ausência do ficheiro pode fazê-lo falhar.

### 7.2. Como se escolhe a configuração de um POST de 100 MB

Segue o pedido em [tester.config](configurations/tester.config), [ServerConfig.cpp](srcs/ServerConfig.cpp) e [Server.cpp](srcs/Server.cpp).

1. O socket da porta 8081 recebe o pedido. `Request::selectServer` associa `Host: localhost:8081` ao bloco que aceita `localhost`.
2. `ServerConfig::findLocation` encontra o prefixo `/directory` e a extensão `.bla`. Como o método é POST, escolhe a regra de extensão. A lista `allow_methods GET` do prefixo aplica-se aos pedidos que ficam nessa rota. A regra `.bla` tem a sua própria lista, que permite POST.
3. A regra de extensão não define `root`. Herda o valor `.` de `/directory`. Ao arrancar na raiz do projeto, o caminho calculado é `./directory/youpla.bla`.
4. Nenhuma das duas rotas define um limite de corpo. `bodyLimit` usa os `100M` do servidor. O parser multiplica por 1 000 000, portanto o limite é exatamente 100 000 000 bytes. O limite de 100 bytes de `/post_body` pertence a outra rota.
5. `Request::parseBody` rejeita tamanhos **superiores** ao limite. Com `Content-Length: 100000000`, espera até ter o corpo todo. Com `chunked`, verifica o total acumulado dos dados de cada bloco. Em ambos os casos, um corpo de 100 000 001 bytes ultrapassa o limite e produz `413` antes de lançar o CGI.

Para GET, a pesquisa segue o prefixo. Por isso, `GET /directory/` procura `youpi.bad_extension` como índice e `GET /directory/youpla.bla` continua a exigir um ficheiro real.

### 7.3. O que mudou na validação do caminho

Em [CGIHandler.cpp](srcs/CGIHandler.cpp), `extensionRoute` indica se o nome da regra escolhida começa por ponto. A chamada que liga essa decisão à validação é a seguinte.

```cpp
resolvePath(root, req.path, scriptPath, false, extensionRoute)
```

Os três primeiros argumentos são a raiz, o caminho HTTP e a variável que recebe o caminho calculado. Os dois últimos controlam a resposta de [Handler::resolvePath](srcs/Handler.cpp) quando uma abertura falha.

| Parâmetro | Efeito |
|---|---|
| `optional` | Quando vale `true`, permite ao handler estático ignorar um índice indisponível e procurar o seguinte. Na chamada do CGI vale `false`. |
| `virtualFile` | Quando vale `true`, admite uma falha de abertura no último segmento se o pai for um diretório. No CGI recebe o valor de `extensionRoute`. |

Para `/directory/youpla.bla`, a função percorre primeiro `directory` e depois `youpla.bla`. Um componente existente é aberto com `O_PATH | O_NOFOLLOW` e verificado através do descritor. Um link simbólico é recusado. Se faltar o diretório intermédio, o pedido termina com `404`. Se a abertura falhar só no último segmento, a função confirma que `./directory` é um diretório antes de aceitar o nome virtual.

Como o projeto não consulta a causa da falha de `open`, esta exceção pode abranger outras falhas de abertura do último segmento. A verificação não prova que o ficheiro está ausente. O handler continua a validar a extensão e a disponibilidade do programa CGI.

### 7.4. Por onde passam os 100 000 000 bytes

```text
socket do cliente → Client::input → Request::body
    → CGIJob::requestBody → pipe de entrada → cgi_tester
    → pipe de saída → CGIJob::output → Response
    → Client::output → socket do cliente
```

`buildEnv` define `CONTENT_LENGTH` com o tamanho do corpo descodificado, `PATH_INFO` com o caminho HTTP e `SCRIPT_FILENAME` com o caminho calculado. `launch` prepara os pipes, muda o diretório de trabalho do filho para a pasta do script e executa o programa indicado em `cgi_path`.

O único `poll` do servidor acompanha os dois pipes. `writeInput` tenta escrever até 65 536 bytes por operação e incrementa `bytesSent` pelo número realmente escrito. Ao terminar, fecha a entrada para o processo receber o fim dos dados. `readOutput` recolhe a saída à medida que fica disponível. O servidor pode ler a resposta do CGI enquanto ainda lhe envia o corpo.

O limite de saída é independente do limite de entrada. Os 128 MiB correspondem a 134 217 728 bytes e incluem os cabeçalhos produzidos pelo CGI. O prazo do CGI começa depois da preparação dos descritores. O servidor guarda o pedido completo antes de iniciar o processo e acumula a saída antes de responder, por isso o consumo de memória pode superar bastante os 100 MB do pedido.

### 7.5. Como reproduzir e interpretar o resultado

No servidor que estava em execução antes da correção, `youpla.bla` devolveu `500` mesmo com apenas 3 bytes, enquanto `youpi.bla` devolveu `200`. Essa comparação permitiu separar o problema do nome do ficheiro da validação do tamanho. A mensagem `bad status code` do tester, por si só, não identifica o código HTTP.

Com o executável atualizado e `cgi_tester` disponível na raiz, inicia o servidor num terminal.

```sh
make
./webserv configurations/tester.config
```

Noutro terminal, executa estes pedidos. O último comando envia 100 MB e descarta a resposta depois de contar os bytes.

```sh
curl -sS -o /dev/null -w 'HTTP %{http_code} | %{size_download} bytes\n' \
  --data-binary abc http://localhost:8081/directory/youpi.bla
curl -sS -o /dev/null -w 'HTTP %{http_code} | %{size_download} bytes\n' \
  --data-binary abc http://localhost:8081/directory/youpla.bla
head -c 100000000 /dev/zero | curl -sS -o /dev/null \
  -w 'HTTP %{http_code} | %{size_download} bytes\n' \
  --data-binary @- http://localhost:8081/directory/youpla.bla
```

Estes foram os resultados dos testes locais com a versão corrigida, numa porta de teste isolada.

| Destino | Corpo enviado | Estado HTTP | Corpo recebido |
|---|---:|---:|---:|
| `/directory/youpi.bla` | 3 bytes | 200 | 3 bytes |
| `/directory/youpla.bla` | 3 bytes | 200 | 3 bytes |
| `/directory/youpla.bla` | 100 000 000 bytes | 200 | 100 000 000 bytes |

O teste confirmou o estado e a contagem de bytes. Não comparou o conteúdo byte a byte nem cobriu a sequência completa do tester oficial.

| Se receberes | Onde começar a verificar |
|---|---|
| `403` ou `404` | Verifica o diretório de arranque, a raiz herdada, a existência de `directory/` e os links simbólicos. |
| `405` | Confirma o método, a extensão e a configuração carregada pelo processo em execução. |
| `413` | Compara o comprimento do corpo com `bodyLimit`. Confirma que arrancaste com `tester.config`. |
| `500` | Verifica se `./cgi_tester` existe, tem permissão de execução e se o servidor conseguiu preparar o processo. |
| `502` | Verifica a saída e o estado de término do filho, incluindo a presença de `Content-Type`. |
| `504` | Verifica o tempo de execução do CGI e o valor de `WEBSERV_CGI_TIMEOUT_MS`. |

## 8. Da resposta ao fecho

[Response.cpp](srcs/Response.cpp) implementa o estado HTTP, os cabeçalhos e o corpo definidos em [Response.hpp](includes/Response.hpp). `clear` repõe o estado inicial. `setError` usa uma página HTML gerada ou o conteúdo fornecido. `takeMessage` transfere o corpo para o buffer de saída e insere no início a linha HTTP/1.1, os campos e a linha vazia. Acrescenta `Content-Length`, `Date` e `Server` quando faltam.

`queueResponse` define `Connection: close`, liberta o parser e ativa `POLLOUT`. `handleWrite` envia apenas os bytes a partir de `offset`. Se o sistema aceitar parte dos dados, o envio continua no evento seguinte. O servidor fecha a ligação após uma resposta. Não há reutilização da ligação para um segundo pedido.

Nos erros 408, 413, 414 e 431, `draining` permite terminar a escrita com `shutdown(SHUT_WR)` e descartar entrada pendente durante até dois segundos. `removeClients` retira pedidos, trabalhos CGI e interesse no `poll` antes de fechar o socket. No encerramento geral, `shut_down` fecha os sockets através dos clientes e listeners. A lista de eventos é apenas limpa, evitando fechar novamente os mesmos descritores.

## 9. Páginas e código auxiliar

| Ficheiro | Responsabilidade |
|---|---|
| [index.html](www/index.html) | Liga o formulário à listagem de uploads. |
| [upload.html](www/upload.html) | Envia um formulário multipart para `/upload` e mostra o resultado. |
| [delete.html](www/delete.html) | Envia DELETE para o caminho de um ficheiro. |
| [uploads.html](www/uploads.html) | Página HTML estática. A listagem de `/uploads/` é gerada pelo código C++. |
| [hello.py](www/cgi-bin/hello.py) | Exemplo de CGI que imprime o método e a query em texto simples. |
| [Process.hpp](includes/Process.hpp) e [Process.cpp](srcs/Process.cpp) | Código auxiliar fora do Makefile. Usa `socketpair` para comunicação, cria e recolhe processos e implementa `ProcessTimer` com um processo auxiliar. O CGI ativo usa os próprios pipes e prazos. |
| [utils.cpp](srcs/utils.cpp) | Valida valores decimais com std::strtoul. O CGI usa nowMs com /proc/uptime para medir intervalos inferiores a um segundo. httpDate usa std::time, std::gmtime e std::strftime para gerar a data HTTP em UTC. As declarações estão em [utils.hpp](includes/utils.hpp). |

### Processos auxiliares e relógio

Se a preparação ou a execução do CGI falhar no filho, `CgiChildFailure` propaga-se até ao `main` desse processo, que termina com o código 127. O filho herdou uma cópia do estado do servidor. Por isso, `g_cgiChild` impede que o destrutor de `Server` interrompa trabalhos que pertencem ao pai.

O módulo auxiliar `Process.cpp`, fora do executável principal, comunica o resultado de `execve` através de um par de sockets. Em caso de sucesso, `FD_CLOEXEC` fecha o extremo do filho e o pai lê o fim dos dados. Em caso de falha, o filho envia um byte e aguarda que o pai o termine e recolha. O temporizador auxiliar usa a mesma espera depois de comunicar que o prazo expirou.

O Linux apresenta o tempo decorrido em `/proc/uptime` com duas casas decimais. A função `nowMs` converte esse valor em milissegundos, com resolução de 10 ms. O limite de um segundo na espera do servidor permite voltar a consultar `g_running` mesmo se o sinal chegar imediatamente antes de `poll`.

## 10. Como verificar uma alteração

Com o servidor principal em execução, estes comandos fazem um ciclo completo com um nome temporário novo. Executa-os em Bash.

```sh
ficheiro=$(mktemp)
nome=$(basename "$ficheiro")
printf 'teste do webserv' > "$ficheiro"
curl -i -F "file=@$ficheiro" http://localhost:8081/upload
curl -i "http://localhost:8081/uploads/$nome"
curl -i -F "file=@$ficheiro" http://localhost:8081/upload
```

Espera `201`, `200` com o texto original e `409`. Para confirmar que o ficheiro se mantém, testa DELETE e volta a ler o mesmo recurso.

```sh
curl -i -X DELETE "http://localhost:8081/uploads/$nome"
curl -i "http://localhost:8081/uploads/$nome"
```

Espera `501` e depois `200` com o conteúdo original. Para testar o limite da configuração do tester, arranca `./webserv configurations/tester.config` em vez do servidor principal.

```sh
head -c 100 /dev/zero | curl -i --data-binary @- http://localhost:8081/post_body
head -c 101 /dev/zero | curl -i --data-binary @- http://localhost:8081/post_body
```

O primeiro pedido cabe no limite e devolve `200`. O segundo devolve `413`. Para localizar uma diferença, começa por `parseHeaders`, confirma a rota em `findLocation` e verifica o limite em `bodyLimit`. Se o corpo estiver correto, segue para o handler e inspeciona a resposta antes de `queueResponse`.

### Limites da implementação

Os sockets são não bloqueantes, mas operações de disco continuam síncronas. Os corpos e as respostas são materializados em memória. Os limites por pedido e por CGI não constituem um limite global de memória. A configuração atual disponibiliza uploads sem autenticação. Os testes locais não demonstram isolamento perante alterações concorrentes ao sistema de ficheiros nem substituem a avaliação completa da 42.
