#!/bin/sh
set -e
cd "$(dirname "$0")"
cmake --preset debug
cmake --build --preset debug
