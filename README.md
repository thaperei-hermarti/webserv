*This project has been created as part of the 42 curriculum by hermarti, thaperei, tlavared.*

# webserv

## Description

`webserv` is an HTTP/1.1 web server written from scratch in C++98 for the 42
curriculum. The goal is to understand HTTP by implementing it: a single-process,
event-driven server based on `epoll`, with a configuration language of its own,
static file serving, uploads and deletions, CGI execution, and the robustness
expected from a server exposed to slow, malformed or numerous clients.

What the server does:

- serves a fully static website (index files, directory listings when
  `autoindex on`, MIME types, redirects, custom or built-in error pages);
- accepts `GET`, `POST` and `DELETE`, including file uploads and deletions under
  locations configured with `upload_dir`;
- runs CGI programs selected by file extension (`cgi_pass`), with the request
  body on stdin, CGI/1.1 meta-variables, non-blocking pipes on the same event
  loop, and `Status:`/header parsing on stdout;
- keeps connections alive with correct `Connection` semantics for HTTP/1.1 and
  HTTP/1.0, answers pipelined requests in order, and closes only after the
  response is flushed;
- protects itself against slow-loris connections (header deadline), oversized
  bodies (413), descriptor exhaustion (a reserved descriptor plus backlog
  draining) and idle or hung CGI processes (timeouts).

## Instructions

### Requirements

- A C++ compiler with C++98 support (`c++`) and `make` (Linux; the event loop
  uses `epoll`).
- For tests and development only: `python3` (stress scripts), GoogleTest (unit
  tests), `clang-format`, `clang-tidy`, `valgrind`, `hey` (installed by
  `make stress-tools` when a Go toolchain is available).

`make setup` installs the development tools and the git hooks; `make
check-tools` reports what is missing.

### Build

```sh
make            # build webserv (C++98, -Wall -Wextra -Werror)
make DEBUG=1    # debug build (-g2 -O0)
make re         # rebuild from scratch
make fclean     # remove objects and the binary
```

### Run

```sh
./webserv config/default.conf
```

The configuration file is optional: `./webserv` uses `config/default.conf` by
default, and `./webserv <config file>` runs the given file. Relative paths in
the file (`root`, `upload_dir`, error pages, `cgi_pass` interpreters, the
script root) are resolved from the directory `webserv` is started in, so run
it from the repository root with the shipped configs.

For a command-by-command evaluation walkthrough (configuration checks, curl
examples, CGI error/timeout demos, port conflicts, siege and the 42 tester),
see `EVALUATION.md`.

Logging goes to stderr through `Logger`: startup prints `[INFO] listening on
host:port`; per-response access lines such as
`[DEBUG] 127.0.0.1 "GET / HTTP/1.1" 200 1423` (status and body size) are
emitted at `DEBUG` so default output stays quiet under load. Set
`WEBSERV_LOG_LEVEL` to `DEBUG`, `INFO` (default), `WARNING`, `ERROR` or `OFF`
to choose the threshold: `WEBSERV_LOG_LEVEL=DEBUG` enables access logs and
`WEBSERV_LOG_LEVEL=WARNING` also silences the startup line.

With `config/default.conf` the server listens on port 8000:

- `http://localhost:8000/` — static site (`www/`);
- `http://localhost:8000/pages/` — directory serves its default `index.html`;
- `http://localhost:8000/gallery` — directory listing (`autoindex on`);
- `http://localhost:8000/go` — `302` redirect to `/pages/about.html`;
- `http://localhost:8000/upload` — `GET`/`POST`/`DELETE` against `www/uploads`;
- `http://localhost:8000/post_body` — `POST` body limit of 100 bytes (`413`
  above it);
- `/cgi-bin/*.py` and `/cgi-bin/*.sh` — CGI examples in `cgi-bin/`, including
  `relative.sh`, which reads a sibling file through a relative path;
- `DELETE /upload/<file>` removes an uploaded file (`204`), while
  `DELETE /gallery/notes.txt` returns `405` because `/gallery` allows `GET`
  only.

With `config/multi_servers.conf`, one process serves three websites on distinct
interfaces/ports (each `server` block has its own `root`):

- `http://127.0.0.1:8080/` — main site from `www/` (assets, uploads, CGI,
  redirect);
- `http://127.0.0.1:8081/` — Site One from `www/site1/`;
- `http://127.0.0.2:8081/` — Site Two from `www/site2/`.

`config/duplicate_listen.conf` is an invalid listener example: two server blocks
on the same `interface:port` are rejected with a bind error and exit code `1`
(virtual hosts are not implemented).

### Configuration

`config/grammar_spec.md` has the full EBNF grammar and duplicate rules. A
server block must contain `root`; every directive is case-sensitive, `#`
starts a comment, nested `location` blocks and `..` path segments are rejected.

| Directive | Context | Meaning |
|---|---|---|
| `listen [host:]port` | server | listening address (default `localhost:80`) |
| `server_name name...` | server | host names for the block |
| `root path` | server, location | document root; a location inherits the server root |
| `index file...` | server, location | index files (default `index.html`) |
| `client_max_body_size N[m]` | server, location | body limit in bytes, or `Nm` for N MiB; a location value overrides the server value |
| `error_page code... path` | server, location | error page file for one or more status codes |
| `method M...` | location | allowed methods (default `GET POST DELETE`) |
| `autoindex on\|off` | location | directory listing when no index exists |
| `upload_dir path` | location | directory receiving `POST` bodies and `DELETE` targets |
| `return [code] target` | location | redirect (`302` by default) |
| `cgi_pass .ext interpreter` | location | run the interpreter for matching file extensions |

Locations match by longest path prefix; a location ending in `/` also matches
the bare directory path, which is redirected to the slash form. Requests that
match a location but exceed its body limit receive `413`. When a directory has
no index and `autoindex off`, the server answers `404`.

Example session:

```sh
curl -i http://localhost:8000/                       # 200 static index
curl -i http://localhost:8000/gallery                # 301 to /gallery/
curl -i -X POST --data-binary @file http://localhost:8000/upload/file
curl -i -X DELETE http://localhost:8000/upload/file  # 204
curl -i "http://localhost:8000/cgi-bin/request_info.sh?x=1"
```

Pipelining and `Connection: close`:

```sh
printf 'GET / HTTP/1.1\r\nHost: localhost\r\n\r\nGET /index.html HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n' \
  | nc 127.0.0.1 8000
```

### Testing

```sh
make test-run        # build and run the GoogleTest suite (unit tests)
make test-stress     # build and run scripts/stress against live servers
make test-run-valgrind  # the unit tests under valgrind
make format-check    # clang-format --dry-run
make lint            # clang-tidy
```

`test/unit/` mirrors `src/` and covers parsing, configuration, routing,
handlers, connection state, pipelining/keep-alive, deadlines, CGI output
parsing and the CGI pipeline. `scripts/stress/` contains reproducible live
scenarios, each starting its own server on a free port: `pipelining.py`,
`fuzz_parser.py`, `slow_loris.py`, `fd_exhaustion.py`, `load.py` (stdlib
client), `load_hey.py` (`hey`), and `mixed_session.py` (static, upload, delete
and CGI traffic, also used to drive a server started under valgrind).
`fd_exhaustion.py` reads `/proc` and is Linux-only.

Valgrind over the mixed session:

```sh
valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes \
  ./webserv config/default.conf &
python3 scripts/stress/mixed_session.py 8000
kill $(pgrep -x memcheck-amd64-)
```

The four shipped fixture areas are `config/` (example configurations,
including `tester.conf`), `www/` (site, gallery, uploads and error pages),
`fixtures/tester/` (the `YoupiBanane` tree the 42 tester expects) and
`cgi-bin/` (sample CGI programs).

The 42 evaluation tester expects the `cgi_tester` binary at the repository
root (it is git-ignored). With it in place:

```sh
./webserv config/tester.conf
# in another terminal, press Enter at each prompt:
/path/to/tester http://127.0.0.1:8000
```

## Request flow (defense walkthrough)

`main()` parses the configuration (`ConfigParser`), builds one `Server` per
server block and starts its `Reactor`. Each `Server` owns an `Acceptor` bound to
its listening socket; the acceptor registers itself on the reactor for `READ`.

1. **`Acceptor::acceptNewClient()`** accepts connections in a non-blocking loop
   until `EAGAIN`, sets `O_NONBLOCK` and `FD_CLOEXEC`, and registers a new
   `Connection` with the reactor for `READ`. If `accept()` fails with
   `EMFILE`/`ENFILE`, it spends its reserved descriptor to accept and drop one
   pending client, re-opens it, and logs at most once per second; this drains
   the backlog instead of spinning on a full file table.
2. **`Reactor::run()`** waits in `epoll_wait` (one-second tick), sweeps idle and
   timed-out handlers (`isTimedOut` / `handleTimeout`), retires removed
   handlers and dispatches `EPOLLIN`/`EPOLLOUT`/`EPOLLHUP`/`EPOLLERR` to the
   handler pointers stored in the epoll events.
3. **`Connection::handleReadEvent()`** reads a chunk, appends it to
   `in_buffer_` and feeds only the new bytes to `HttpRequestParser`
   (`fed_` keeps the parser incremental, so a 100 MB body is linear work). The
   parser validates the request line, headers, `Content-Length`/chunked body and
   decodes chunked bodies before routing.
4. **`Connection::processRequest()`** loops while complete requests are
   buffered and the connection stays open: it enforces the header deadline
   (`header_timeout_`, 10 s from the first byte), decides keep-alive from the
   version and `Connection` header, and dispatches through `Router::route`.
   `Router` matches the location, checks the method (`405` with `Allow`) and the
   per-location body limit (`413`), follows `return`, and picks
   `StaticFileHandler`, `UploadHandler`, `DeleteHandler` or `CgiHandler`.
5. **CGI** (`CgiHandler::start`): the script path is resolved under the
   location root, `pipe()` is called twice, the child `dup2`s the pipes onto
   stdin/stdout, `chdir`s to the script directory, and `execve`s the configured
   interpreter with the CGI/1.1 environment (`REQUEST_METHOD`, `QUERY_STRING`,
   `PATH_INFO`, `SCRIPT_FILENAME`, `SERVER_*`, `CONTENT_*`, `HTTP_*`). Both
   parent pipe ends are registered on the reactor (`CgiPipeEventHandler`); the
   body is written non-blockingly and then stdin is closed for EOF. stdout is
   read until EOF, honouring an optional `Status:` header, and parsed into an
   `HttpResponse` whose body the server frames with `Content-Length`. The child
   is reaped with `waitpid(WNOHANG)` from the reactor sweep; 30 s without
   progress or 60 s total triggers `SIGKILL` and `504`, and output beyond
   128 MiB is cut off with `502`.
6. **Response**: handlers return an `HttpResponse`; `Connection::sendResponse`
   adds `Connection: keep-alive` or `close`, queues the serialized bytes into
   `out_buffer_` and arms `EPOLLOUT`. `handleWriteEvent` sends with an offset
   (no front-erasing of large buffers), and when the queue empties either
   processes the next pipelined request or closes the socket if the client
   asked for it or the request was malformed. At EOF, the connection is
   closed; if a response is still queued, it is flushed first.

A fuller presentation guide for the defense (component-by-component explanation,
likely questions, live-modification recipes) is in `DEFENSE.md`.

Useful live-modification exercises: add a `location /about { return 301
/pages/about.html; }` block to `config/default.conf` and test it with `curl
-i`; change the default idle or header timeout in `ServerConfig`'s constructor
and rebuild; change a status detail string in `ResponseBuilder::statusDetail`
and check the generated error page.

## Project structure

```
inc/            public headers (config, http, parser, server, cgi, logger)
src/            implementation, mirroring inc/
test/unit/      GoogleTest suite, mirroring src/
scripts/stress/ reproducible live scenarios for Milestone 7
scripts/        dependency installer, hooks, git helpers
config/         example configurations and grammar_spec.md
cgi-bin/        sample CGI scripts (Python and shell)
fixtures/tester/YoupiBanane/  tree used by the 42 tester
www/            static site, gallery, uploads, error pages and demo sites (site1/, site2/)
```

## Resources

- RFC 9110 — HTTP Semantics: <https://www.rfc-editor.org/rfc/rfc9110>
- RFC 9112 — HTTP/1.1: <https://www.rfc-editor.org/rfc/rfc9112>
- RFC 3875 — The Common Gateway Interface (CGI) Version 1.1:
  <https://www.rfc-editor.org/rfc/rfc3875>
- `man 2 epoll_create`, `man 2 epoll_ctl`, `man 2 epoll_wait`, `man 7 epoll`
- `man 7 tcp`, `man 7 socket`, `man 2 accept`, `man 2 pipe`, `man 2 dup2`,
  `man 2 execve`, `man 2 waitpid`
- Beej's Guide to Network Programming: <https://beej.us/guide/bgnet/>
- nginx documentation (configuration and directive reference):
  <https://nginx.org/en/docs/>
- 42 webserv subject (version 24.1) and its evaluation tester
- cppreference, C++98 library reference: <https://en.cppreference.com/>
- GoogleTest primer: <https://google.github.io/googletest/>
- Valgrind Memcheck manual:
  <https://valgrind.org/docs/manual/mc-manual.html>

### How AI was used

AI assistants were used during the project and every AI-assisted change was
reviewed, tested and merged through the normal workflow:

- **OpenCode (Kimi K3 / DeepSeek V4.1 Flash) and GitHub Copilot** helped write
  and review C++ code. Parts of the codebase written or reworked with AI
  assistance include the Milestone 7 resilience work (`Connection` pipelining
  and keep-alive, header deadline, `Acceptor` descriptor-exhaustion handling),
  the 42-tester compliance pass (location matching, error handling, body
  limits, `HEAD` responses), and the CGI gateway in `CgiHandler` and
  `Connection` (output parsing and framing, `cgi_tester` environment
  compatibility, `FD_CLOEXEC`, buffer management, `chdir` to the script
  directory, timeouts).
- AI was used to draft the unit tests and the `scripts/stress/` scenarios, to
  write the CGI sample scripts and fixtures, and to debug runs under valgrind
  and the 42 tester.
- This README and `config/grammar_spec.md` were drafted with AI assistance and
  checked against the code and the subject.

All tests, stress runs, valgrind reports and 42 tester sessions quoted in the
pull requests were executed on the code merged into `dev`; AI output was not
accepted without running those checks.
