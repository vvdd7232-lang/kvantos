CC := gcc
FLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -I../../include

check: build/test_kmsg
	./build/test_kmsg

build/test_kmsg: test_kmsg.c ../../kernel/kmsg.c ../../include/kmsg.h \
                 ../../include/kvapp.h
	@mkdir -p build
	$(CC) $(FLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -no-pie test_kmsg.c ../../kernel/kmsg.c -o $@

.PHONY: check
clean:
	@rm -rf build
