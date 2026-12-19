# webserv — defense and explanation guide

Companion to `README.md` for the 42 defense: what the project is, how the code
works, what to show, how to answer likely questions, and how to practise the
live-modification step. Copy-paste commands for every evaluation-sheet item are
in `EVALUATION.md`.

The diagrams are Mermaid blocks: GitHub (and most Markdown viewers) render
them; in a plain editor they are readable as structured text. Every section
names the files and functions to open when you explain it.

## 1. The 30-second pitch

> webserv is an HTTP/1.1 server written from scratch in C++98. One process
> runs a single `epoll` loop; every listening socket, client socket and CGI
> pipe is a non-blocking descriptor registered on that loop. Requests are
> parsed incrementally, routed by longest location prefix, answered by one
> handler (static file, upload, delete, redirect or CGI) and framed with
> `Content-Length` and the right `Connection` header. Nothing blocks the
> loop: slow clients hit a header deadline, idle clients are closed, CGI
> programs run asynchronously on pipes in the same loop and are bounded by
> timeout and output caps.

## 2. Quick commands

```sh
make -s re                                   # build (C++98, -Wall -Wextra -Werror)
./webserv config/default.conf               # listens on localhost:8000
make test-run                               # 271 GoogleTest unit tests
make test-stress                            # 7 live scenarios, 32 assertions
WEBSERV_LOG_LEVEL=DEBUG ./webserv config/default.conf   # startup + access logs
```

For the evaluation-sheet walkthrough (config checks, curl commands, CGI error
and timeout demos, port-conflict checks, siege, tester), open `EVALUATION.md`.

## 3. Repository map

```
src/main.cpp                 entry point: read config -> Server::init() -> Server::run()
src/lexer/Lexer.cpp          tokenizes the configuration file (comments, braces, words, paths)
src/parser/config/           ConfigParser: grammar, duplicate rules, defaults, errors
src/config/                  ServerConfig, LocationConfig, FileConfig (stat/access helpers)
src/server/Server.cpp        builds one Acceptor per listen port; owns the Reactor
src/server/Acceptor.cpp      accepts clients in a loop; spare descriptor for EMFILE
src/server/Reactor.cpp       epoll loop, handler registry, timeout sweep, deferred deletion
src/server/Connection.cpp    per-client buffers, HTTP framing, keep-alive, CGI hook
src/parser/request/          incremental HTTP request parser (headers, body, chunked)
src/server/Router.cpp        location matching, methods, body limit, dispatch
src/server/StaticFileHandler.cpp / UploadHandler.cpp / DeleteHandler.cpp
src/http/request|response/   HttpRequest, HttpResponse, ResponseBuilder (MIME, errors)
src/cgi/CgiHandler.cpp       fork/exec, pipes, env, output parsing, timers, caps
src/cgi/CgiPipeEventHandler.cpp  reactor callbacks for the two CGI pipes
src/logger/Logger.cpp        level-filtered stderr logger
test/unit/                   GoogleTest suite mirroring src/
scripts/stress/              reproducible live stress scenarios
EVALUATION.md                command-by-command evaluation walkthrough
config/                      example configurations + grammar_spec.md
cgi-bin/                     sample CGI scripts
fixtures/tester/             YoupiBanane tree for the 42 tester
```

## 4. The big picture

### 4.1 Components and relationships

```mermaid
flowchart TD
    main["main()"] --> lexer["Lexer"]
    lexer --> cfg["ConfigParser"]
    cfg --> server["Server"]
    server --> acceptor["Acceptor (one per listen port)"]
    acceptor -->|"accept()"| reactor["Reactor (single epoll loop)"]
    reactor -->|"read/write event"| conn["Connection"]
    conn --> parser["HttpRequestParser (incremental)"]
    conn --> router["Router"]
    router --> stat["StaticFileHandler"]
    router --> up["UploadHandler"]
    router --> del["DeleteHandler"]
    router --> rb["ResponseBuilder (redirects, errors)"]
    conn -->|"CGI request"| cgi["CgiHandler"]
    cgi -->|"fork/dup2/execve"| child["CGI child"]
    cgi -->|"stdout READ, stdin WRITE"| reactor
    stat --> resp["HttpResponse"]
    up --> resp
    del --> resp
    rb --> resp
    cgi -->|"parseOutput -> HttpResponse"| resp
    resp --> conn
    conn -->|"send() on EPOLLOUT"| reactor
```

- `Acceptor` and the `Reactor` are external objects owned by `Server`.
- `Connection` and `CgiPipeEventHandler` are owned by the `Reactor` and deleted
  by it (after the current `dispatch` finishes).
- `CgiHandler` is owned by its `Connection`; `HttpResponse` objects are owned
  by the `Connection` (`current_response_`).

### 4.2 One request, end to end

```mermaid
sequenceDiagram
    autonumber
    participant C as Client
    participant A as Acceptor
    participant R as Reactor
    participant N as Connection
    participant P as HttpRequestParser
    participant T as Router
    participant H as Handler
    C->>A: TCP connect
    A->>A: accept() until EAGAIN, set O_NONBLOCK + FD_CLOEXEC
    A->>R: registerOwnedHandler(new Connection, READ)
    R->>R: epoll_wait() returns EPOLLIN
    R->>N: handleReadEvent()
    N->>N: recv() up to 64 KiB into in_buffer_
    N->>P: feed(&in_buffer_[fed_], new_bytes)
    P-->>N: isComplete() or isError()
    N->>T: route(request, server_config_)
    T->>H: dispatchToHandler()
    H-->>T: HttpResponse
    T-->>N: HttpResponse (errors rebuilt via ResponseBuilder)
    N->>N: sendResponse(): Connection header, queueOutput(toString())
    N->>R: updateEvents(fd, READ_WRITE)
    R->>R: epoll_wait() returns EPOLLOUT
    R->>N: handleWriteEvent()
    N->>C: send() from out_sent_
    N->>R: updateEvents(fd, READ) when the queue is empty
```

### 4.3 Ownership and lifetime

| Object | Owner | Freed when |
|---|---|---|
| `Server` | stack in `main` | `main` returns or exception unwinds |
| `Reactor` | member of `Server` | `Server` destructs: deletes owned handlers, reaps retired, closes epoll fd |
| `Acceptor` | `Server::acceptors_` | `Server` destructor (after `run()` returns on error/exit) |
| `Connection` | `Reactor::owned_` | `closeConnection()` unregisters it; `reapRetired()` deletes it next loop pass |
| `CgiPipeEventHandler` | `Reactor::owned_` | pipe closed + unregistered → retired → deleted |
| `CgiHandler` | `Connection::cgi_handler_` | `Connection` closes/deletes it after response flush or disconnect |
| `HttpResponse` | `Connection::current_response_` | replaced on next response, deleted on flush/close |
| `HttpRequest` | parser's current request | parser reset after the request is consumed |

### 4.4 Plain-text fallback

```
main -> Server -> Acceptor(s) -> Reactor(epoll_wait, 1s tick)
                                   ^  |
             accept/new fd         |  v
                                Connection -- recv/send --> client
                                   |   buffers: in_buffer_ (fed_) / out_buffer_ (out_sent_)
                                   |   parser -> Router -> Static/Upload/Delete/Redirect
                                   |            \-> CgiHandler <-> 2 pipes <-> child process
                                   \-> HttpResponse -> queueOutput -> EPOLLOUT
```

## 5. Life of a request (the timeline to tell)

1. **`Reactor::run`** sweeps timeouts, reaps retired handlers, then
   `epoll_wait(epoll_fd_, events_, 10, 1000)`. Ready fds go to `dispatch`:
   `EPOLLIN` → `handleReadEvent`, `EPOLLOUT` → `handleWriteEvent`,
   `EPOLLHUP` → `handleReadEvent`, `EPOLLERR` → log + `handleReadEvent`.
2. **`Acceptor::handleReadEvent`** accepts in a loop (non-blocking,
   `FD_CLOEXEC`), creates a `Connection` and registers it for `READ`. If the
   table is full (`EMFILE`/`ENFILE`), it spends its spare fd to accept and drop
   one pending client, re-opens the spare, and logs at most once per second.
3. **`Connection::handleReadEvent`** reads up to 64 KiB, appends to
   `in_buffer_`, feeds only the new bytes to the parser (`fed_` offset), and
   calls `processRequest()` unless a CGI is pending.
4. **`HttpRequestParser`** validates the request line and headers (HTTP/1.1
   requires `Host`), reads `Content-Length` within the body limit (413 on
   overflow) or decodes `Transfer-Encoding: chunked` as data arrives; header
   bytes are capped at 8 KiB (400).
5. **`Connection::processRequest`** loops over buffered complete requests:
   - parser error → `400`/`413` response, `keep_alive_ = false`,
     `close_after_flush_ = true`, buffer dropped;
   - `keep_alive_ = shouldKeepAlive(request)`;
   - `Router::isCgiRequest` → start `CgiHandler`, mark `cgi_pending_`, return;
   - otherwise `Router::route` → `HttpResponse`, consume the request bytes,
     re-feed any pipelined remainder, queue the response.
6. **`Router::route`** (see §6.6 diagram): unknown method → `501`; no location
   → `404`; body over the location/server limit → `413`; dispatch (method
   check `405` + `Allow`, redirect, GET static, POST upload, DELETE delete).
   Any dispatch result `>= 400` is rebuilt through `ResponseBuilder`; `405`
   gets `Allow`.
7. **Handlers** produce the body/status. `ResponseBuilder` handles redirects,
   configured error pages, and default error pages.
8. **`Connection::sendResponse`** sets `Connection: keep-alive|close` (the
   server always owns this header), logs the access line at DEBUG, and queues
   `response.toString()` (`Content-Length` computed by `HttpResponse`).
9. **`Connection::handleWriteEvent`** sends from `out_sent_`, compacts the
   buffer only after 4 MiB is sent, releases the buffer when empty, then
   either closes (if `close_after_flush_`) or switches to `READ` and processes
   the next buffered request.
10. **Timeouts**: idle keep-alive 30 s; header completion 10 s from the first
    buffered byte; CGI 30 s without progress or 60 s total.

### 5.1 Pipelined requests in one TCP segment

```mermaid
sequenceDiagram
    participant C as Client
    participant N as Connection
    participant P as HttpRequestParser
    C->>N: one segment: req1 + req2
    N->>P: feed() new bytes
    N->>N: processRequest(): req1 complete -> queue resp1
    N->>N: consumeRequest(consumed): erase req1, reset parser, re-feed req2
    N->>N: loop: req2 complete -> queue resp2
    N-->>C: EPOLLOUT flushes resp1 then resp2 in order
    Note over N: A request with Connection close stops the loop and drops the rest. A CGI request pauses it until onCgiComplete
```

### 5.2 Keep-alive decision

```mermaid
flowchart TD
    A["Request complete"] --> B{"Connection header contains close?"}
    B -->|yes| KEEP_OFF["keep_alive_ = false"]
    B -->|no| V{"Version is HTTP/1.1?"}
    V -->|yes| KEEP_ON["keep_alive_ = true"]
    V -->|no| KL{"Connection header contains keep-alive?"}
    KL -->|yes| KEEP_ON
    KL -->|no| KEEP_OFF
    KEEP_ON --> S1["sendResponse: Connection: keep-alive"]
    KEEP_OFF --> S2["sendResponse: Connection: close, close_after_flush_ = true"]
```

## 6. Components in depth

### 6.1 Entry point and configuration (main, Lexer, ConfigParser, Server/LocationConfig)

```mermaid
flowchart LR
    M["main()"] --> R["read config file"]
    R --> L["Lexer.tokenize"]
    L --> CP["ConfigParser.parseConfig"]
    CP --> V["vector of ServerConfig"]
    V --> INIT["Server::init()"]
    INIT --> OK{"all Acceptor binds ok?"}
    OK -->|yes| RUN["Server::run -> Reactor::run"]
    OK -->|no| ERR["delete failed Acceptor, throw runtime_error"]
    ERR --> EXIT["main logs [ERROR] ... return 1"]
    L -->|"lexical error"| EXIT
    CP -->|"syntax/semantic error"| EXIT
```

- **`main`** accepts zero or one argument: no argument uses
  `config/default.conf`, one argument uses that config path, and more than one
  is a usage error. It reads the file fully, runs
  `Lexer` → `ConfigParser::parseConfig()`, rejects an empty config, constructs
  `Server(configs)`, calls `init()` then `run()`. Any exception is logged with
  `Logger::error` and exits 1.
- **`Lexer`** scans characters: whitespace and `#` comments are skipped;
  `{ } ;` are tokens; words, numbers, paths (starting with `/` or containing
  `/`) and URLs are produced with line/column information for error messages.
- **`ConfigParser`** grammar is documented in `config/grammar_spec.md`.
  - Server directives: `listen [host:]port` (one per block; host must be a
    valid hostname/IPv4, port 1–65535), `server_name name...`,
    `root path` (mandatory at server level), `index file...`,
    `client_max_body_size N[m]`, `error_page code... path`.
  - Location directives: `method GET|POST|DELETE ...`,
    `autoindex on|off`, `root path`, `index file...`,
    `client_max_body_size N[m]`, `upload_dir path`, `return [code] target`,
    `error_page code... path`, `cgi_pass .ext interpreter`.
  - Duplicates are rejected per directive policy (`error_page` and
    `cgi_pass` accumulate; one per code / extension; nested locations are an
    error; `..` path segments are rejected; keywords are case-sensitive).
  - Defaults: `listen localhost:80`, `index index.html`,
    `method GET POST DELETE`, `autoindex off`, body limit 1 MiB, idle timeout
    30 s, header timeout 10 s (`ServerConfig` constructor). A location
    inherits the server root if it has no `root`; a location body limit
    overrides the server limit only if the directive was written there
    (`client_max_body_size_set_`).
  - `return` requires a 3-digit status 100–511 and a path or URL; code defaults
    to 302 when omitted.
  - `cgi_pass` requires `.` + alphabetic extension and an interpreter path; two
    entries with the same extension are an error.
- Multiple server blocks with different `listen` values produce one `Acceptor`
  each. The same `host:port` twice (or a second `webserv` on the same port)
  makes the second bind fail: `Acceptor` logs `[ERROR] bind: ...`, `Server`
  throws, `main` logs and exits 1. `server_name` is stored but not used for
  routing (no virtual hosts).

### 6.2 Server and Acceptor

`Server::init` creates an `Acceptor` per `(host, port)`. The `Acceptor` owns
the listening socket (`SO_REUSEADDR`, `O_NONBLOCK`, `FD_CLOEXEC`) and one
spare `/dev/null` descriptor registered as a handler for the listening fd.

```mermaid
flowchart TD
    EV["Acceptor::handleReadEvent"] --> ACC["accept()"]
    ACC -->|"fd >= 0"| FCN["fcntl O_NONBLOCK + FD_CLOEXEC"]
    FCN -->|ok| REG["new Connection(fd, config, reactor, port)"]
    REG --> OWN["reactor.registerOwnedHandler(conn, READ)"]
    OWN --> ACC
    FCN -->|fail| CL["close(client_fd)"] --> ACC
    ACC -->|EINTR| ACC
    ACC -->|EAGAIN or EWOULDBLOCK| RET["return; next event"]
    ACC -->|EMFILE or ENFILE| DROP["dropOnePendingClient()"] --> RET
    ACC -->|other error| LOG["Logger::error(accept: ...)"] --> RET
    DROP --> D1["close spare_fd_; accept one pending client; close it"]
    D1 --> D2["reopen spare_fd_ = /dev/null; log at most once per second"]
```

- Accept loop runs until `EAGAIN`, so several pending connections are taken in
  one readiness event without blocking.
- **Why the spare descriptor:** with the process fd table full, `accept()`
  returns `EMFILE`, the listening socket stays readable, and a naive loop
  would log every epoll pass and spin. Closing the spare fd frees one slot;
  `accept()` takes one pending client and closes it (draining one backlog
  entry), the spare is re-opened, and the error log is throttled to once per
  second. The stress test `scripts/stress/fd_exhaustion.py` asserts zero log
  growth and zero CPU ticks in one second under `ulimit -n 64`.
- New `Connection`s receive the listener port for `SERVER_PORT` fallback and
  register as *owned* handlers (reactor deletes them).

### 6.3 Reactor — the event loop

```mermaid
flowchart TD
    RUN["Reactor::run()"] --> SW["sweepTimeouts(time(NULL))"]
    SW --> RP["reapRetired()"]
    RP --> WAIT["waitForEvents(): epoll_wait(events[10], 1000 ms)"]
    WAIT -->|"n < 0 and errno != EINTR"| ERR["Logger::error(epoll_wait: ...); return"]
    WAIT -->|"n < 0 and errno == EINTR"| RUN
    WAIT -->|"n >= 0"| DISP["dispatch(n)"]
    DISP --> CHK
    CHK{"event has EPOLLIN?"} -->|yes| HR["handler->handleReadEvent()"]
    CHK -->|no| CHK2{"EPOLLOUT?"}
    HR --> CHK2
    CHK2 -->|yes| HW["handler->handleWriteEvent()"]
    CHK2 -->|no| CHK3{"EPOLLHUP or EPOLLERR?"}
    HW --> CHK3
    CHK3 -->|yes| HH["handleHangup/handleError -> handleReadEvent()"]
    CHK3 -->|no| RUN
    HH --> RUN
```

- **One epoll instance**, created with `epoll_create(1)` and `FD_CLOEXEC`.
  `EPOLLIN` maps to `READ`, `EPOLLOUT` to `WRITE`, both to `READ_WRITE`
  (`EventType` in `inc/server/EventType.hpp`).
- **Handler registry**: `handlers_` maps fd → `{handler, events mask}`.
  `registerHandler` adds the fd to epoll (`EPOLL_CTL_ADD`); `updateEvents`
  switches the interest mask with `EPOLL_CTL_MOD` (only when the mask changes);
  `unregisterHandler` does `EPOLL_CTL_DEL`, removes the entry, and for owned
  handlers moves the pointer from `owned_` to `retired_`.
- **Deferred deletion**: `dispatch` never deletes a handler. Unregistration
  during a read/write event only moves it to `retired_`; `reapRetired()` at
  the top of the next loop iteration deletes it, so `dispatch` never touches
  a freed object. This is why `closeConnection()` can call
  `unregisterHandler(fd_)` from inside `handleReadEvent`.
- **Timeout sweep**: every loop pass calls `isTimedOut(now)` on every
  registered handler and `handleTimeout()` when true. The 1 s `epoll_wait`
  timeout guarantees that the sweep runs at least once per second even with
  no events, which is what drives idle/header/CGI deadlines and the
  `waitpid(WNOHANG)` reaping of CGI children.
- **I/O invariant**: only `handleReadEvent`/`handleWriteEvent` (reactor
  events) call `recv`/`send`/`read`/`write` on sockets and pipes. No other
  code path reads or writes event-driven descriptors.

### 6.4 Connection — buffers, HTTP state, close semantics

```mermaid
stateDiagram-v2
    [*] --> READING_HEADERS
    READING_HEADERS --> READING_HEADERS: partial request buffered
    READING_HEADERS --> DISPATCHING: parser isComplete()
    READING_HEADERS --> WRITING_RESPONSE: parser isError()
    DISPATCHING --> RUNNING_CGI: CGI request started
    DISPATCHING --> WRITING_RESPONSE: normal response or CGI start failed
    RUNNING_CGI --> WRITING_RESPONSE: onCgiComplete()
    WRITING_RESPONSE --> WRITING_RESPONSE: pipelined next request queued
    WRITING_RESPONSE --> READING_HEADERS: queue flushed, keep-alive, nothing buffered
    WRITING_RESPONSE --> CLOSED: close_after_flush_ and queue flushed
    READING_HEADERS --> CLOSED: EOF/error with empty queue, or timeout
    DISPATCHING --> CLOSED: timeout or send error
    RUNNING_CGI --> CLOSED: client disconnect or send error
```

(The enum in `ConnState.hpp` also lists `READING_BODY`, which is unused: the
parser tracks the body state internally and the connection stays
`READING_HEADERS` until a complete request is dispatched.)

**Fields that matter** (`inc/server/Connection.hpp`):

| Field | Purpose |
|---|---|
| `in_buffer_`, `fed_` | received bytes and how many of them were already given to the parser |
| `out_buffer_`, `out_sent_`, `out_view_` | queued response bytes, send offset, lazy view for `getOutBuffer()` |
| `request_parser_` | per-connection incremental parser |
| `current_response_` | last built `HttpResponse` (kept until flushed) |
| `listener_port_` | fallback `SERVER_PORT` for CGI |
| `last_activity_` | updated on read/write; drives the 30 s idle timeout |
| `header_deadline_` | 10 s deadline from first byte until `headersComplete()` |
| `keep_alive_`, `close_after_flush_` | decide `Connection` header and whether to close after the flush |
| `cgi_pending_`, `cgi_handler_`, `cgi_suppress_body_` | async CGI state |
| `log_method_`, `log_target_`, `log_version_` | access-log request line (set per parsed request) |

**Read path:**

```mermaid
flowchart TD
    R["handleReadEvent()"] --> RC{"recv() > 0?"}
    RC -->|"<= 0"| PEND{"response bytes pending?"}
    PEND -->|yes| CF["close_after_flush_ = true; return"]
    PEND -->|no| CL["closeConnection()"]
    RC -->|yes| AP["append to in_buffer_; feed parser from fed_; fed_ += n"]
    AP --> UP["last_activity_ = now"]
    UP --> CP{"cgi_pending_?"}
    CP -->|yes| RET["return (wait for CGI)"]
    CP -->|no| PR["processRequest()"]
```

- **No `errno` after I/O**: `recv`/`send` return `> 0`, `0` or `< 0`; `<= 0`
  is treated as EOF/error, with pending output flushed first when `recv`
  returns 0. With level-triggered epoll, a retryable condition simply fires
  the event again.
- **Write path:**

```mermaid
flowchart TD
    W["handleWriteEvent()"] --> S["send(fd, out_buffer_ + out_sent_, remaining)"]
    S -->|"<= 0"| CL["closeConnection()"]
    S -->|"> 0"| ADV["out_sent_ += sent"]
    ADV --> MORE{"more bytes left?"}
    MORE -->|yes| CMP{"out_sent_ > 4 MiB?"}
    CMP -->|yes| ER["erase sent prefix, out_sent_ = 0"] --> RET["return; wait for next EPOLLOUT"]
    CMP -->|no| RET
    MORE -->|no| REL["release out_buffer_ (swap), out_sent_ = 0"]
    REL --> CGI{"cgi_pending_?"}
    CGI -->|yes| KEEP["keep handler/response; updateEvents(READ)"]
    CGI -->|no| DEL["delete cgi_handler_;
    delete current_response_"]
    DEL --> CLS{"close_after_flush_?"}
    CLS -->|yes| CLOSE["closeConnection()"]
    CLS -->|no| READ["updateEvents(READ)"]
    READ --> NEXT{"in_buffer_ non-empty?"}
    NEXT -->|yes| PROC["processRequest() (pipelined)"]
    NEXT -->|no| IDLE["state = READING_HEADERS"]
```

- **Buffers are offsets, not repeated erases**: `out_sent_` avoids quadratic
  memmove on large responses; the buffer is compacted only after 4 MiB has
  been sent and released with `std::string().swap(...)` when finished.
  `consumeRequest(consumed)` erases only the consumed request from
  `in_buffer_`, resets the parser, and re-feeds any remainder (pipelined
  next request or partial body).
- **Pipelining loop**: `processRequest` loops while `in_buffer_` is non-empty,
  `close_after_flush_` is false and `cgi_pending_` is false. Each iteration:
  set the header deadline if unset; test `headersComplete()` to clear it; error
  branch; stop if not complete; otherwise route/CGI, consume, queue. A request
  with `Connection: close` (or an error) sets `close_after_flush_`, so the
  rest of the pipeline is dropped after the response is flushed.
- **CGI pause/resume**: if a request is a CGI request, `CgiHandler` is created
  and started; on success `consumeRequest` runs, `cgi_pending_ = true` and the
  loop returns. `handleWriteEvent` (after the CGI response flushes) deletes
  the handler/response and calls `processRequest` again for any buffered
  pipeline. On start failure the handler's status (502) is turned into an
  error response, queued, and processing continues.
- **Error responses** (parser error 400/413): the request buffer is dropped,
  the parser reset, `keep_alive_ = false`, `close_after_flush_ = true`, and
  the error response is queued.
- **HEAD**: `HEAD_REQUEST` is computed from the parser request and passed to
  `HttpResponse::setSuppressBody` for every response path (errors, normal,
  CGI), so a response to HEAD keeps `Content-Length` but sends no body. In the
  shipped configuration HEAD is not in any location's `method` list, so it
  answers `405` with `Allow` and no body (the 42 tester expects that).
- **Timeouts** (`isTimedOut`/`handleTimeout`): if a CGI is pending the
  connection delegates to `cgi_handler_->isTimedOut(now)` and returns (the CGI
  owns its timers). Otherwise idle >= 30 s or an expired header deadline
  (`header_deadline_ != 0 && now >= header_deadline_`) closes the connection.
- **Access log**: `logAccess` builds `peer "METHOD target VERSION" status
  body-size` and sends it to `Logger::debug`; `peerAddress` uses
  `getpeername` + `inet_ntop` for IPv4/IPv6 and returns `-` for non-INET
  sockets.

### 6.5 HttpRequestParser — incremental and bounded

```mermaid
stateDiagram-v2
    [*] --> REQUEST_LINE
    REQUEST_LINE --> HEADERS: CRLF found and three space-separated tokens
    REQUEST_LINE --> ERROR: malformed line or header block > 8 KiB
    HEADERS --> BODY: Content-Length > 0 or chunked
    HEADERS --> DONE: no body
    HEADERS --> ERROR: bad header line, missing Host in HTTP/1.1, bad Content-Length, > 8 KiB
    BODY --> BODY: data arrives, not complete yet
    BODY --> DONE: full body received or terminal 0-chunk
    BODY --> ERROR: 413 limit exceeded or bad chunk syntax
    DONE --> [*]
    ERROR --> [*]
```

- **State**: `REQUEST_LINE`, `HEADERS`, `BODY`, `DONE`, `ERROR`; `feed(data,
  len)` appends to its own buffer and loops parsing while the state advances
  (`cursor_` moves) and the state is not `DONE`/`ERROR`. At the end of each
  feed it drops consumed bytes: `consumed_ += cursor_; buffer_.erase(0,
  cursor_)`. `consumed_` is what the connection uses to erase the request from
  `in_buffer_`. `reset()` frees the buffer and starts over.
- **Request line**: exactly `METHOD SP target SP version` (two spaces, no
  extra space). `HttpRequest` stores the method/URI/version; a missing
  `Host` header in HTTP/1.1 (or an empty header block) is an error.
- **Headers**: lines `Name: value` (trimmed, names lower-cased by
  `HttpRequest::setHeader`); a header line without `:` is an error. While the
  end-of-headers marker (`\r\n\r\n`) is missing the parser waits, unless the
  accumulated header block exceeds `MAX_HEADER_BYTES` (8192) → `400`.
- **Body**:
  - `Content-Length`: digits parsed with an overflow-safe comparison against
    the server's `client_max_body_size_` → `413` when exceeded, `400` for
    non-digits. `parseBody` waits until that many bytes are buffered, then
    copies them into the request body once.
  - `Transfer-Encoding: chunked`: `unchunkBody` reads one `<hex-size>[;ext]
    CRLF <data> CRLF` chunk at a time as bytes arrive (size overflow/limit →
    `413`, bad syntax → `400`); `request_.appendBody` appends each chunk
    directly; the `0` chunk validates the final CRLF and finishes. Trailers
    after the zero chunk are not supported (would be `400`).
- **Visibility to the connection**: `headersComplete()` is true in `BODY` and
  `DONE` (used to clear the header deadline), `isComplete()` is `DONE`,
  `isError()` is `ERROR`, `errorStatus()` is `413` for limit errors and `400`
  otherwise. `isError()` is checked before `isComplete()`.

### 6.6 Router and handlers

```mermaid
flowchart TD
    REQ["Router::route(request, config)"] --> K{"known method? GET/HEAD/POST/DELETE"}
    K -->|no| E501["buildErrorResponse(501)"]
    K -->|yes| L{"matchLocation(uri)"}
    L -->|no| E404["buildErrorResponse(404)"]
    L -->|yes| BL{"body.size() > effective limit?"}
    BL -->|yes| E413["buildErrorResponse(413)"]
    BL -->|no| D["dispatchToHandler(location)"]
    D --> M{"method in location.method?"}
    M -->|no| S405["statusResponse(405)"]
    M -->|yes| RD{"return configured?"}
    RD -->|yes| RDR["buildRedirect (invalid return -> 500)"]
    RD -->|no| H{"GET / POST / DELETE / other"}
    H -->|GET| SF["StaticFileHandler"]
    H -->|POST| UH["UploadHandler"]
    H -->|DELETE| DH["DeleteHandler"]
    H -->|other| S405
    SF --> ST{"status < 400?"}
    UH --> ST
    DH --> ST
    ST -->|yes| OUT["response returned"]
    ST -->|no| RB["buildErrorResponse(status); 405 adds Allow"]
    S405 --> RB
    RDR --> OUT
    RB --> OUT
```

- **Location matching** (`ServerConfig::matchLocation`): the request path
  (query stripped) is compared with each location path; the longest matching
  prefix wins with a boundary check (`/` boundary or trailing-slash prefix, a
  trailing-slash location also matches the bare directory path). No match →
  `404`.
- **Effective body limit**: the location's own `client_max_body_size` if the
  directive was set there, otherwise the server's limit. The parser already
  enforces the server limit while reading; the router enforces the location
  limit on the parsed body (before method checks): over the limit → `413`.
- **Methods**: `GET`, `HEAD`, `POST`, `DELETE` are known; anything else → `501`
  before location matching. A known method not in the location's `method`
  list → `405` with `Allow` (built from the list). `UPDATE` is accepted by the
  configuration grammar but has no handler (falls to `405` if listed, or
  `501` before matching otherwise).
- **Redirects**: `return [code] target`; default code 302; the response is
  built by `ResponseBuilder::buildRedirect` (status + `Location`, no body, no
  URL validation beyond the config parser).
- **Headers on errors**: a configured `error_page` file is served through
  `ResponseBuilder::buildFromFile` with the original status; if the file is
  missing the built-in page for the status is generated; `Date` and
  `Server: webserv` are added by `ResponseBuilder` (not by the 204 delete).

#### StaticFileHandler

```mermaid
flowchart TD
    G["handle(request, config)"] --> RP["resolvePath(uri, config)"]
    RP -->|empty| E400["400 Bad Request"]
    RP --> T{"getTypePath(path)"}
    T -->|file| TR{"uri ends with /?"}
    TR -->|yes| E404a["404 Not Found"]
    TR -->|no| RD{"readable?"}
    RD -->|no| E403a["403 Forbidden"]
    RD -->|yes| OK1["200 buildFromFile (MIME by extension)"]
    T -->|directory| SL{"uri ends with /?"}
    SL -->|no| R301["301 redirect to uri + /"]
    SL -->|yes| IDX{"index file exists?"}
    IDX -->|yes| OK2["200 serve index"]
    IDX -->|no| AI{"autoindex on?"}
    AI -->|yes| LST["200 HTML listing (sorted, escaped, encoded)"] --> OK3["200"]
    AI -->|no| E404b["404 Not Found"]
    T -->|missing| E404c["404 Not Found"]
    T -->|other| E403b["403 Forbidden"]
```

- `resolvePath` requires the location path prefix, strips a trailing slash
  from the location path, rejects any `..` path segment, joins the remaining
  suffix to the location `root_`. Relative roots are resolved against the
  server's working directory at runtime.
- Directory listing: `opendir`/`readdir`, names sorted, links percent-encoded
  and HTML-escaped, directories get a trailing `/`, a `../` link is added
  unless at `/`; listings are built by `ResponseBuilder::buildHtmlResponse`.
- MIME types by extension: html/htm, css, js, txt, png, jpg/jpeg, gif, svg,
  json; anything else is `application/octet-stream`.

#### UploadHandler and DeleteHandler

- **UploadHandler::handle** (`POST`): requires `upload_dir` in the location
  (otherwise `403`); extracts the filename from the URI suffix below the
  location path (if the URI is the location root, the location's last segment
  is used); rejects unsafe names (`isSafeFilename`: non-empty, at most 255
  bytes, not `.`/`..`, no control chars, `/`, `\`, `%`) → `400`; store must be
  a directory (`500` otherwise) and writable (`403`); target must not be a
  directory (`403`); writes the body (`ofstream` binary) → on failure `500`;
  answers `201` with an HTML body and `Location: <original path>`.
- **DeleteHandler::handle** (`DELETE`): resolves the URI under the location
  root with `StaticFileHandler::resolvePath` (unresolvable → `400`); missing →
  `404`; directory → `403`; not writable → `403`; `unlink` errors map `ENOENT`
  → `404`, `EACCES`/`EPERM` → `403`, other → `500`; success → `204` (no body,
  no default headers).

### 6.7 CGI (CgiHandler and CgiPipeEventHandler)

```mermaid
sequenceDiagram
    participant N as Connection
    participant G as CgiHandler
    participant R as Reactor
    participant K as CGI child process
    N->>G: new CgiHandler(reactor, this), then start(request, location, host, listener_port)
    G->>G: findScript: match extension, split script URI / suffix, resolve absolute script + interpreter
    G->>G: pipe() twice, buildEnv(), fork()
    G->>K: child: dup2(stdin/stdout), close pipe fds, chdir(script dir), execve(interpreter, [interpreter, script basename], envp)
    G->>R: registerOwnedHandler(stdout read end, READ)
    alt input body non-empty
        G->>R: registerOwnedHandler(stdin write end, WRITE)
    else empty body
        G->>K: close stdin write end (EOF immediately)
    end
    G->>G: start_time_ = last_progress_ = now, returns true
    loop while CGI pending (event driven)
        R->>G: writeChildInput() on EPOLLOUT: write() from input_offset_, close stdin at end
        R->>G: readChildOutput() on EPOLLIN: read 64 KiB, append to output_buffer_, update progress
        Note over G,R: readiness events only, no blocking read/write
    end
    R->>G: read() returns 0 (stdout EOF)
    G->>G: closeOutput(), checkChild(), finish() when child exited
    G->>N: onCgiComplete(this, output, gateway_error flag)
    N->>N: parseOutput -> Status/headers/body, server Content-Length, or 502
```

**Starting a CGI program** (`CgiHandler::start` → `execute`, in
`src/cgi/CgiHandler.cpp`):

1. `findScript` looks for a configured extension in the request path, taking
   the earliest extension boundary that ends the path or is followed by `/`
   (so `/x/youpi.bla/more` matches `.bla`). It splits the script URI (up to
   the extension) from the suffix.
2. The script path is resolved under the location root with
   `StaticFileHandler::resolvePath` and converted to an absolute path
   (`absolutePath`, cwd prefix when relative). The interpreter path from
   `cgi_pass` is also made absolute. Empty script path → `502`.
3. Two `pipe()` calls; `fork()`. In the child: `dup2` stdin/stdout pipe ends;
   close the four pipe fds; `chdir` to the script's directory (the subject's
   "correct directory for relative path file access"); build argv
   (`[interpreter, script basename]`) and envp (`toCharArray`); `execve`;
   `_exit(127)` on failure. The parent closes the child ends.
4. Parent sets the stdout read end non-blocking and registers it on the
   reactor for `READ`; sets the stdin write end non-blocking and registers it
   for `WRITE` only when the request has a body (otherwise closes stdin so
   the child reads EOF at once). It records `start_time_`, `last_progress_`
   and `next_check_time_`.
5. On any failure before the child runs (pipe/fork/fcntl), the handler answers
   `502` and cleans up (`fail(502, "Bad Gateway")`).

**Environment variables** (`buildEnv`):

| Variable | Value |
|---|---|
| `REQUEST_METHOD` | request method |
| `QUERY_STRING` | text after `?` in the URI (or empty) |
| `SERVER_PROTOCOL` | request version (`HTTP/1.1`) |
| `SERVER_SOFTWARE` | `webserv/1.0` |
| `GATEWAY_INTERFACE` | `CGI/1.1` |
| `PATH_INFO` | request path without query (see note) |
| `PATH_TRANSLATED` | absolute script filename |
| `SCRIPT_NAME` | empty (see note) |
| `SCRIPT_FILENAME` | absolute script filename |
| `SERVER_NAME` | host part of the `Host` header (IPv6 brackets handled), else `localhost` |
| `SERVER_PORT` | port from `Host`, else the listener port |
| `CONTENT_TYPE` | request `Content-Type` header when present |
| `CONTENT_LENGTH` | body size in bytes (always set, `0` if no body) |
| `HTTP_*` | every other request header: `-` becomes `_`, name upper-cased |

Note on `PATH_INFO`/`SCRIPT_NAME`: the official `cgi_tester` validates that
`SERVER_PROTOCOL` is set, that `PATH_INFO` is non-empty, and that
`SCRIPT_NAME` is not a conflicting value; the server therefore sends
`PATH_INFO` as the request path and an empty `SCRIPT_NAME`, matching the
tester while still passing every other standard variable.

**Non-blocking I/O and lifecycle**:

- `CgiPipeEventHandler` is created per pipe end: `READ` on stdout triggers
  `readChildOutput`; `WRITE` on stdin triggers `writeChildInput`; a read event
  on the input handler closes the input (peer closed/error).
- `writeChildInput` writes from `input_offset_` with a 4 MiB compaction step
  and closes stdin once the body is completely written — that close is the
  EOF signal for the CGI. If the write fails (`<= 0`), input is closed.
- `readChildOutput` reads up to 64 KiB per event, appends to `output_buffer_`
  and bumps `last_progress_`. On `read() == 0` (EOF): close stdout, check the
  child, and if it has already exited call `finish()`; otherwise the timeout
  sweep will finish when the child is reaped. A read error sets
  `gateway_error_`.
- **Timeouts and caps** are checked from the reactor's per-second sweep
  (`isTimedOut` → `handleTimeout`):
  - 30 s without progress (`last_progress_`) → `timed_out_ = true`;
  - 60 s total from `start_time_` → `timed_out_ = true`;
  - output becomes larger than 128 MiB in `readChildOutput` →
    `gateway_error_ = true`.
  In both cases the child is `SIGKILL`ed and reaped (`stopChild`), both pipes
  are closed, and `finish()` answers.
- `checkChild` reaps with `waitpid(pid_, &status, WNOHANG)` (retrying on
  `EINTR`, treating `ECHILD` as exited). `~CgiHandler` kills and waits if a
  child is still running, so closing a client connection during a CGI kills
  it cleanly.
- **`finish()` and output contract** (`parseOutput`): the collected stdout is
  split at `\r\n\r\n`; empty output, non-zero exit (or signal), a read error,
  or malformed header lines → `502 Bad Gateway`. Headers are copied to the
  `HttpResponse`; `Status: NNN reason` sets the status (default `200 OK`);
  the CGI's `Content-Length` is dropped so the server frames the body itself;
  the body is everything after the blank line. Timeout → `504 Gateway
  Timeout`. The result is returned through `ICgiResponseSink::onCgiComplete`
  to the `Connection`, which adds `Connection: keep-alive|close`, suppresses
  the body for HEAD, and queues it.
- **Isolation**: the listening socket, epoll fd and accepted client fds are
  created `FD_CLOEXEC`; the CGI child inherits only its stdin/stdout pipes and
  stderr (the server log). The child runs in the script directory.

### 6.8 HttpResponse — serialization and framing

- Fields: `status_code_`, `status_message_`, `headers_` (map), `body_`,
  `suppress_body_`, mutable `serialized_response_` cache.
- `setHeader` replaces an existing header case-insensitively; `setStatus`,
  `setBody`, `setSuppressBody` clear the cache.
- `toString()` builds:
  1. `HTTP/1.1 <code> <reason>\r\n` (reason omitted if empty);
  2. headers sorted by lower-case name; `Content-Length` is written first and
     computed from `body_.size()` (or an explicit header value when the body
     is empty);
  3. header names/values containing `\r` or `\n` are skipped (header
     injection protection);
  4. a blank line, then the body unless the response is 1xx, `204`, `304`, or
     `suppress_body_` is set (HEAD). `204`/`304`/1xx get no `Content-Length`
     from the body; 1xx/204 have no body.
- Result bytes for `GET /` with a small file:

```
HTTP/1.1 200 OK\r\n
Content-Length: 11\r\n
Connection: keep-alive\r\n
Content-Type: text/plain\r\n
Date: Sat, 19 Dec 2026 15:58:24 GMT\r\n
Server: webserv\r\n
\r\n
hello world
```

- `Connection` is always set last by `Connection::sendResponse`, overriding
  anything a handler or CGI wrote.

### 6.9 Logger

- Header-only API `Logger::debug/info/warning/error/log`, implemented in
  `src/logger/Logger.cpp`.
- Format: `[LEVEL] message\n` on stderr; ANSI colour only when stderr is a
  TTY. Threshold from `WEBSERV_LOG_LEVEL` (`DEBUG`, `INFO` default, `WARNING`,
  `ERROR`, `OFF`), read once.
- Usage: `[INFO] listening on host:port` per acceptor; `[DEBUG] peer "METHOD
  target VERSION" status body-size` per response; `[ERROR]` for startup,
  socket, epoll, fcntl, accept and CGI failures. No other file writes to
  `std::cerr` or `std::cout`.

## 7. Numbers and limits

| Thing | Value | Where |
|---|---|---|
| Read chunk per event | 64 KiB | `Connection::handleReadEvent` |
| Write buffer compaction | 4 MiB sent before front erase | `Connection::handleWriteEvent` |
| Request header block limit | 8 KiB → `400` | `HttpRequestParser::MAX_HEADER_BYTES` |
| Default body limit | 1 MiB; config bytes or `Nm` | `ServerConfig` / `LocationConfig` |
| Idle keep-alive timeout | 30 s | `ServerConfig::idle_timeout_` |
| Header completion deadline | 10 s from first buffered byte | `ServerConfig::header_timeout_` |
| CGI inactivity timeout | 30 s → `504` | `CGI_TIMEOUT_SECONDS` |
| CGI total runtime cap | 60 s → `504` | `CGI_MAX_SECONDS` |
| CGI stdout cap | 128 MiB → `502` | `CGI_MAX_OUTPUT_BYTES` |
| epoll wait timeout | 1000 ms (timeout sweep tick) | `Reactor::waitForEvents` |
| Events per wait | 10 | `Reactor::MAX_EVENTS` |
| Spare descriptor | 1 (`/dev/null`), used on `EMFILE` | `Acceptor` |
| Upload filename | max 255 bytes, single safe segment | `MAX_FILENAME_LENGTH` |

## 8. Status codes the server produces

| Code | When |
|---|---|
| `200` | static file, index, autoindex listing, CGI success |
| `201` | `POST` upload stored (`Location` header) |
| `204` | `DELETE` removed a file (no body; no default headers) |
| `301` | directory requested without trailing slash |
| `302` / configured `3xx` | `return [code] target` (default 302) |
| `400` | malformed request line/headers, missing `Host` in HTTP/1.1, bad `Content-Length`/chunk syntax, headers > 8 KiB, unsafe upload name/unresolvable delete path |
| `403` | filesystem permission denied, directory delete, POST without `upload_dir` or write denied, target upload path is a directory |
| `404` | no matching location, missing file, directory without index and `autoindex off`, missing delete target |
| `405` | known method not in the location's `method` list (with `Allow`) |
| `413` | body over the server limit while parsing, or over the location limit |
| `500` | internal root cause (unreadable directory, invalid `return` parse, upload store not a directory, write failure) |
| `501` | method other than `GET`/`HEAD`/`POST`/`DELETE` |
| `502` | CGI start failure, non-zero exit/signal, empty or malformed CGI output, output > 128 MiB |
| `504` | CGI inactivity > 30 s or total runtime > 60 s |

## 9. Design decisions (and how to defend them)

1. **Single process, single thread, one epoll loop.** No locks or races; all
   state lives in the loop's objects. `fork` is used only for CGI (subject
   rule); the parent never blocks on the child.
2. **Level-triggered epoll, one read/write per event.** Simpler than
   edge-triggered (no drain bookkeeping). A readiness event means data or
   buffer space is available, which is why the return value alone (without
   `errno`) is enough and complies with the subject's no-`errno`-after-I/O
   rule.
3. **No `errno` after `read`/`recv`/`write`/`send`.** `errno` is inspected only
   for `waitpid`, `accept`, epoll, `fcntl`, `unlink`, `readdir` and
   `getaddrinfo`. Retryable conditions simply return to the loop.
4. **Offsets and buffer release instead of repeated front erases.**
   `out_sent_` + 4 MiB compaction + `swap()` keeps CPU linear and memory
   flat; a naive `erase(0, n)` per send is quadratic on a 100 MB response.
5. **Incremental parser feeding (`fed_`).** Only new bytes enter the parser, so
   large bodies are O(n); the parser stores only unconsumed bytes.
6. **Explicit keep-alive and framing.** Accurate `Content-Length` and
   `Connection` on every response; close only after the queue flushes;
   pipelining drains in order. This keeps browsers, `curl` and the tester in
   sync.
7. **Bounded resources everywhere.** Header deadline (slow-loris), idle
   timeout, body limits, CGI timeout/output caps, EMFILE log throttle,
   `FD_CLOEXEC`, no unbounded buffers.
8. **CGI on the same reactor.** Both pipe directions are non-blocking reactor
   handlers; child killed/reaped on timeout, cap, disconnect or destructor.
9. **Error pages that work with any root.** Configured `error_page` is read
   directly; otherwise `www/error_pages/<code>.html` (if present relative to
   cwd) or an inline generated page. Cat images load when root is `www/`.
10. **Logging policy.** Startup INFO, failures ERROR, access lines DEBUG
    behind `WEBSERV_LOG_LEVEL`; default output stays quiet under load tests.

## 10. Testing story (what was run and how to repeat it)

- **Unit tests** (`make test-run`, 271 tests, 27 suites): lexer/config parser,
  config structs, request parser (incremental, chunked, limits),
  `HttpRequest`/`HttpResponse`/`ResponseBuilder`, `matchLocation`,
  `StaticFileHandler` paths, all handlers, `Router` (statuses, limits,
  redirects, 501), `Reactor` (registration, retirement, timeouts), `Acceptor`
  (including EMFILE drop), `Connection` (pipelining, keep-alive, deadlines,
  HEAD suppression, access-log fields), `CgiHandler` (env, path/chdir, output
  parsing, inactivity timeout, total-runtime cap).
- **Stress suite** (`make test-stress`, 32 checks): pipelining/close/HTTP 1.0,
  512 fuzz payloads, 200 slow-loris peers, fd exhaustion under `ulimit -n 64`
  (no log storm, no busy loop), stdlib keep-alive load, `hey` load (20 000
  requests at c=50), mixed static/upload/delete/CGI session (also the
  valgrind driver).
- **42 tester** (`config/tester.conf` + `fixtures/tester/` + `cgi_tester` at
  repo root): GET/HEAD/POST/404/autoindex/100 MB CGI posts/special headers/
  `/post_body` limits/worker stress. All PASS, exit 0. It requires `HEAD /`
  to be `405` when `/` is configured `GET` only.
- **Valgrind** (`valgrind --leak-check=full --show-leak-kinds=all
  --track-origins=yes ./webserv config/default.conf`; then
  `python3 scripts/stress/mixed_session.py 8000`; stop the process and read
  the summary): 0 errors, 0 definitely/indirectly lost; 5 616 bytes possibly
  lost is the dynamic linker's own `_dlfo_mappings_segment_allocate`; "still
  reachable" appears because SIGTERM skips destructors (no graceful shutdown
  handler).
- **Load/memory**: `hey -z 8s -c 50` → 268 695/268 695 `200`s, RSS 5.7 MB
  before and after, fd count unchanged at 6. 20 concurrent 100 MB CGI posts:
  83 s, ~3.9 GB peak, RSS back to a few MB.

## 11. Mapping to the evaluation checklist

`EVALUATION.md` gives the exact commands and expected output for each item
below.

| Evaluation item | Where to show it |
|---|---|
| README first line, Description, Instructions, Resources + AI | `README.md` |
| `poll()` equivalent in main loop, read+write | `Reactor::run`, `waitForEvents`, `dispatch`; `EventType` READ/WRITE |
| I/O only on readiness | `Connection::handleReadEvent`/`handleWriteEvent`, `CgiPipeEventHandler` |
| recv/send return values 0 and -1 handled | `Connection::handleReadEvent`/`handleWriteEvent` (`<= 0`); `CgiHandler::readChildOutput`/`writeChildInput` |
| no `errno` after read/write | `grep -rn errno src/` → only `waitpid`, `accept`, epoll, `fcntl`, `unlink`, `readdir`, `getaddrinfo` |
| compiles without relinking | run `make` twice; second says nothing to be done; `make re` works |
| status codes | §8 table; `ResponseBuilder::statusReason`/`statusDetail` |
| multiple interfaces/ports | `config/multi_servers.conf`: `www/` on `127.0.0.1:8080`, `www/site1/` on `127.0.0.1:8081`, `www/site2/` on `127.0.0.2:8081` |
| default error page | `config/default.conf` `error_page 404 www/error_pages/404.html` |
| body limit | `curl -X POST --data ...` against `/post_body` (limit 100) in `config/default.conf` or `config/tester.conf` → `413` |
| routes to different directories | `root` inside a `location` |
| default file for directory | `index`; `GET /pages/` serves `www/pages/index.html` |
| accepted methods per route | `method GET POST DELETE`; `DELETE /upload/<file>` `204` vs `DELETE /gallery/notes.txt` `405` + `Allow: GET` |
| GET/POST/DELETE, upload/retrieve | `config/default.conf` + `/upload/...` |
| browser: static site, wrong URL, list dir, redirect | `/`, `/nope`, `/gallery/`, `/go` |
| duplicate listen → error | `config/duplicate_listen.conf`: two blocks on one port → `[ERROR] bind: ...`, exit 1 |
| CGI: GET/POST, cwd, errors, infinite loop | `cgi-bin/relative.sh`, `echo.sh`, `request_info.sh`; error → `502`; silent loop → `504` at 30 s; flood → `502` at 128 MiB |
| siege/stress, availability, memory | `make test-stress`, `scripts/stress/load*.py`; numbers in §10 |

## 12. Likely questions and suggested answers

- **Why epoll instead of poll/select?** It scales with readiness rather than
  descriptor count, returns ready fds in one call, and supports per-fd
  mixed read/write interest (sockets and CGI pipes).
- **Level-triggered vs edge-triggered?** Level-triggered reports a descriptor
  as ready while any data/space remains; we do one non-blocking operation per
  event and rely on the next readiness event for the rest.
- **How do you handle partial reads/writes?** Non-blocking fds, buffers,
  offsets (`fed_`, `out_sent_`), `EPOLLOUT` armed only while `out_buffer_` has
  queued bytes (`queueOutput` → `updateEvents(READ_WRITE)`).
- **A client closes while output is queued?** `recv` returning 0 sets
  `close_after_flush_` so the queue is flushed first when possible; a `send`
  failure closes immediately; buffers are released either way.
- **How does pipelining work in one read?** `processRequest` loops over every
  complete request in `in_buffer_`, consuming `consumed()` bytes and
  re-feeding the remainder; it stops on `Connection: close`, a parser error,
  or a pending CGI and resumes after the write flush.
- **Where is keep-alive decided?** `shouldKeepAlive`: HTTP/1.1 keeps unless
  `Connection: close`, HTTP/1.0 closes unless `Connection: keep-alive`;
  `sendResponse` echoes the matching `Connection` header.
- **Slow-loris?** `header_deadline_` = first buffered byte + 10 s, cleared by
  `headersComplete()`, checked in the reactor sweep; idle keep-alive 30 s.
- **What happens at `EMFILE`?** Spare `/dev/null` fd; on `EMFILE`/`ENFILE`
  close it, accept and close one pending client to drain the backlog, reopen
  the spare, log at most once per second — no spin, no log storm.
- **Why no `errno` after read/write?** Subject rule; with level-triggered
  epoll the return value (`>0`, `0`, `<0`) is enough. `errno` stays for
  syscalls where it is allowed.
- **How does the parser avoid quadratic behavior on 100 MB bodies?** Fed only
  new bytes (`fed_`); its own buffer drops consumed bytes each feed;
  `appendBody` appends chunked data directly.
- **Why is `SCRIPT_NAME` empty and `PATH_INFO` the request path?** The
  official `cgi_tester` rejects a conflicting `SCRIPT_NAME` and requires a
  valid `PATH_INFO`/`SERVER_PROTOCOL`; every other standard variable is
  provided normally.
- **How is CGI prevented from blocking the server?** Both pipes are
  non-blocking reactor handlers; stdin is written with an offset and closed
  for EOF; stdout is read on readiness; 30 s inactivity / 60 s total / 128 MiB
  caps kill and reap a misbehaving child.
- **How do you avoid zombies?** `waitpid(..., WNOHANG)` from the timeout sweep
  and after stdout EOF; `~CgiHandler` kills and waits for any remaining child.
- **How do you prevent traversal?** Config paths and request paths with `..`
  are rejected; `resolvePath` prefix-checks; upload filenames must be a single
  safe segment (rejecting `/`, `\`, `%`, control chars, `.`/`..`).
- **Why does `curl -I /` return 405?** `/` is configured `GET` only and the
  42 tester expects HEAD to be refused with `405` (no body) there; when a
  response is produced for a HEAD request anyway, the body is suppressed and
  `Content-Length` still describes the entity.
- **Why 501 for unknown methods?** "Not implemented by this server"; a known
  method excluded by a location's `method` list is `405` + `Allow`.
- **Two server blocks on one port?** No virtual hosts are implemented, so the
  second bind fails, the error is logged, and the process exits 1 (same for a
  second `webserv` on that port).
- **Any memory leaks?** Valgrind over the mixed session: 0 errors, 0
  definitely/indirectly lost. 5.6 KB "possibly lost" is inside the dynamic
  linker's `_dlfo_mappings_segment_allocate`; "still reachable" is due to
  signal termination without a graceful shutdown handler.
- **How big is the test suite?** 271 GoogleTest cases, 7 stress scripts
  (32 live assertions), the 42 tester run, and a valgrind run.

## 13. Live-modification rehearsal (defense exercise)

Practise these with the editor open; each is a few lines and quick to verify.
After changing a configuration, restart the server (Ctrl+C, run again) unless
noted.

1. **Add a redirect route.** Append to `config/default.conf`:
   ```
   location /docs {
       method GET;
       return 301 /pages/about.html;
   }
   ```
   `curl -i http://127.0.0.1:8000/docs` → `301`, `Location: /pages/about.html`.
2. **Change the 404 page.** Edit `www/error_pages/404.html`, restart, request
   `/missing` → the new text appears with status `404`.
3. **Shrink the body limit.** Set `client_max_body_size 1;` in a location,
   restart, `curl -X POST --data 'abc' ...` → `413`.
4. **Allow/deny a method.** `DELETE /upload/note.txt` → `204` (`/upload`
   allows DELETE, root `www/uploads`), while `DELETE /gallery/notes.txt` →
   `405` (`/gallery` allows GET only). Add `DELETE` to `/gallery`'s `method`
   line, restart, and `DELETE /gallery/notes.txt` now removes
   `www/gallery/notes.txt` → `204` (copy it back afterwards).
5. **Add a MIME type.** In `ResponseBuilder::contentTypeForPath` add `.webp` →
   `image/webp`, `make -s re`, serve a `.webp` file, check `Content-Type`.
6. **Change the default index.** Add a location to `config/default.conf`:
   ```
   location /pages {
       method GET;
       root www/pages;
       index about.html;
   }
   ```
   Restart; `GET /pages/` serves `www/pages/about.html`.
7. **Add a second site on another port.** Copy the server block, change
   `listen 8001;` and `root www/gallery;`, restart, load both ports.
8. **Change the header deadline.** In `src/config/ServerConfig.cpp` change
   `header_timeout_(10)` to `2`, rebuild, send a partial request
   `GET / HTTP/1.1\r\nHost: x\r\n` and wait → connection closes after ~2 s.
9. **Change a status text.** Change the 404 string in
   `ResponseBuilder::statusDetail`, rebuild, request `/missing`, inspect the
   page body.
10. **Add a custom error page.** Add `error_page 403 www/error_pages/404.html;`
    to a server block and trigger a `403` (e.g., unreadable file) → the
    configured page is returned with status `403`.

Always state what you will change and where, the expected effect, run the
`curl -i` check, and if it fails say how you would debug it (log line, unit
test, `valgrind`/stress).

## 14. Known limitations (say these honestly if asked)

- Linux only: the event loop uses `epoll` (no kqueue port).
- IPv4 listeners only (`getaddrinfo` hints `AF_INET`); the Host parser still
  accepts bracketed IPv6 for `SERVER_NAME`/`SERVER_PORT`.
- No virtual hosts: duplicate `listen` addresses are an error; `server_name`
  is parsed and stored but not used for routing.
- No graceful SIGINT/SIGTERM handler: Ctrl+C terminates immediately and
  destructors do not run (valgrind "still reachable" on signal termination).
- Static files, config reading, upload writing and directory listings use
  synchronous file I/O (allowed for regular files by the subject).
- CGI responses are buffered before sending (not streamed), bounded by the
  128 MiB cap and timeouts; chunked response encoding and request/CGI trailers
  are not implemented (chunked request with trailers is `400`).
- No TLS, HTTP/2, range requests, compression, or `POST` bodies to static
  routes (POST goes to upload or CGI only).
- `HEAD` is never listed in a location's `method` list (grammar allows only
  GET/POST/DELETE); responses to HEAD carry headers only and the default test
  configuration answers `405` for HEAD, matching the official tester.
- One `epoll_wait` batch handles at most 10 events; level-triggered epoll
  delivers the rest on the next loop pass.
- Unknown HTTP methods (such as `UPDATE`, `PUT` or `PATCH`) are rejected by the
  `method` directive and answered `501` when sent on the wire.
- `204` from DELETE is built without `Date`/`Server` headers (status line and
  `Connection` only).
- Access logs are opt-in at DEBUG level to keep load tests quiet.

## 15. Glossary

- **Keep-alive**: reusing one TCP connection for several requests.
- **Pipelining**: sending multiple requests before reading the first response;
  responses must stay in order.
- **Chunked transfer encoding**: body framed as `<hex-size>\r\n<data>\r\n`
  chunks ending with `0\r\n\r\n`; decoded before handlers see it.
- **CGI**: a program executed per request; request body on stdin, headers on
  stdout with an optional `Status:` line.
- **Level-triggered epoll**: `epoll_wait` keeps reporting a ready fd until
  data/space is consumed.
- **FD_CLOEXEC**: close the descriptor on `execve`; keeps the listening
  socket, epoll fd and client fds out of CGI children.
- **EMFILE**: `accept` fails because the process has no free descriptors.
- **Slow-loris**: a client that sends headers very slowly to hold connections.
- **Zombie**: an exited child not yet reaped by `waitpid`.
