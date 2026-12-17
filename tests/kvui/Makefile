CC := gcc
FLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -I../../include

check: build/test_kvui
	./build/test_kvui

build/test_kvui: test_kvui.c ../../sdk/kvui.c ../../include/kvui.h \
                 ../../include/kvapp.h ../../include/keymap.h
	@mkdir -p build
	$(CC) $(FLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -no-pie test_kvui.c ../../sdk/kvui.c -o $@

.PHONY: check
clean:
	@rm -rf build
