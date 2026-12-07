# Host unit tests for hardware-independent logic (no ESP-IDF needed).
#   make -C test/host        build and run
ROOT    := ../..
CC      ?= cc
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
           -I$(ROOT)/components/relay_driver/include -I$(ROOT)/components/door_logic/include
SRCS    := test_main.c \
           $(ROOT)/components/relay_driver/relay_logic.c \
           $(ROOT)/components/door_logic/door_logic.c
BIN     := build/host_tests

.PHONY: test clean
test: $(BIN)
	./$(BIN)

$(BIN): $(SRCS) $(wildcard $(ROOT)/components/*/include/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	rm -rf build
