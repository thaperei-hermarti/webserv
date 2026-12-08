#!/usr/bin/env bash

export LC_ALL=C

method=${REQUEST_METHOD:-}
query=${QUERY_STRING:-}
body=$(printf 'Method: %s\nQuery: %s' "$method" "$query")

printf 'HTTP/1.1 200 OK\r\n'
printf 'Content-Type: text/plain; charset=utf-8\r\n'
printf 'Content-Length: %d\r\n\r\n' "${#body}"
printf '%s' "$body"
printf '\n'
