CFLAGS ?= -std=c99 -O2 -Wall -Wextra
CORE = core/fatx.c core/fatx_geom.c core/fatx_check.c core/fatx_parts.c core/fatx_mask.c
HDR = core/fatx.h core/fatx_int.h core/fatx_parts.h
all: fatxtool
fatxtool: tools/fatxtool.c $(CORE) $(HDR)
	$(CC) $(CFLAGS) -o $@ tools/fatxtool.c $(CORE)
test_core: tests/test_core.c $(CORE) $(HDR)
	$(CC) $(CFLAGS) -g -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ tests/test_core.c $(CORE)
check: test_core
	ASAN_OPTIONS=detect_leaks=1 ./test_core
clean:
	rm -f fatxtool test_core
.PHONY: all check clean

# fatxtool pour Windows, croise depuis Linux
MINGW ?= x86_64-w64-mingw32
build/fatxtool.exe: tools/fatxtool.c $(CORE) $(HDR)
	mkdir -p build
	$(MINGW)-gcc -std=c99 -O2 -Wall -Wextra -o $@ tools/fatxtool.c $(CORE) -static
