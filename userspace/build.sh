#!/usr/bin/env sh
set -e

clang -O2 userspace/main.c -o userspace/main $(pkg-config --cflags --libs libdrm cairo) -lm
