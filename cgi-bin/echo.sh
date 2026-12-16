#!/usr/bin/env bash

export LC_ALL=C

body=$(cat)

printf 'Status: 200 OK\r\n'
printf 'Content-Type: text/plain; charset=utf-8\r\n\r\n'
printf '%s' "$body"
