#!/usr/bin/env sh
set -e

clang userspace/main.c -o userspace/main $(pkg-config --cflags --libs libdrm)
