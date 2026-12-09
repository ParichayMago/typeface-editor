CC ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wno-unused-parameter

GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS := $(shell pkg-config --libs gtk+-3.0)
GLIB_CFLAGS := $(shell pkg-config --cflags glib-2.0)
GLIB_LIBS := $(shell pkg-config --libs glib-2.0)

all: build/glyph-editor

MODEL := src/glyph.c src/blend.c src/line.c
HEADERS := src/glyph.h src/blend.h src/line.h

build/glyph-editor: src/main.c $(MODEL) $(HEADERS)
	@mkdir -p build
	$(CC) $(CFLAGS) $(GTK_CFLAGS) -o $@ src/main.c $(MODEL) $(GTK_LIBS) -lm

build/test_%: tests/test_%.c $(MODEL) $(HEADERS)
	@mkdir -p build
	$(CC) $(CFLAGS) $(GLIB_CFLAGS) -Isrc -o $@ $< $(MODEL) $(GLIB_LIBS) -lm

# `make run` opens the bundled A; `make run FILE=my.glyph` opens a saved glyph.
run: build/glyph-editor
	./build/glyph-editor $(FILE)

# The interaction test drives the real window with xdotool inside its own Xvfb.
test: build/test_glyph build/test_blend build/test_line build/glyph-editor
	./build/test_glyph
	./build/test_blend
	./build/test_line
	python3 tests/interaction_test.py

clean:
	rm -rf build

.PHONY: all run test clean
