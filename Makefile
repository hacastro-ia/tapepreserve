# TapePreserve — Makefile multiplataforma (macOS 10.13 High Sierra / Linux Mint)
#
# Uso en macOS 10.13 (Xcode 10.1 o Command Line Tools 10.1):
#   make probar       # pruebas del núcleo (sin cámara)
#   make sonda        # -> build/sonda (prueba mínima FireWire con AVCVideoServices)
#   make app          # -> build/TapePreserve.app
#   make instalador   # -> build/TapePreserve-<versión>.dmg
#   make paquete      # -> .dmg + .pkg
#
# Uso en Linux Mint (GTK 3, libraw1394, libiec61883, libavc1394):
#   sudo apt install build-essential pkg-config libgtk-3-dev libraw1394-dev libiec61883-dev libavc1394-dev ffmpeg
#   make probar       # pruebas del núcleo (sin cámara)
#   make sonda        # -> build/sonda (prueba de cámara sin interfaz)
#   make app          # -> build/tapepreserve
#   make instalador   # -> build/tapepreserve_<versión>_<arch>.deb
#   make limpiar

UNAME_S := $(shell uname -s)
VERSION := $(shell cat VERSION 2>/dev/null || echo 0.3.0)
BUILD   := build
OBJ_DIR := $(BUILD)/obj

# ===========================================================================
#  macOS (10.13 High Sierra, Intel x86_64)
# ===========================================================================
ifeq ($(UNAME_S),Darwin)

CXX        := xcrun clang++
ARCHS      ?= -arch x86_64
MIN        ?= -mmacosx-version-min=10.13
STD        ?= -std=c++14
OPT        ?= -O2
OBJCFLAGS  := -fobjc-arc

WARN       := -Wall \
              -Wno-deprecated-declarations \
              -Wno-invalid-source-encoding \
              -Wno-unused-variable \
              -Wno-unused-private-field \
              -Wno-unused-function \
              -Wno-writable-strings \
              -Wno-format-security

INCLUDES   := -Ithird_party/AVCVideoServices -Isrc
FRAMEWORKS := -framework IOKit -framework CoreFoundation -framework CoreServices
FRAMEWORKS_APP := $(FRAMEWORKS) -framework AppKit -framework Foundation -framework QuartzCore

CXXFLAGS   := $(ARCHS) $(MIN) $(STD) $(OPT) $(WARN) $(INCLUDES)

VENDOR_SRCS := $(wildcard third_party/AVCVideoServices/*.cpp)
DIV_SRCS    := src/dvmeta.cpp \
               src/nucleo/sha256.cpp \
               src/nucleo/comun.cpp \
               src/nucleo/informe.cpp \
               src/nucleo/divisor.cpp \
               src/nucleo/dvgrab_util.cpp \
               src/nucleo/analizador.cpp
CORE_SRCS   := $(DIV_SRCS) \
               src/nucleo/vista_previa.cpp \
               src/nucleo/motor.cpp
UI_SRCS     := src/interfaz/Tema.mm \
               src/interfaz/VistaPreviaView.mm \
               src/interfaz/AppDelegate.mm \
               src/interfaz/main.mm

SONDA_SRCS := $(VENDOR_SRCS) src/sonda_main.cpp $(DIV_SRCS)
SONDA_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(SONDA_SRCS))
SONDA_BIN  := $(BUILD)/sonda

APP_OBJS   := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(VENDOR_SRCS) $(CORE_SRCS)) \
              $(patsubst %.mm,$(OBJ_DIR)/%.o,$(UI_SRCS))
APP        := $(BUILD)/TapePreserve.app
APP_BIN    := $(APP)/Contents/MacOS/TapePreserve

TEST_SRCS  := tests/prueba_nucleo.cpp $(DIV_SRCS)
TEST_OBJS  := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(TEST_SRCS))
TEST_BIN   := $(BUILD)/prueba_nucleo

.PHONY: all sonda app limpiar clean abrir probar instalador paquete

all: sonda app

sonda: $(SONDA_BIN)

$(SONDA_BIN): $(SONDA_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(ARCHS) $(MIN) $(FRAMEWORKS) -o $@ $(SONDA_OBJS)
	@echo "Compilado: $@"

app: $(APP_BIN)
	@mkdir -p $(APP)/Contents/Resources
	cp resources/Info.plist $(APP)/Contents/Info.plist
	@echo "Aplicación lista: $@"

$(APP_BIN): $(APP_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(ARCHS) $(MIN) $(FRAMEWORKS_APP) -o $@ $(APP_OBJS)
	@echo "Compilado: $@"

$(OBJ_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ_DIR)/%.o: %.mm
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(OBJCFLAGS) -c $< -o $@

abrir: app
	open $(APP)

instalador: app
	bash herramientas/crear_instalador.sh

paquete: app
	bash herramientas/crear_instalador.sh --pkg

probar: $(TEST_BIN)
	./$(TEST_BIN) $(BUILD)/pruebas

$(TEST_BIN): $(TEST_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) $(ARCHS) $(MIN) -o $@ $(TEST_OBJS)
	@echo "Compilado: $@"

limpiar:
	rm -rf $(BUILD)

clean: limpiar

# ===========================================================================
#  Linux Mint (GTK 3, libraw1394, libiec61883, libavc1394)
# ===========================================================================
else

CXX        := g++
STD        ?= -std=c++14
OPT        ?= -O2

WARN       := -Wall \
              -Wno-unused-variable \
              -Wno-unused-function \
              -Wno-format-security

PKGS       := gtk+-3.0 libraw1394 libiec61883 libavc1394
PKG_CFLAGS := $(shell pkg-config --cflags $(PKGS) 2>/dev/null)
PKG_LIBS   := $(shell pkg-config --libs $(PKGS) 2>/dev/null)

INCLUDES   := -Isrc
CXXFLAGS   := $(STD) $(OPT) $(WARN) $(INCLUDES) $(PKG_CFLAGS) -pthread
LDFLAGS    := $(PKG_LIBS) -pthread

DIV_SRCS   := src/dvmeta.cpp \
              src/nucleo/sha256.cpp \
              src/nucleo/comun.cpp \
              src/nucleo/informe.cpp \
              src/nucleo/divisor.cpp \
               src/nucleo/dvgrab_util.cpp \
               src/nucleo/analizador.cpp
CORE_SRCS  := $(DIV_SRCS) \
              src/nucleo/vista_previa.cpp \
              src/nucleo/motor_linux.cpp

APP_SRCS   := src/linux/main_gtk.cpp
APP_OBJS   := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(CORE_SRCS) $(APP_SRCS))
APP_BIN    := $(BUILD)/tapepreserve

SONDA_SRCS := src/linux/sonda_linux.cpp $(CORE_SRCS)
SONDA_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(SONDA_SRCS))
SONDA_BIN  := $(BUILD)/sonda

TEST_SRCS  := tests/prueba_nucleo.cpp $(DIV_SRCS)
TEST_OBJS  := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(TEST_SRCS))
TEST_BIN   := $(BUILD)/prueba_nucleo

.PHONY: all sonda app limpiar clean probar instalador deb

all: sonda app

sonda: $(SONDA_BIN)

$(SONDA_BIN): $(SONDA_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) -o $@ $(SONDA_OBJS) $(LDFLAGS)
	@echo "Compilado: $@"

app: $(APP_BIN)

$(APP_BIN): $(APP_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) -o $@ $(APP_OBJS) $(LDFLAGS)
	@echo "Compilado: $@"

$(OBJ_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

probar: $(TEST_BIN)
	./$(TEST_BIN) $(BUILD)/pruebas

$(TEST_BIN): $(TEST_OBJS)
	@mkdir -p $(dir $@)
	$(CXX) -o $@ $(TEST_OBJS)
	@echo "Compilado: $@"

instalador: app
	bash herramientas/crear_deb.sh

deb: instalador

limpiar:
	rm -rf $(BUILD)

clean: limpiar

endif
