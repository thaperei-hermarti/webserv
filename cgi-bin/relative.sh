#!/usr/bin/env bash

export LC_ALL=C

body=$(cat info.txt)

printf 'Content-Type: text/plain; charset=utf-8\r\n\r\n'
printf '%s\n' "$body"
