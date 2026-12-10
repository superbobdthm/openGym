#!/bin/sh
# Host C tests: core.c is plain C (no pebble.h), so the computer's own compiler builds and runs it.
set -e
cd "$(dirname "$0")/.."
mkdir -p build
cc -std=c11 -Wall -Wextra -Werror -I src/c src/c/core.c test/core_test.c -o build/core_test
cc -std=c11 -Wall -Wextra -Werror -I src/c src/c/core.c test/sim_test.c -o build/sim_test
build/sim_test
build/core_test
cc -std=c11 -Wall -Wextra -Werror -I src/c src/c/core.c test/sim_test.c -o build/sim_test
build/sim_test
