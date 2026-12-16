#!/usr/bin/env bash

export LC_ALL=C

method=${REQUEST_METHOD:-}
query=${QUERY_STRING:-}
body=$(printf 'Method: %s\nQuery: %s' "$method" "$query")

printf 'Content-Type: text/plain; charset=utf-8\r\n\r\n'
printf '%s\n' "$body"
