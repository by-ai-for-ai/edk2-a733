# A733 Arcade front end. `make test` needs only a C compiler and ImageMagick; `make` needs SDL2 (on the board).
PKG   := ../../Silicon/Allwinner/A733Pkg
UI    := $(PKG)/Library/ByaiGfxLib/ByaiGfxCore.c $(PKG)/Library/ByaiGfxLib/ByaiUi.c $(wildcard $(PKG)/Library/ByaiGfxLib/Fonts/Font*.c)
CFLAGS ?= -O2 -Wall -Wextra -Wno-format-truncation
CPPFLAGS += -DBYAI_HOST -I$(PKG)/Include

a733-arcade: platform_sdl.c arcade.c arcade.h $(UI)
	$(CC) $(CPPFLAGS) $(CFLAGS) $$(pkg-config --cflags sdl2) -o $@ platform_sdl.c arcade.c $(UI) $$(pkg-config --libs sdl2)

test_render: test_render.c arcade.c arcade.h $(UI)
	$(CC) $(CPPFLAGS) $(CFLAGS) -o $@ test_render.c arcade.c $(UI)

clean:
	rm -f a733-arcade test_render
