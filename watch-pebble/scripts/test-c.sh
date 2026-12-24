#!/bin/sh
# Host C tests: core.c is plain C (no pebble.h), so the computer's own compiler builds and runs it.
set -e
cd "$(dirname "$0")/.."
mkdir -p build build/test-include
node scripts/event-validity-h.mjs > build/test-include/event_validity.h  # the validity table (Task 10c)
cc -std=c11 -Wall -Wextra -Werror -I src/c -I build/test-include src/c/core.c test/core_test.c -o build/core_test
build/core_test
cc -std=c11 -Wall -Wextra -Werror -I src/c src/c/core.c test/sim_test.c -o build/sim_test
build/sim_test

# app.c, link.c and store.c over a stand-in pebble.h (test/pebble), with the message keys made from
# package.json in the order the SDK numbers them.
mkdir -p build/test-include
node -e "const k = require('./package.json').pebble.messageKeys; console.log(k.map((n, i) => '#define MESSAGE_KEY_' + n + ' ' + (10000 + i)).join('\n'))" > build/test-include/message_keys.h
cc -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -I test/pebble -I test -I build/test-include -I src/c src/c/core.c test/app_test.c -o build/app_test

# hr.c over the stand-in pebble.h, its HealthService given in the test (Task 11 review R4)
cc -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -I test/pebble -I test -I build/test-include -I src/c src/c/core.c test/hr_test.c -o build/hr_test
build/hr_test
build/app_test

# hr.c over the stand-in pebble.h, its HealthService given in the test (Task 11 review R4)
cc -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function -I test/pebble -I test -I build/test-include -I src/c src/c/core.c test/hr_test.c -o build/hr_test
build/hr_test
