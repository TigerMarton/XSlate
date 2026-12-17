#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror -O2 test_pipkinlift.cpp -o "$tmp/test_pipkinlift"
"$tmp/test_pipkinlift"
