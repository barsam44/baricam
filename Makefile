# Aero Camera — Makefile (host build, x86_64 testing)
# i386/AppImage builds are done via docker-i386/

VALAC      ?= valac
CXX        ?= g++
PKG_CONFIG ?= pkg-config

GTK_CFLAGS   := $(shell $(PKG_CONFIG) --cflags gtk+-3.0)
GTK_LIBS     := $(shell $(PKG_CONFIG) --libs gtk+-3.0)
OPENCV_CFLAGS:= $(shell $(PKG_CONFIG) --cflags opencv5)
# Only link the 4 modules we use (avoids pulling in vtk via opencv_viz)
OPENCV_LIBS  := -lopencv_videoio -lopencv_imgcodecs -lopencv_imgproc -lopencv_core
GLIB_LIBS    := $(shell $(PKG_CONFIG) --libs gmodule-2.0)

# Prefix every link flag with -X so valac forwards each to the C compiler
GTK_LIBS_X     := $(foreach lib,$(GTK_LIBS),-X $(lib))
OPENCV_LIBS_X  := $(foreach lib,$(OPENCV_LIBS),-X $(lib))
GLIB_LIBS_X    := $(foreach lib,$(GLIB_LIBS),-X $(lib))

SRC      = src
OUT      = aero-camera
VAPI     = $(SRC)/cameracore.vala
CCORE    = $(SRC)/cameracore.cpp
CCORE_O  = $(SRC)/cameracore.o
MAIN     = $(SRC)/main.vala

THEME_DIR = data/themes

.PHONY: all clean install run themes package

all: $(OUT)

# Compile the C++ OpenCV wrapper (g++ -> object)
$(CCORE_O): $(CCORE) $(SRC)/cameracore.h
	$(CXX) -c $(CCORE) -o $@ $(OPENCV_CFLAGS) $(GTK_CFLAGS) -std=c++17

# Build Vala -> C -> binary, link the C++ wrapper object
$(OUT): $(CCORE_O) $(MAIN) $(VAPI)
	$(VALAC) --pkg gtk+-3.0 --pkg gmodule-2.0 --pkg gio-2.0 --pkg cairo \
	         $(VAPI) $(MAIN) \
	         -o $@ \
	         -X $(CCORE_O) \
	         $(GTK_LIBS_X) \
	         $(OPENCV_LIBS_X) \
	         $(GLIB_LIBS_X) \
	         -X -lstdc++

run: $(OUT)
	./$(OUT)

clean:
	rm -f $(CCORE_O) $(OUT) $(SRC)/*.c
	# Note: src/cameracore.h is a source file, not deleted by clean

# Copy theme CSS next to binary so relative paths resolve at runtime
themes:
	@echo "Themes live in $(THEME_DIR)/ — run from project root or set working dir."

help:
	@echo "Targets: all run clean themes help"
	@echo "  i386 AppImage: see docker-i386/README"
