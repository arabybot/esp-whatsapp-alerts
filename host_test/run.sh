#!/bin/sh
# Builds the component for this computer and runs its tests.
set -e
cd "$(dirname "$0")"
out=$(mktemp -d)
flags="-Wall -Wextra -Wshadow -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all -Ifake -I../whatsapp_alerts/include -I../whatsapp_alerts/src"
for file in message whatsapp_alerts; do ${CC:-cc} -std=c11 $flags -c "../whatsapp_alerts/src/$file.c" -o "$out/$file.o"; done
${CXX:-c++} -std=c++17 $flags test.cpp "$out/message.o" "$out/whatsapp_alerts.o" -o "$out/test"
"$out/test"
