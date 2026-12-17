CC := gcc
FLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -I../../include

check: build/test_kvcrt
	./build/test_kvcrt

build/test_kvcrt: test_kvcrt.c ../../sdk/kvcrt.c ../../include/kvcrt.h \
                  ../../include/kvapp.h
	@mkdir -p build
	$(CC) $(FLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -no-pie test_kvcrt.c ../../sdk/kvcrt.c -o $@

.PHONY: check
clean:
	@rm -rf build
