MINGW ?= x86_64-w64-mingw32-gcc
WINE ?= wine
VERSION := $(shell awk -F'"' '/^version =/ {print $$2}' mod/config.toml)
FLAGS := -std=c11 -Wall -Wextra -Werror -O2 -DDIVAFRAME_VERSION='"$(VERSION)"' -Wl,--no-insert-timestamp
SOURCES := src/DivaFrame.c src/Performance.h src/Hardware.h mod/config.toml Makefile
ARCHIVE := DivaFrame-v$(VERSION).zip

.PHONY: all test package clean
all: build/DivaFrame.dll

build/DivaFrame.dll: $(SOURCES)
	mkdir -p build
	$(MINGW) $(FLAGS) -shared -s -o $@ src/DivaFrame.c -ldxguid

build/tests/check.exe: tests/check.c $(SOURCES)
	mkdir -p build/tests
	$(MINGW) $(FLAGS) -o $@ tests/check.c -ldxguid

test: build/tests/check.exe build/DivaFrame.dll
	cp mod/DivaFrame.ini build/tests/
	WINEDEBUG=-all "$(WINE)" ./build/tests/check.exe

package: build/DivaFrame.dll
	mkdir -p dist/DivaFrame
	cp build/DivaFrame.dll mod/config.toml mod/DivaFrame.ini dist/DivaFrame/
	rm -f dist/$(ARCHIVE)
	cd dist && zip -X -9 $(ARCHIVE) DivaFrame/DivaFrame.dll DivaFrame/config.toml DivaFrame/DivaFrame.ini

clean:
	rm -rf build dist
