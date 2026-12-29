# ============================================================
# ElectroBench Makefile
# Windows (MSYS2), macOS (Homebrew), Linux
#
# ONE executable: build/ElectroBench contains ALL FOUR scenes (the GL 3.3
# range in src/scene1.cxx, and the GL 3.3 scenes in src/scene2.cxx,
# src/scene3.cxx and src/scene4.cxx). There is no second binary and no child process: the scene
# modules are linked straight into this program and handed the same SDL
# session by src/main.cxx.
#
# This file defines exactly ONE binary target ($(BIN)). There is no legacy or
# per-scene target, and no per-scene second compile: the scene .cxx files are
# just the object files of the one executable.
# ============================================================

CXX ?= g++

CXXFLAGS := -std=c++17 -O3
CPPFLAGS := -Ilib

# STATIC=1 -> fully static link (example, Windows/MSYS2):
# Requires the static archives of every dependency (SDL2, GLEW, GL, libc++).
STATIC ?= 0
STATIC_SUFFIX :=
STATIC_LDFLAGS :=

BUILD := build
ifeq ($(STATIC),1)
    # GLEW's static and DLL headers use different symbol decorations. Keep
    # static objects separate so a prior dynamic build cannot leave import
    # references in the static executable.
    OBJDIR := $(BUILD)/static
else
    OBJDIR := $(BUILD)
endif

# Shaders and assets are packed into the executable, so the binary runs on its
# own without the shaders/ and assets/ folders (see lib/embedded_assets.hxx).
# tools/embed_assets.cxx writes the blob, the lookup table and an assembly
# stub into build/embedded_assets/; the stub becomes $(OBJDIR)/embedded_assets.o.
EMBED_DIR := $(BUILD)/embedded_assets
EMBED_TOOL = $(BUILD)/embed_assets$(if $(filter windows,$(PLATFORM)),.exe,)
EMBED_STAMP := $(EMBED_DIR)/embedded_assets.stamp
EMBED_INC := $(EMBED_DIR)/embedded_assets_table.inc
EMBED_ASM := $(EMBED_DIR)/embedded_assets.S
ASSET_SOURCES := $(wildcard shaders/*/*) $(wildcard assets/*) $(wildcard assets/*/*)

OBJS := $(OBJDIR)/main.o $(OBJDIR)/scene1.o $(OBJDIR)/scene2.o $(OBJDIR)/scene3.o \
        $(OBJDIR)/scene4.o $(OBJDIR)/embedded_assets.o

BIN = $(BUILD)/ElectroBench$(STATIC_SUFFIX)

# Obsolete second-executable artifacts. Older revisions built the ocean scene as
# its own binary (build/TideBench, ElectroBenchPS14, the CMake tree in
# build-debug/), and earlier revisions of this branch named the scene objects
# after their old working titles. Nothing builds any of them any more, so
# `make` deletes any that an older build left behind.
OBSOLETE := $(BUILD)/TideBench $(BUILD)/TideBench.exe \
            $(BUILD)/TideBench-static $(BUILD)/TideBench-static.exe \
            $(BUILD)/ElectroBenchPS14 $(BUILD)/ElectroBenchPS14.exe \
            $(BUILD)/PoolBench $(BUILD)/PoolBench.exe \
            $(OBJDIR)/tidebench.o $(OBJDIR)/pool.o $(OBJDIR)/pole.o \
            ElectroBenchPS14 ElectroBenchPS14.exe PoolBench PoolBench.exe

# ------------------------------------------------------------
# Platform detection
# ------------------------------------------------------------

UNAME_S := $(shell uname -s)

ifeq ($(findstring MINGW,$(UNAME_S)),MINGW)
    PLATFORM := windows
else ifeq ($(findstring MSYS,$(UNAME_S)),MSYS)
    PLATFORM := windows
else ifeq ($(findstring CYGWIN,$(UNAME_S)),CYGWIN)
    PLATFORM := windows
else ifeq ($(UNAME_S),Darwin)
    PLATFORM := macos
else ifeq ($(UNAME_S),Linux)
    PLATFORM := linux
else
    PLATFORM := unknown
endif

# ------------------------------------------------------------
# Libraries
# ------------------------------------------------------------

ifeq ($(PLATFORM),windows)

    ifeq ($(STATIC),1)
        STATIC_SUFFIX := -static
        STATIC_LDFLAGS := -static -static-libgcc -static-libstdc++
        # Without this define MinGW's GLEW header emits __imp___glew* DLL
        # imports, which cannot be resolved by libglew32.a.
        GLEW_CFLAGS := -DGLEW_STATIC
        PKG_CFLAGS := $(shell pkg-config --static --cflags sdl2 glew)
        PKG_LIBS   := $(shell pkg-config --static --libs sdl2 glew)
        LDLIBS := $(PKG_LIBS) \
                  -lglu32 \
                  -lopengl32 \
                  -lSDL2main \
                  -lSDL2 \
                  -mwindows
    else
        GLEW_CFLAGS :=
        PKG_CFLAGS := $(shell pkg-config --cflags sdl2 glew)
        PKG_LIBS   := $(shell pkg-config --libs sdl2 glew)
        LDLIBS := $(PKG_LIBS) \
                  -lglu32 \
                  -lopengl32
    endif

    BIN := $(BUILD)/ElectroBench$(STATIC_SUFFIX).exe

else ifeq ($(PLATFORM),macos)

    ifeq ($(STATIC),1)
        STATIC_SUFFIX := -static
        STATIC_LDFLAGS := -static-libgcc -static-libstdc++
        PKG_CFLAGS := $(shell pkg-config --static --cflags sdl2 glew)
        PKG_LIBS   := $(shell pkg-config --static --libs sdl2 glew)
    else
        PKG_CFLAGS := $(shell pkg-config --cflags sdl2 glew)
        PKG_LIBS   := $(shell pkg-config --libs sdl2 glew)
    endif

    LDLIBS := $(PKG_LIBS) \
              -framework OpenGL

else ifeq ($(PLATFORM),linux)

    ifeq ($(STATIC),1)
        STATIC_SUFFIX := -static
        STATIC_LDFLAGS := -static -static-libgcc -static-libstdc++
        PKG_CFLAGS := $(shell pkg-config --static --cflags sdl2 glew)
        PKG_LIBS   := $(shell pkg-config --static --libs sdl2 glew)
    else
        PKG_CFLAGS := $(shell pkg-config --cflags sdl2 glew)
        PKG_LIBS   := $(shell pkg-config --libs sdl2 glew)
    endif

    LDLIBS := $(PKG_LIBS) \
              -lGLU \
              -lGL

else

    $(error Unsupported platform: $(UNAME_S))

endif

# ------------------------------------------------------------
# Default target
# ------------------------------------------------------------

.PHONY: all
all: clean-obsolete $(BIN)

.PHONY: electrobench
electrobench: $(BIN)

# Removes only the obsolete second-executable artifacts listed above.
.PHONY: clean-obsolete
clean-obsolete:
	@rm -f $(OBSOLETE)

# ------------------------------------------------------------
# Build directory
# ------------------------------------------------------------

$(OBJDIR):
	mkdir -p $@

# ------------------------------------------------------------
# Embedded shaders and assets
# ------------------------------------------------------------

$(EMBED_TOOL): tools/embed_assets.cxx | $(OBJDIR)
	$(CXX) -std=c++17 -O2 $< -o $@

$(EMBED_STAMP): $(EMBED_TOOL) $(ASSET_SOURCES)
	@mkdir -p $(EMBED_DIR)
	./$(EMBED_TOOL) $(EMBED_DIR) $(PLATFORM)
	@touch $@

$(EMBED_INC): $(EMBED_STAMP) ;

$(EMBED_ASM): $(EMBED_STAMP) ;

$(OBJDIR)/embedded_assets.o: $(EMBED_ASM) $(EMBED_STAMP) | $(OBJDIR)
	$(CXX) -c $(EMBED_ASM) -o $@

# ------------------------------------------------------------
# ElectroBench (the single binary: scenes 1-4)
# ------------------------------------------------------------

$(OBJDIR)/main.o: src/main.cxx lib/card_font.hxx $(EMBED_STAMP) | $(OBJDIR)
	$(CXX) $(CPPFLAGS) $(PKG_CFLAGS) $(GLEW_CFLAGS) $(CXXFLAGS) -c $< -o $@

# The GL 3.3 scenes all include src/post.hxx (the shared HDR camera
# pipeline), so it is a prerequisite of each object file. Without it, editing
# the pipeline's shaders relinks the executable from stale objects and the
# scenes keep running the previous revision of the composite - which looks
# exactly like the change having no effect.
$(OBJDIR)/scene1.o: src/scene1.cxx lib/hud_font.hxx lib/card_font.hxx lib/loading_card.hxx src/post.hxx $(EMBED_STAMP) | $(OBJDIR)
	$(CXX) $(CPPFLAGS) $(PKG_CFLAGS) $(GLEW_CFLAGS) $(CXXFLAGS) -c $< -o $@

$(OBJDIR)/scene2.o: src/scene2.cxx lib/hud_font.hxx lib/card_font.hxx lib/loading_card.hxx src/post.hxx $(EMBED_STAMP) | $(OBJDIR)
	$(CXX) $(CPPFLAGS) $(PKG_CFLAGS) $(GLEW_CFLAGS) $(CXXFLAGS) -c $< -o $@

$(OBJDIR)/scene3.o: src/scene3.cxx lib/hud_font.hxx lib/card_font.hxx lib/loading_card.hxx src/post.hxx $(EMBED_STAMP) | $(OBJDIR)
	$(CXX) $(CPPFLAGS) $(PKG_CFLAGS) $(GLEW_CFLAGS) $(CXXFLAGS) -c $< -o $@

$(OBJDIR)/scene4.o: src/scene4.cxx lib/hud_font.hxx lib/card_font.hxx lib/loading_card.hxx src/post.hxx $(EMBED_STAMP) | $(OBJDIR)
	$(CXX) $(CPPFLAGS) $(PKG_CFLAGS) $(GLEW_CFLAGS) $(CXXFLAGS) -c $< -o $@

$(BIN): $(OBJS) | $(OBJDIR)
	@echo "========================================"
	@echo " Building ElectroBench (all four scenes in one binary)"
	@echo " Platform: $(PLATFORM)"
	@echo "========================================"
ifeq ($(STATIC),1)
	$(CXX) $(CXXFLAGS) $(STATIC_LDFLAGS) $(OBJS) -o $@ $(LDLIBS)
else
	$(CXX) $(CXXFLAGS) $(OBJS) -o $@ $(LDLIBS)
endif

# ------------------------------------------------------------
# Clean
# ------------------------------------------------------------

.PHONY: clean
clean: clean-obsolete
	rm -rf $(BUILD)

# ------------------------------------------------------------
# Run
# ------------------------------------------------------------

.PHONY: run
run: $(BIN)
	./$(BIN)

# ------------------------------------------------------------
# AppImage (Linux x86_64, self-contained; assets are embedded)
# ------------------------------------------------------------

.PHONY: appimage
appimage: $(BIN)
	./packaging/build-appimage.sh

# ------------------------------------------------------------
# Windows portable ZIP (MSYS2 shell, self-contained; assets are embedded)
# ------------------------------------------------------------

.PHONY: windows-zip
windows-zip:
	./packaging/build-windows.sh

# ------------------------------------------------------------
# Info
# ------------------------------------------------------------

.PHONY: info
info:
	@echo "ElectroBench build configuration"
	@echo "---------------------------------"
	@echo "Platform : $(PLATFORM)"
	@echo "Compiler : $(CXX)"
	@echo "CXXFLAGS : $(CXXFLAGS)"
	@echo "Static   : $(STATIC)"
	@echo "Binary   : $(BIN)"
	@echo "Libraries: $(LDLIBS)"
