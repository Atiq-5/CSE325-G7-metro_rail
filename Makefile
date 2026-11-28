CC      := gcc
CFLAGS  := -std=c11 -Wall -Wextra -O0 -g -D_DEFAULT_SOURCE -Iinclude
LDLIBS  := -pthread -lrt

SRC := src/main.c src/passenger.c src/train.c src/display.c \
       src/station.c src/monitor.c src/ipc.c src/stats.c
OBJ := $(SRC:src/%.c=build/%.o)
BIN := bin/metro
HDR := include/common.h include/monitor.h

.PHONY: all run demo test nosync clean

all: $(BIN)

$(BIN): $(OBJ) | bin
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDLIBS)

build/%.o: src/%.c $(HDR) | build
	$(CC) $(CFLAGS) -c $< -o $@

bin build:
	mkdir -p $@

run: $(BIN)
	./$(BIN) --mode=sem

demo: $(BIN)
	./$(BIN) --mode=sem --passengers=12 --capacity=4 --reserved=1 --verbose
	./$(BIN) --mode=monitor --passengers=12 --capacity=4 --reserved=1 --verbose

test: $(BIN)
	@fail=0; \
	for args in "--mode=sem" "--mode=monitor" \
	            "--mode=sem --dwell-ms=inf" "--mode=monitor --dwell-ms=inf" \
	            "--mode=sem --trains=3" "--mode=monitor --trains=3"; do \
	  ./$(BIN) $$args > build/test.out 2>&1 || fail=1; \
	  grep '^CHECK' build/test.out; \
	done; \
	rm -f build/test.out; \
	if [ $$fail -ne 0 ]; then echo "make test: some CHECK failed"; exit 1; fi

nosync: $(BIN)
	-./$(BIN) --mode=nosync --gap-ms=0

clean:
	rm -rf bin build
	rm -f /dev/shm/cse325_g7_* /tmp/cse325_g7_display_* 2>/dev/null || true
