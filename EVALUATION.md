# webserv — evaluation command sheet

Command-by-command walkthrough for the 42 webserv evaluation sheet
(<https://www.42evalhub.com/common/webserv>). Run everything from the
repository root. Start one configuration at a time: configurations bind fixed
ports and a second server on the same `interface:port` is expected to fail.

## Build and run

```sh
make re
./webserv                              # no argument: uses config/default.conf
./webserv config/multi_servers.conf    # or pass a config path explicitly
```

Startup prints `[INFO] listening on localhost:8000`. Prefix the command with
`WEBSERV_LOG_LEVEL=DEBUG` to see per-response access lines. Stop the server
with `Ctrl+C`. Static-file edits take effect on the next request; configuration
edits require a restart.

## Shipped configuration files

| File | Purpose |
|---|---|
| `config/default.conf` | Main single-server evaluation config (port 8000): static site, directory index, autoindex, redirect, per-route methods, uploads, CGI, custom 404 and a 100-byte body-limit route. |
| `config/multi_servers.conf` | Three websites on different interfaces/ports: `127.0.0.1:8080` main site, `127.0.0.1:8081` Site One (`www/site1/`), `127.0.0.2:8081` Site Two (`www/site2/`). |
| `config/tester.conf` | Official 42 `tester` configuration (port 8000), including `/post_body` with a 100-byte limit. Requires `cgi_tester` at the repository root. |
| `config/duplicate_listen.conf` | Intentionally invalid listener: two server blocks on one `interface:port` must fail (no virtual hosts). |
| `config/grammar_spec.md` | Configuration grammar, defaults and duplicate rules. |

## Configuration checks

### Multiple websites on different interfaces and ports

```sh
./webserv config/multi_servers.conf
```

In another terminal:

```sh
curl -s http://127.0.0.1:8080/ | grep -o '<h1>[^<]*</h1>'   # Static file fixture
curl -s http://127.0.0.1:8081/ | grep -o '<h1>[^<]*</h1>'   # Site One
curl -s http://127.0.0.2:8081/ | grep -o '<h1>[^<]*</h1>'   # Site Two
```

Open the same three URLs in a browser to verify that each listener shows a
different website. The main site on port 8080 also serves `/assets/style.css`,
`/uploads` (`GET`/`POST`/`DELETE`), `/cgi/cgi.py` and `/redirect-target`.

### Same interface:port must error

```sh
./webserv config/duplicate_listen.conf; echo "exit=$?"
```

Expected: `[ERROR] bind: Address already in use`, then `exit=1`. The process
does not stay alive.

### Default error page / modify the 404 page

With `config/default.conf` running:

```sh
curl -i http://localhost:8000/missing
```

Expected: `HTTP/1.1 404 Not Found` and the contents of
`www/error_pages/404.html`. Edit that file and request `/missing` again to see
the changed text (no restart needed), for example:

```sh
cp www/error_pages/404.html /tmp/404.bak
sed -i 's/The requested resource could not be found./CHANGED 404 PAGE./' www/error_pages/404.html
curl -s http://localhost:8000/missing | grep 'CHANGED 404 PAGE'
cp /tmp/404.bak www/error_pages/404.html
```

### Limit the client request body size

`config/default.conf` caps `POST /post_body` at 100 bytes:

```sh
curl -s -o /dev/null -w '%{http_code}\n' -X POST --data-binary 'short body' http://localhost:8000/post_body
# 201

curl -s -o /dev/null -w '%{http_code}\n' -X POST --data-binary "$(head -c 200 /dev/zero | tr '\0' 'x')" http://localhost:8000/post_body
# 413
```

`config/tester.conf` has the same 100-byte `/post_body` route. Clean up the
stored demo body with `rm -f www/uploads/post_body`.

### Routes on a server to different directories

With `config/default.conf` running:

```sh
curl -s -o /dev/null -w '%{http_code}\n' http://localhost:8000/                         # 200, root www/
curl -s -o /dev/null -w '%{http_code}\n' http://localhost:8000/gallery/notes.txt        # 200, root www/gallery/
curl -s -o /dev/null -w '%{http_code}\n' http://localhost:8000/cgi-bin/request_info.sh  # 200, root cgi-bin/
curl -s -o /dev/null -w '%{http_code}\n' http://localhost:8000/pages/about.html         # 200, root www/
```

### Default file for a directory

```sh
curl -s -o /dev/null -w '%{http_code}\n' http://localhost:8000/pages     # 301 -> /pages/
curl -s http://localhost:8000/pages/ | grep -o '<title>[^<]*</title>'    # Pages | webserv
```

`/pages/` serves `www/pages/index.html` through `index index.html`.

### Accepted methods per route

```sh
curl -s -o /dev/null -w '%{http_code}\n' -X POST --data x http://localhost:8000/              # 405, / is GET-only
curl -i -X DELETE http://localhost:8000/gallery/notes.txt                                    # 405, Allow: GET
curl -s -o /dev/null -w '%{http_code}\n' -X PUT http://localhost:8000/                       # 501, unknown method
```

`/upload` allows `GET`, `POST` and `DELETE`:

```sh
printf 'evaluation upload demo\n' > /tmp/webserv-eval.txt
curl -i -X POST --data-binary @/tmp/webserv-eval.txt http://localhost:8000/upload/eval.txt  # 201 Created
curl -i http://localhost:8000/upload/eval.txt                                               # 200 + body
curl -i -X DELETE http://localhost:8000/upload/eval.txt                                     # 204 No Content
```

## Basic checks

### Status codes and methods

| Request | Expected |
|---|---|
| `GET /` | `200` with `www/index.html` |
| `HEAD /` | `405` (configured `/` allows `GET` only; matches the official tester) |
| `POST /` | `405` (`Allow: GET`) |
| `GET /missing` | `404` |
| `GET /gallery` | `301` to `/gallery/` |
| `POST /post_body` with <= 100 bytes | `201` |
| `POST /post_body` with > 100 bytes | `413` |
| `POST /upload/eval.txt` | `201` |
| `GET /upload/eval.txt` | `200` |
| `DELETE /upload/eval.txt` | `204` |
| `DELETE /gallery/notes.txt` | `405` (`Allow: GET`) |
| `PUT /` or `UPDATE /` | `501` (unknown method, server stays up) |

### CGI checks

With `config/default.conf` running:

```sh
curl -i "http://localhost:8000/cgi-bin/request_info.sh?x=1"   # 200, Method: GET / Query: x=1
curl -i http://localhost:8000/cgi-bin/cgi.py                  # 200, Python CGI HTML
curl -i -X POST --data-binary 'hello cgi' http://localhost:8000/cgi-bin/echo.sh
# 200, body: hello cgi
curl -i http://localhost:8000/cgi-bin/relative.sh
# 200, reads cgi-bin/info.txt via a relative path
```

The same location maps both `.py` (`/usr/bin/python3`) and `.sh` (`/bin/bash`)
through `cgi_pass`, demonstrating multiple CGI extensions.

CGI error handling (create a temporary script, request it, remove it):

```sh
printf '#!/bin/bash\nexit 1\n' > cgi-bin/eval_fail.sh
curl -i http://localhost:8000/cgi-bin/eval_fail.sh        # 502 Bad Gateway, server stays up
rm -f cgi-bin/eval_fail.sh
```

CGI timeout handling:

```sh
printf '#!/bin/bash\nwhile :; do :; done\n' > cgi-bin/eval_loop.sh
curl -i -m 45 http://localhost:8000/cgi-bin/eval_loop.sh  # 504 Gateway Timeout after ~30 s
rm -f cgi-bin/eval_loop.sh
```

### Browser checks

Open `http://localhost:8000/` in a browser and use the network tab to inspect
request/response headers. Then check:

- `http://localhost:8000/` — static website (`www/index.html`);
- `http://localhost:8000/nope` — `404` error page;
- `http://localhost:8000/gallery/` — directory listing (`autoindex on`);
- `http://localhost:8000/go` — `302` redirect to `/pages/about.html`.

## Port issues

- Multiple interfaces/ports serving different websites: run
  `config/multi_servers.conf` and use the three URLs from the configuration
  section above.
- Multiple websites on the same `interface:port`: run
  `config/duplicate_listen.conf`; it must fail with a bind error and exit `1`.
- Launch a second `webserv` on a port already in use:

```sh
./webserv config/default.conf > /tmp/webserv1.log 2>&1 & PID=$!
sleep 1
./webserv config/default.conf; echo "second exit=$?"   # bind error, second exit=1
kill "$PID"
```

The first process keeps serving; the second exits cleanly with an error.

## Siege and stress checks

```sh
sudo apt-get install -y siege
./webserv config/default.conf & PID=$!
sleep 1
ps -o rss= -p "$PID"
siege -b -c 20 -r 50 http://127.0.0.1:8000/
ps -o rss= -p "$PID"
ss -tnp | grep ':8000' || echo 'no lingering connections'
kill "$PID"
```

Expected: availability above 99.5%, no crash, stable RSS across runs, and no
hanging client connections. The server keeps answering after the siege run.

Optional leak check:

```sh
valgrind --leak-check=full --show-leak-kinds=all --track-origins=yes ./webserv config/default.conf
```

Stop the server with `Ctrl+C`; there should be no definitely/indirectly lost
blocks (see `README.md` for the baseline run).

## Official 42 tester

The tester expects `cgi_tester` at the repository root (it is provided during
evaluation and is git-ignored) and the shipped `fixtures/tester/YoupiBanane/`
tree:

```sh
cp /path/to/cgi_tester ./cgi_tester
chmod +x ./cgi_tester
./webserv config/tester.conf
```

In another terminal:

```sh
/path/to/tester http://localhost:8000
```

Press Enter at each prompt. All tests should pass and the tester exits `0`.
The last concurrency test sends 20 workers x 5 requests of 100 MB to a CGI and
takes roughly 80-90 seconds; do not interrupt it.

## Bonus checks

- **Multiple CGI systems**: supported through `cgi_pass` per extension. The
  default configuration verifies Python (`cgi.py`) and Bash
  (`request_info.sh`, `echo.sh`) in the same location; `multi_servers.conf`
  also includes `.pl` (`/usr/bin/perl`) and `.php` (`/usr/bin/php-cgi`) entries
  when those interpreters are installed.
- **Cookies and sessions**: not implemented.

## Cleanup after the demo

```sh
rm -f www/uploads/eval.txt www/uploads/post_body /tmp/webserv-eval.txt /tmp/webserv1.log
rm -f fixtures/tester/post_body
```
