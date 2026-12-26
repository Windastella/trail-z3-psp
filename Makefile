TARGET_EXEC:=zelda3
SRCS:=$(wildcard src/*.c snes/*.c) third_party/gl_core/gl_core_3_1.c third_party/opus-1.3.1-stripped/opus_decoder_amalgam.c
OBJS:=$(SRCS:%.c=%.o)
PYTHON:=/usr/bin/env python3
CFLAGS:=$(if $(CFLAGS),$(CFLAGS),-O2 -Werror) -I .
CFLAGS:=${CFLAGS} $(shell sdl2-config --cflags)

SDLFLAGS:=$(shell sdl2-config --libs) -lm

.PHONY: all clean clean_obj clean_gen psp psp_pkg psp_clean

all: $(TARGET_EXEC) zelda3_assets.dat
$(TARGET_EXEC): $(OBJS)
	$(CC) $^ -o $@ $(LDFLAGS) $(SDLFLAGS)

LAUNCHER_OBJ := src/launcher.o
include version.mk

%.o : %.c
	$(CC) -c $(CFLAGS) -MMD -MP $< -o $@

# Header dependencies: editing a header must rebuild everything that includes it.
-include $(OBJS:.o=.d)

zelda3_assets.dat:
	@echo "Extracting game resources"
	$(PYTHON) assets/restool.py --extract-from-rom

clean: clean_obj clean_gen
clean_obj:
	@$(RM) $(OBJS) $(OBJS:.o=.d) $(TARGET_EXEC)
clean_gen:
	@$(RM) zelda3_assets.dat assets/zelda3_assets.dat assets/*.txt tables/*.png assets/sprites/*.png assets/*.yaml
	@rm -rf assets/__pycache__ assets/dungeon assets/img assets/overworld assets/sound

# PSP build (see BUILDING.md)
psp:
	$(MAKE) -f Makefile.psp
psp_pkg:
	$(MAKE) -f Makefile.psp pkg
psp_clean:
	$(MAKE) -f Makefile.psp clean
