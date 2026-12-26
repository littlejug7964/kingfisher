# Runs the portable core on a PC: make -C tests
CFLAGS := -std=gnu11 -g -O1 -Wall -Wextra -Wno-format-truncation -fsanitize=address,undefined
CORE   := $(wildcard ../source/core/*.c) net_posix.c

check: test_unit
	./test_unit

# The updater looks at the test's own web server
test_unit: CFLAGS += -DUPDATE_URL='"http://127.0.0.1:8123/"' -DUPDATE_KEY=1,2,3 -pthread

test_unit test_live: %: %.c $(CORE) ../source/core/core.h
	$(CC) $(CFLAGS) -o $@ $< $(CORE)

clean:
	rm -f test_unit test_live

.PHONY: check clean
