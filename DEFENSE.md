# webserv — defense and explanation guide

Companion to `README.md` for the 42 defense: what the project is, how the code
works, what to show, how to answer likely questions, and how to practise the
live-modification step. Keep `config/default.conf` open in your editor, the
server running in one terminal, and `curl` / a browser ready in another.

## 1. The 30-second pitch

> webserv is an HTTP/1.1 server written from scratch in C++98. A single process
> runs one `epoll` loop; every listening socket, client socket and CGI pipe is
> a non-blocking descriptor registered on that loop. Requests are parsed
> incrementally, routed by longest location prefix, answered by one handler
> (static file, upload, delete, redirect or CGI), and responses are framed
> with `Content-Length` and queued through a write buffer. Nothing blocks the
> loop: slow clients hit a header deadline, idle clients are closed, CGI
> programs run asynchronously on pipes in the same loop and are killed on
> timeouts or when their output exceeds a cap.

## 2. Quick commands

```sh
make -s re                                   # build (C++98, -Wall -Wextra -Werror)
./webserv config/default.conf               # listens on localhost:8000
make test-run                               # 271 GoogleTest unit tests
make test-stress                            # live scenarios (pipelining, fuzz, slow-loris, ...)
WEBSERV_LOG_LEVEL=DEBUG ./webserv config/default.conf   # startup + access logs
```

## 3. Repository map

```
src/main.cpp                 entry point: config file -> Server::init/run
src/lexer/Lexer.cpp          tokenizes the configuration file
src/parser/config/           ConfigParser: directives, duplicates, defaults
src/config/                  ServerConfig, LocationConfig, FileConfig helpers
src/server/Server.cpp        creates one Acceptor per listen address
src/server/Acceptor.cpp      accepts clients, EMFILE handling, logs listening
src/server/Reactor.cpp       the single epoll loop and timeout sweep
src/server/Connection.cpp    per-client read/write buffers, HTTP logic, CGI hook
src/parser/request/          incremental HTTP request parser (incl. chunked)
src/server/Router.cpp        location match, methods, body limit, dispatch
src/server/StaticFileHandler.cpp / UploadHandler.cpp / DeleteHandler.cpp
src/http/request|response/   HttpRequest, HttpResponse, ResponseBuilder
src/cgi/CgiHandler.cpp       CGI fork/exec, pipes, env, output parsing, caps
src/cgi/CgiPipeEventHandler.cpp   reactor callbacks for the two CGI pipes
src/logger/Logger.cpp        level-filtered stderr logging
test/unit/                   GoogleTest suite mirroring src/
scripts/stress/              reproducible live stress scenarios
config/                      example configurations and grammar_spec.md
cgi-bin/                     sample CGI scripts
fixtures/tester/             YoupiBanane tree for the 42 tester
```

## 4. The big picture

```
             main()
               │  parse config file (Lexer -> ConfigParser)
               ▼
           Server(s) ── init(): one Acceptor per listen host:port
               │
               ▼
           Reactor::run()  ── epoll_wait(…, 1000ms) ──┐
               ▲                                      │ ready fds
               │ register / update / unregister       ▼
   Acceptor ────┘                              dispatch(EPOLLIN/OUT/HUP/ERR)
     │ accept() new fd                               │
     │ registerOwnedHandler(Connection, READ)        │
     ▼                                                ▼
  Connection ◄───────────────────────────── handleReadEvent / handleWriteEvent
     │ recv→ in_buffer_ → HttpRequestParser.feed(new bytes)
     │ processRequest(): while complete && keep-alive && !CGI pending
     │   Router::route → handler → HttpResponse
     │ sendResponse(): set Connection, queueOutput(serialized)
     │ EPOLLOUT: send from out_sent_; flush → close or next pipelined request
     │
     └─ CGI: fork/dup2/execve, two pipes registered on the same Reactor
```

## 5. Life of a request (the timeline to tell)

1. **`Reactor::run`** calls `epoll_wait` with a 1 s timeout (so timeouts are
   swept at least once per second), then `dispatch` calls each handler whose
   fd is ready: `EPOLLIN` → `handleReadEvent`, `EPOLLOUT` → `handleWriteEvent`,
   `EPOLLHUP`/`EPOLLERR` → read/close.
2. **`Acceptor::handleReadEvent`** loops `accept()` (non-blocking, `FD_CLOEXEC`,
   `O_NONBLOCK`) until `EAGAIN`, creates an owned `Connection` and registers
   it for `READ`. On `EMFILE`/`ENFILE` it spends the reserved spare fd to
   accept and drop one pending client, re-opens the spare, and logs at most
   once per second instead of spinning.
3. **`Connection::handleReadEvent`** `recv`s up to 64 KiB and feeds *only those
   new bytes* to the parser (`fed_` offset); `processRequest` runs unless a CGI
   is still running on this connection.
4. **`HttpRequestParser`** is a state machine (`REQUEST_LINE`, `HEADERS`,
   `BODY`, `DONE`, `ERROR`). It validates the request line, headers and `Host`
   for HTTP/1.1, `Content-Length` against the body limit (`413`), or decodes a
   chunked body as bytes arrive. Nothing is copied twice; the header block is
   capped at 8 KiB (`400`).
5. **`Connection::processRequest`** loops while a complete request is buffered,
   the response should not close, and no CGI is pending:
   - parser errors → `400`/`413`, connection closes after the response;
   - `keep_alive_ = shouldKeepAlive(request)` (HTTP/1.1 default keep unless
     `Connection: close`; HTTP/1.0 only if `keep-alive`);
   - if `Router::isCgiRequest` → start `CgiHandler`, pause the read loop
     (`cgi_pending_`), and resume when the CGI completes;
   - otherwise `Router::route` → `HttpResponse`, consume the request bytes,
     re-feed any pipelined remainder, queue the response.
6. **`Router::route`** order: unknown method → `501`; no matching location →
   `404`; body over the location/server limit → `413`; dispatch; any status
   `>= 400` is rebuilt through `ResponseBuilder` (custom `error_page` or the
   built-in page), with `Allow` added for `405`.
7. **Handlers**: `StaticFileHandler` (path resolution under the location root,
   no `..`, index or `autoindex` listing, MIME types), `UploadHandler` (`POST`
   body stored under `upload_dir`, `201` + `Location`), `DeleteHandler`
   (`204`, `404`, `403`), redirects via `return`.
8. **`sendResponse`** adds `Connection: keep-alive|close`, calls
   `HttpResponse::toString()` (sorted headers, `Content-Length`,
   `Date`/`Server`, no body for HEAD/1xx/204/304) and appends to `out_buffer_`,
   arming `EPOLLOUT` via `updateEvents(READ_WRITE)`.
9. **`handleWriteEvent`** sends with an offset (`out_sent_`), compacts only in
   4 MiB steps, releases the buffer when flushed, deletes the CGI handler and
   current response, then either closes (client asked, error, or peer EOF) or
   switches back to `READ` and processes buffered pipelined requests.
10. **Timeouts** are checked on every loop pass: idle 30 s from
    `last_activity_`, header completion 10 s from the first byte
    (`header_deadline_`), CGI 30 s without progress or 60 s total.

## 6. Components in depth

### Configuration (Lexer, ConfigParser, Server/LocationConfig)

- Syntax in `config/grammar_spec.md`: `server { ... }` blocks containing
  `listen`, `server_name`, `root` (mandatory), `index`,
  `client_max_body_size`, `error_page`, and `location PATH { ... }` blocks with
  `method`, `autoindex`, `root`, `index`, `client_max_body_size`, `upload_dir`,
  `return`, `error_page`, `cgi_pass`.
- `Lexer` produces tokens (WORD/NUMBER/PATH/URL/NUMBER braces/semicolon),
  ignores `#` comments, rejects unknown characters; `ConfigParser` enforces
  duplicates, value ranges, port 1–65535, status 100–511, no wildcards, no
  nested locations; unknown directives are errors.
- `client_max_body_size` takes bytes or a number with `m` suffix (1 MiB
  units). Defaults: 1 MiB body limit, `index.html`, `GET POST DELETE`
  methods, `localhost:80`, 30 s idle timeout, 10 s header timeout.
- A location without `root` inherits the server root. At runtime, a location
  body limit overrides the server limit when explicitly set.
- `listen [host:]port`: multiple server blocks on different addresses/ports
  work. The same `host:port` in two blocks (or a second `webserv` on the same
  port) fails to bind and the process exits 1 with `[ERROR] bind: ...`; no
  virtual hosts are implemented.
- On any configuration error `main` logs `[ERROR] ...` and exits 1.

### Reactor — the event loop

- One epoll instance (`epoll_create(1)` + `FD_CLOEXEC`), one `epoll_wait` per
  iteration with 1000 ms timeout; level-triggered events (`READ`, `WRITE`,
  `READ_WRITE`).
- `handlers_` maps fd → (handler pointer, event mask). `registerHandler` adds
  an external handler (the Acceptor is owned by `Server`),
  `registerOwnedHandler` adds a handler the reactor deletes
  (`Connection`, `CgiPipeEventHandler`). `unregisterHandler` removes the fd
  from epoll, moves an owned handler to `retired_`, and `reapRetired` deletes
  retired handlers at the top of the next loop iteration (never while it is
  still on the stack in `dispatch`).
- `updateEvents` uses `EPOLL_CTL_MOD`; a write queue switches a connection to
  `EPOLLIN|EPOLLOUT`, flushing returns it to `EPOLLIN`.
- `sweepTimeouts(now)` iterates registered handlers and calls
  `isTimedOut(now)` → `handleTimeout()` (connection or CGI cleanup).
- `dispatch` handles up to `MAX_EVENTS` (10) events per wait; level-triggered
  epoll reports the rest on the next call.
- No socket or pipe read/write happens outside a handler triggered by a ready
  event; regular file I/O (config, static files, uploads, error pages) is
  synchronous, as the subject allows.

### Connection — buffers, HTTP state, close semantics

- Fields: `in_buffer_` + `fed_` (bytes already given to the parser),
  `out_buffer_` + `out_sent_` + `out_view_`, parser, current response, optional
  `CgiHandler`, `listener_port_` (for `SERVER_PORT`), `last_activity_`,
  `header_deadline_`, `keep_alive_`, `close_after_flush_`, `cgi_pending_`,
  `cgi_suppress_body_`, log fields.
- **Incremental feed**: `handleReadEvent` appends to `in_buffer_` and calls
  `request_parser_.feed(&in_buffer_[fed_], new_bytes)`; after a request is
  consumed the parser is reset and any pipelined remainder re-fed.
- **Offsets instead of front erases**: `out_buffer_` sends from `out_sent_`
  and compacts in 4 MiB steps; whenever a buffer is no longer needed it is
  released with `std::string().swap(...)` (this is what keeps 100 MB uploads
  and long keep-alive load flat in memory).
- **Keep-alive** (`shouldKeepAlive`, file-static helper): HTTP/1.1 keeps the
  connection unless the `Connection` header contains `close` (case-insensitive
  token list); HTTP/1.0 closes unless it contains `keep-alive`. Every response
  echoes `Connection: keep-alive` or `Connection: close`; a closing response is
  sent first and the socket is closed when its last byte is flushed.
- **Pipelining**: `processRequest` drains all complete requests already
  buffered; a closing request (or parser error) drops the rest of the buffer.
- **HEAD**: `/` is configured `method GET` only, so `HEAD` answers `405` with
  the `Allow` header and no body (the 42 tester expects that status for HEAD on
  a GET-only location). If a routed response happens to be a HEAD request the
  body is suppressed while `Content-Length` still describes the entity.
- **Recv/send errors**: return value `<= 0` closes (or marks close after
  flushing pending output on EOF). `errno` is never inspected after
  `read`/`recv`/`write`/`send`. Level-triggered epoll guarantees the next
  readiness event on a retryable condition.
- **Logging**: every response calls `logAccess` → `Logger::debug(...)`
  (`[DEBUG] peer "METHOD target VERSION" status size`); the startup line is
  `[INFO] listening on host:port`.

### HttpRequestParser — incremental and bounded

- State machine; `feed` loops while state or cursor advances; consumed bytes
  are dropped from its own buffer at the end of each `feed`, so the request
  buffer stays small and 100 MB bodies do not re-copy the prefix.
- Request line must be exactly `METHOD SP target SP version`. HTTP/1.1 without
  a non-empty `Host` header is `400`.
- `Content-Length` digits are parsed with an overflow-safe limit check against
  the server's max body size → `413`. `Transfer-Encoding: chunked` is decoded
  incrementally (`unchunkBody`): hex size token (extensions after `;` allowed),
  data appended to the request body, final `0\r\n\r\n`. Oversized chunks or
  accumulated size → `413`. Bad syntax → `400`.
- Limits: header block 8192 bytes (`MAX_HEADER_BYTES`) → `400`; all errors
  put the parser in `ERROR` with a status; the connection answers and closes.
- `headersComplete()` is true once the blank line after headers was parsed;
  the connection clears the header deadline at that point.

### Router and handlers

- `matchLocation`: longest matching location prefix with a path boundary;
  a location ending in `/` also matches the bare directory path (then the
  static handler answers `301` to the slash form).
- Method check: configuration methods `GET`, `POST`, `DELETE` (parser also
  accepts the keyword `UPDATE`); `HEAD` and unknown methods are covered in the
  status map below.
- Body limit enforcement: parser enforces the server limit while reading;
  `Router::route` enforces the location-specific limit (when set) on the
  parsed body before dispatch → `413`.
- Dispatch: non-empty `return` → redirect (`302` default, `[code] target`);
  `GET` → `StaticFileHandler`; `POST` → `UploadHandler`; `DELETE` →
  `DeleteHandler`; anything else → `405`.
- `StaticFileHandler::resolvePath`: requires URI prefix match with the location
  path (trailing slash tolerated), rejects `..` segments, joins the suffix to
  the location root. Directory: redirects to trailing slash (`301`), then
  index files via `index` list; `autoindex on` renders a sorted HTML listing;
  otherwise `404`. Files: readable → `200` with MIME type (html, css, js, txt,
  png, jpg/jpeg, gif, svg, json, else `application/octet-stream`), unreadable →
  `403`.
- `UploadHandler`: `POST` requires `upload_dir`; filename is the URI suffix
  after the location prefix (validated: single segment, no traversal); writes
  the body, returns `201` with `Location`. No `upload_dir` in the location →
  `403`, store is not a directory → `500`, store not writable → `403`.
- `DeleteHandler`: resolves the URI under the location root with the same
  prefix rules as `StaticFileHandler` (no `upload_dir` needed); missing target
  → `404`, directory or unwritable path → `403`, `unlink` → `204`.
- `ResponseBuilder`: builds redirects and error responses. An `error_page`
  entry for the code serves the configured file inside `HttpResponse` with the
  original status; otherwise `defaultErrorBody` uses `www/error_pages/<code>.html`
  when present (relative to the server's working directory) or an inline page.
  `ResponseBuilder`-built responses (static files, redirects, uploads,
  errors) set `Date` and `Server: webserv`; `DeleteHandler`'s `204` is built
  directly and carries only the status line and `Connection` header.

### CGI (CgiHandler, CgiPipeEventHandler)

- **Dispatch**: `Router::isCgiRequest` requires a matching location, an allowed
  method, no `return`, and a URI containing a configured extension (the
  location's `cgi_pass .ext interpreter` map). The script URI is the prefix up
  to the extension end and the URI remainder after it is computed as the
  internal path info; in the environment the server follows the official
  `cgi_tester` convention described below.
- **Start**: resolve the script path under the location root to an absolute
  path (empty → `502`), resolve the interpreter to an absolute path too. Two
  `pipe()`s; `fork()`; child `dup2`s the ends onto stdin/stdout, closes the
  four pipe fds, `chdir`s to the script's directory (subject requirement for
  relative file access), and `execve(interpreter, [interpreter, script-basename], envp)`;
  `_exit(127)` on failure. Parent closes child ends, sets stdout read end
  non-blocking, registers both pipe fds on the reactor via
  `CgiPipeEventHandler` (stdout `READ`, stdin `WRITE` only when a body exists,
  otherwise stdin is closed at once so the CGI sees EOF); records start and
  progress timestamps.
- **Environment** (`buildEnv`): `REQUEST_METHOD`, `QUERY_STRING`,
  `SERVER_PROTOCOL`, `SERVER_SOFTWARE=webserv/1.0`, `GATEWAY_INTERFACE=CGI/1.1`,
  `PATH_INFO` (request path), `PATH_TRANSLATED` (script filename),
  `SCRIPT_NAME` (empty), `SCRIPT_FILENAME` (absolute), `SERVER_NAME`,
  `SERVER_PORT`, `CONTENT_LENGTH`, `CONTENT_TYPE` (when sent), and every other
  request header as `HTTP_<UPPER_NAME>`.
  Note: the official `cgi_tester` validates that `PATH_INFO` is the request
  path and `SCRIPT_NAME` is absent/empty and requires `SERVER_PROTOCOL`, so
  the server follows that convention.
- **Non-blocking I/O**: `writeChildInput` writes the buffered body with an
  offset (4 MiB compaction), closes stdin when done (`EOF`); `readChildOutput`
  reads 64 KiB chunks on readiness. The CGI body is never written/read outside
  reactor events.
- **Output parsing** (`CgiHandler::parseOutput`): splits at the first
  `\r\n\r\n`; each header line `Name: value` (malformed → `502`); `Status: NNN
  reason` sets the HTTP status (default `200 OK`); the CGI's `Content-Length`
  is dropped and the server adds its own; remaining headers are copied; body
  is everything after the blank line. Empty output → `502`.
- **Limits and reaping**: 30 s without progress (CGI_TIMEOUT_SECONDS) or 60 s
  total (CGI_MAX_SECONDS) → `504`; output beyond 128 MiB → `502`; on either
  the server `SIGKILL`s and reaps the child, closes both pipes and finishes.
  Normal termination is observed with `waitpid(..., WNOHANG)` from the timeout
  sweep and after stdout EOF; the child is always reaped (`~CgiHandler` kills
  any remaining child). Responses: `502` for exec failure/non-zero exit/empty
  or malformed output/oversized output, `504` for timeouts.
- **Isolation**: listening socket, epoll fd, accepted client fds and the
  CGI's own fds are created `FD_CLOEXEC`, so the exec'd program inherits only
  its stdin/stdout and stderr (the server log). Pipes are the only CGI
  descriptors.

### HttpResponse

- Stores status code/message, headers (case-insensitive replacement), body,
  optional `suppress_body_`. `toString()` sorts headers by lowercase name,
  writes the status line, adds `Content-Length` (from the body, unless a
  header existed and the body is empty), skips body for 1xx/204/304 and when
  suppressed (HEAD); headers containing CR/LF are dropped to prevent header
  injection; serialization is cached and cleared on mutation.

### Logger

- `Logger::debug/info/warning/error` write `[LEVEL] message` to stderr (with
  ANSI color only on a TTY). Threshold from `WEBSERV_LOG_LEVEL` (`DEBUG`,
  `INFO` default, `WARNING`, `ERROR`, `OFF`), cached on first use.
- Startup uses `INFO`; access logs use `DEBUG`; all failures use `ERROR`.
  Remaining `std::cerr` use is only inside `Logger.cpp`.

## 7. Numbers and limits

| Thing | Value | Where |
|---|---|---|
| Read chunk per event | 64 KiB | `Connection::handleReadEvent` |
| Write buffer compaction | 4 MiB sent before front erase | `Connection::handleWriteEvent` |
| Request header block limit | 8 KiB → `400` | `HttpRequestParser::MAX_HEADER_BYTES` |
| Default body limit | 1 MiB; config bytes or `Nm` | `ServerConfig` / `LocationConfig` |
| Idle keep-alive timeout | 30 s | `ServerConfig::idle_timeout_` |
| Header completion deadline | 10 s from first byte | `ServerConfig::header_timeout_` |
| CGI inactivity timeout | 30 s → `504` | `CGI_TIMEOUT_SECONDS` |
| CGI total runtime cap | 60 s → `504` | `CGI_MAX_SECONDS` |
| CGI stdout cap | 128 MiB → `502` | `CGI_MAX_OUTPUT_BYTES` |
| epoll wait timeout | 1000 ms (timeout sweep tick) | `Reactor::waitForEvents` |
| Events per wait | 10 | `Reactor::MAX_EVENTS` |
| Spare descriptor | 1 (`/dev/null`), used on `EMFILE` | `Acceptor` |

## 8. Status codes the server produces

| Code | When |
|---|---|
| `200` | static file, CGI success, index |
| `201` | `POST` upload stored (`Location` header) |
| `204` | `DELETE` removed file |
| `301` | directory requested without trailing slash |
| `302` / configured `3xx` | `return [code] target` (default 302) |
| `400` | malformed request line/headers, missing `Host` in HTTP/1.1, bad `Content-Length`/chunked syntax, headers > 8 KiB |
| `403` | filesystem permission denied, delete of a directory, upload target not writable |
| `404` | no matching location, missing file, directory without index and `autoindex off` |
| `405` | known method not in the location's `method` list (with `Allow`) |
| `413` | body over the server limit while parsing, or over the location limit |
| `500` | internal failure (e.g., malformed `return` value, unreadable directory listing) |
| `501` | request method is not `GET`/`HEAD`/`POST`/`DELETE` |
| `502` | CGI exec failure, exit status ≠ 0, empty or malformed CGI output, CGI output > 128 MiB |
| `504` | CGI inactivity > 30 s or total runtime > 60 s |

## 9. Design decisions (and how to defend them)

1. **Single process, single thread, one epoll loop.** No locks or races; all
   state lives on the stack/heap of the loop. `fork` is used only for CGI
   (subject rule); the parent never blocks.
2. **Level-triggered epoll, one read/write per event.** Simpler than
   edge-triggered (no draining loop bookkeeping); level-triggered readiness
   guarantees data or buffer space is available when the handler runs, which
   is why acting on the return value alone (without `errno`) is safe and
   conforms to the subject's no-`errno`-after-I/O rule.
3. **No `errno` after `read`/`recv`/`write`/`send`.** `errno` is used only for
   `waitpid`, `accept`, epoll, `fcntl`, `unlink`, `readdir` and `getaddrinfo`.
   EAGAIN/EINTR conditions on sockets/pipes are handled by returning to the
   loop and waiting for the next readiness event.
4. **Offsets and buffer release instead of repeated front erases.** A naive
   `erase(0, n)` per send is quadratic on a 100 MB response; `out_sent_` with
   periodic compaction and `swap()` release keeps CPU linear and memory flat
   (20 concurrent 100 MB CGI posts: 83 s, ~3.9 GB peak, RSS returns to a few
   MiB).
5. **Incremental parser feeding.** The connection tells the parser only the
   new bytes (`fed_`), so large bodies are O(n), not O(n²). The parser keeps
   only unconsumed bytes.
6. **Explicit keep-alive decision and framing.** Every response carries an
   accurate `Content-Length` and `Connection` header, and a closing connection
   is closed only after the queued bytes are flushed — pipelining and browsers
   stay in sync.
7. **Robustness by bounded resources.** Header deadline (slow-loris), idle
   timeout, body limits, CGI time/output caps, one-second log throttle on
   EMFILE, `FD_CLOEXEC` everywhere, no unbounded buffers; verified by stress
   scripts and valgrind.
8. **CGI integration on the same reactor.** Both pipe directions are
   non-blocking reactor handlers; the child is killed and reaped on timeout or
   when the connection closes; never a blocking read/write.
9. **Error pages that work with any root.** Configured `error_page` files are
   read directly; otherwise a built-in page is generated, with bundled cat
   images served from the site's `www/error_pages/` when root is `www/`.
10. **Clear logging policy.** Startup `[INFO]`, failures `[ERROR]`, optional
    access logs at `DEBUG` via `WEBSERV_LOG_LEVEL`, so default output is quiet
    under load tests.

## 10. Testing story (what we ran and how to repeat it)

- **Unit tests** (`make test-run`, 271 tests, 27 suites): lexer/config parser,
  config structs, request parser (incremental, chunked, limits), `HttpRequest`
  / `HttpResponse` / `ResponseBuilder`, `ServerConfig::matchLocation`,
  `StaticFileHandler::resolvePath` and all handlers, `Router` (statuses,
  limits, redirects, 501), `Reactor` (registration, retirement, timeouts),
  `Acceptor` (including EMFILE drop), `Connection` (pipelining, keep-alive,
  deadlines, HEAD suppression, access logging tests), `CgiHandler` (env,
  path/chdir, output parsing, timeouts, total-runtime cap).
- **Stress suite** (`make test-stress`, 32 checks): pipelining/close/HTTP 1.0,
  512 fuzz payloads, 200 slow-loris peers, descriptor exhaustion under
  `ulimit -n 64` (no log storm, no busy loop), stdlib keep-alive load, `hey`
  load (20 000 requests at c=50), mixed static/upload/delete/CGI session (also
  used under valgrind).
- **42 tester** (`config/tester.conf` + `fixtures/tester/` + `cgi_tester`
  binary at repo root): covers GET/HEAD/POST/404/autoindex/100 MB CGI posts/
  special headers/`/post_body` limits/worker stress. All PASS, exit 0.
  Note: the tester requires `HEAD /` to be `405` when `/` is configured `GET`
  only.
- **Valgrind** (`valgrind --leak-check=full --show-leak-kinds=all
  --track-origins=yes ./webserv config/default.conf`, then
  `python3 scripts/stress/mixed_session.py 8000`): 0 errors, 0
  definitely/indirectly lost; 5 616 bytes possibly lost is the dynamic
  linker's own `_dlfo_mappings_segment_allocate`; "still reachable" appears
  only because the process is terminated by a signal (there is no graceful
  shutdown handler).
- **Memory growth** under load: `hey -z 8s -c 50` → 268 695/268 695 `200`s,
  RSS 5.7 MB before and after, fd count unchanged.

## 11. Mapping to the evaluation checklist

| Evaluation item | Where to show it |
|---|---|
| README first line, Description, Instructions, Resources + AI | `README.md` |
| `poll()` equivalent in main loop, read+write | `Reactor::run`, `waitForEvents`, `dispatch`; `EventType` READ/WRITE |
| I/O only on readiness | `Connection::handleReadEvent`/`handleWriteEvent`, `CgiPipeEventHandler`; only reactor events call them |
| recv/send return values both 0 and -1 handled | `Connection::handleReadEvent` / `handleWriteEvent` (`<= 0`); `CgiHandler::readChildOutput` / `writeChildInput` |
| no `errno` after read/write | `grep -rn errno src/` → only `waitpid`, `accept`, epoll, `fcntl`, `unlink`, `readdir`, `getaddrinfo` |
| compiles without relinking | `make` twice: second says nothing to be done; `make re` works |
| status codes | section 8 above; `ResponseBuilder::statusReason` |
| multiple interfaces/ports | `config/multi_servers.conf`; or two server blocks with different `listen` |
| default error page | `config/default.conf` `error_page 404 www/error_pages/404.html`; edit that file |
| body limit | `curl -X POST --data ...` against `/post_body` (100) or a server limit; expect `413` |
| routes to different directories | `root` inside a `location` |
| default file for directory | `index` |
| accepted methods per route | `method GET POST DELETE`; `405` + `Allow` |
| GET/POST/DELETE, upload/retrieve | `config/default.conf` + `/upload/...` |
| browser: static site, wrong URL, list dir, redirect | `/`, `/nope`, `/gallery/`, `/go` |
| duplicate listen → error | start with two server blocks on one port: `[ERROR] bind: ...`, exit 1 |
| CGI: GET/POST, cwd, errors, infinite loop | `cgi-bin/relative.sh`, `echo.sh`, `request_info.sh`; error script → `502`; silent infinite loop → `504` at 30 s; infinite output → `502` at 128 MiB |
| siege/stress, availability, memory | `make test-stress`, `scripts/stress/load*.py`; numbers above |

## 12. Likely questions and suggested answers

- **Why epoll instead of poll/select?** It scales with readiness rather than
  descriptor count, one call returns ready fds, and it supports the mixed
  read/write interest per fd we need (sockets and CGI pipes).
- **What is level-triggered vs edge-triggered?** Level-triggered reports a
  descriptor as ready as long as it remains ready; we do one non-blocking
  operation per event and rely on the next readiness event for the rest.
- **How do you handle partial reads/writes?** Non-blocking fds, buffers,
  offsets (`fed_`, `out_sent_`), and `EPOLLOUT` armed only when a response is
  queued (`queueOutput` → `updateEvents(READ_WRITE)`).
- **A client closing while output is queued?** `recv` returning 0 sets
  `close_after_flush_` if bytes remain; `send` failure closes at once; the
  buffer is released either way.
- **How does pipelining work in one read?** `processRequest` loops over the
  complete requests in `in_buffer_`, consuming `request_parser_.consumed()`
  each time and re-feeding the remainder; it stops on a closing request,
  parser error, or pending CGI and resumes after the write flush.
- **Where is keep-alive decided?** `shouldKeepAlive` (HTTP/1.1 default keep,
  `Connection: close` closes; HTTP/1.0 default close, `Connection: keep-alive`
  keeps). `sendResponse` echoes the matching header.
- **How do slow-loris clients get closed?** `header_deadline_` is set on the
  first buffered byte and cleared by `headersComplete()`; `sweepTimeouts`
  closes the connection after 10 s even if bytes keep arriving. Idle
  keep-alive connections close after 30 s.
- **What happens at `EMFILE`?** `Acceptor` holds one spare `/dev/null` fd;
  on `EMFILE`/`ENFILE` it closes the spare, accepts one pending client and
  closes it (draining one backlog entry), reopens the spare, and logs at most
  once per second, so epoll does not spin or flood the log.
- **Why no `errno` after read/write?** The subject forbids using it for control
  flow; with level-triggered epoll a readiness event means progress or EOF, so
  the return value (`> 0`, `0`, `< 0`) is sufficient. We still use `errno` for
  syscalls where it is allowed (accept, epoll, waitpid, fcntl, unlink).
- **How does the parser avoid quadratic behavior on 100 MB bodies?** It is fed
  only new bytes and drops consumed bytes from its own buffer; the connection
  tracks `fed_`.
- **Why is `SCRIPT_NAME` empty and `PATH_INFO` the request path?** The official
  `cgi_tester` rejects non-empty `SCRIPT_NAME` and requires a valid
  `PATH_INFO` and `SERVER_PROTOCOL`; all other standard CGI variables are
  provided as usual.
- **How is the CGI prevented from blocking the server?** Both pipes are
  non-blocking reactor handlers; input is written with an offset and stdin is
  closed for EOF; output is read on readiness; 30 s inactivity / 60 s total /
  128 MiB output caps kill and reap a misbehaving child.
- **How do you avoid zombies?** `waitpid(..., WNOHANG)` from the timeout sweep
  and stdout EOF; `~CgiHandler` kills and waits for any remaining child.
- **How do you prevent traversal?** Location matching and `resolvePath`
  reject `..` path segments; upload filenames are validated as a single safe
  segment; the config parser rejects `..` in configured roots/paths.
- **Why does `curl -I /` return 405?** The location's `method` list is `GET`
  only, and the 42 tester expects HEAD to be refused (405) with no body in
  that configuration; the response still has correct `Content-Length` and no
  body.
- **Why do unknown methods return 501?** 501 is "not implemented by this
  server"; a known method excluded by the location's `method` list is 405 with
  `Allow`.
- **What happens if two server blocks listen on the same port?** No virtual
  hosts are implemented, so binding the second acceptor fails, the error is
  logged and the process exits 1 (same for a second webserv process on that
  port).
- **Any memory leaks?** Valgrind over the whole mixed session: 0 errors, 0
  definitely/indirectly lost. The 5.6 KB "possibly lost" is inside the dynamic
  linker's `_dlfo_mappings_segment_allocate`; "still reachable" exists because
  the process is terminated by a signal (there is no graceful shutdown path).
- **How big is the test suite?** 271 GoogleTest cases, plus 7 stress scripts
  (32 live assertions), the 42 tester run, and valgrind.

## 13. Live-modification rehearsal (defense exercise)

The evaluator may ask for a small change during the defense. Practise these
beforehand with the configuration editor open; each is a few lines and easy to
verify. After changing a config, restart the server (Ctrl+C, run again) unless
noted.

1. **Add a redirect route.** In `config/default.conf` add:
   ```
   location /docs {
       method GET;
       return 301 /pages/about.html;
   }
   ```
   Verify: `curl -i http://127.0.0.1:8000/docs` → `301`, `Location:
   /pages/about.html`; browser follows to the page.
2. **Change the 404 page.** Edit `www/error_pages/404.html` (add a line of
   text), restart, request `/missing` → the new text appears with status 404.
3. **Change a body limit.** Set `client_max_body_size 1;` (1 byte) in a
   location or server, restart, `curl -X POST --data 'abc' ...` → `413`.
4. **Allow another route method.** `DELETE /upload/note.txt` → `204` (the
   `/upload` location allows DELETE and its root is `www/uploads`), while
   `DELETE /gallery/notes.txt` → `405` (the `/gallery` location only allows
   GET). Then add `DELETE` to `/gallery`'s `method` line, restart, and
   `DELETE /gallery/notes.txt` now deletes `www/gallery/notes.txt` → `204`
   (copy the file back afterwards if you need the fixture).
5. **Add a MIME type.** In `src/http/response/ResponseBuilder.cpp`,
   `contentTypeForPath`, add `.webp` → `image/webp`, `make -s re`, serve a
   `.webp` file and check the `Content-Type` header.
6. **Change the default index.** Add a location to `config/default.conf`:
   ```
   location /pages {
       method GET;
       root www/pages;
       index about.html;
   }
   ```
   Restart, `GET /pages/` serves `www/pages/about.html` instead of
   `index.html`.
7. **Add a second site on another port.** Copy the server block, change
   `listen 8001;` and `root www/gallery;`, restart, load both ports.
8. **Change the header deadline.** In `src/config/ServerConfig.cpp` change
   `header_timeout_(10)` to `2`, rebuild, and send a partial request
   `printf 'GET / HTTP/1.1\r\nHost: x\r\n'` with `nc`/Python without the
   final blank line → closed after ~2 s.
9. **Change a status text.** In `ResponseBuilder::statusDetail`, change the
   404 detail string, rebuild, request `/missing`, inspect the box body.
10. **Add a new status code page.** Add `case 418:` to `statusReason` /
    `statusDetail` and a handler path returning it, or simpler use configured
    `error_page 403 ...` to point at a custom file and trigger a 403.

Always: state what you will change, where it lives, what the expected effect
is, run the curl command, and if something fails, explain how you would debug
it (log line, unit test, `curl -i`, valgrind/stress).

## 14. Known limitations (say these honestly if asked)

- Linux only: the event loop uses `epoll` (no kqueue port).
- IPv4 listeners only (`getaddrinfo` hints `AF_INET`), although the Host
  parser accepts bracketed IPv6 for `SERVER_NAME`.
- No virtual hosts: duplicate `listen` addresses are an error; `server_name`
  is parsed and stored but not used for routing.
- No graceful SIGINT/SIGTERM shutdown handler: Ctrl+C terminates immediately;
  destructors do not run (valgrind "still reachable" on signal termination).
- Static files, config reading, upload writing and directory listings use
  synchronous file I/O (allowed for regular files by the subject).
- CGI responses are buffered before being sent (not streamed), bounded by the
  128 MiB output cap and the timeout caps; chunked response encoding and
  request/CGI trailers are not implemented (a chunked request with trailers
  is rejected as `400`).
- No TLS, HTTP/2, range requests, compression, or `POST` bodies to static
  routes (POST goes to upload or CGI only).
- `HEAD` is never listed in a location's `method` list (the configuration
  grammar allows only GET/POST/DELETE/UPDATE); responses to HEAD carry headers
  only and the default test configuration answers 405 for HEAD, matching the
  official tester.
- One `epoll_wait` batch handles at most 10 events; level-triggered epoll
  delivers the rest on the next loop pass.
- `UPDATE` is accepted by the configuration grammar but has no handler (it is
  answered 501 like any other non-implemented method).
- Access logs are opt-in at DEBUG level to keep `siege`-style load silent by
  default.

## 15. Glossary

- **Keep-alive**: reusing one TCP connection for several requests.
- **Pipelining**: sending multiple requests before reading the first response;
  responses must stay in order.
- **Chunked transfer encoding**: body framed as `<hex-size>\r\n<data>\r\n`
  chunks ending with `0\r\n\r\n`; decoded before reaching handlers.
- **CGI**: a program executed per request; request body on stdin, headers on
  stdout with an optional `Status:` line.
- **Level-triggered epoll**: `epoll_wait` keeps reporting a ready fd until
  data/space is consumed.
- **FD_CLOEXEC**: close the descriptor on `execve`; keeps listening/epoll/
  client fds out of CGI children.
- **EMFILE**: `accept` fails because the process has no free descriptors.
- **Slow-loris**: a client that sends headers very slowly to hold connections.
- **Zombie**: an exited child not yet reaped by `waitpid`.
