# TapePreserve — Makefile para macOS 10.13 High Sierra (Intel x86_64)
#
# Requisitos: Xcode 10.1 o Command Line Tools 10.1 (clang++ de Apple LLVM 10.0).
#
# Objetivos:
#   make sonda    # -> build/sonda      (prueba mínima de hardware, fase 2)
#   make app      # -> build/TapePreserve.app (aplicación completa)
#   make instalador # -> build/TapePreserve-<versión>.dmg (en macOS)
#   make           # las dos cosas
#   make limpiar
#
# Fija x86_64 y macOS 10.13 como destino mínimo.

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

BUILD      := build
OBJ_DIR    := $(BUILD)/obj

# --- Sonda (fase 2) ---
SONDA_SRCS := $(wildcard third_party/AVCVideoServices/*.cpp) src/sonda_main.cpp src/dvmeta.cpp
SONDA_OBJS := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(SONDA_SRCS))
SONDA_BIN  := $(BUILD)/sonda

# --- Aplicación ---
DIV_SRCS   := src/dvmeta.cpp \
              src/nucleo/comun.cpp \
              src/nucleo/informe.cpp \
              src/nucleo/divisor.cpp
CORE_SRCS  := $(DIV_SRCS) \
              src/nucleo/vista_previa.cpp \
              src/nucleo/motor.cpp
UI_SRCS    := src/interfaz/Tema.mm \
              src/interfaz/VistaPreviaView.mm \
              src/interfaz/AppDelegate.mm \
              src/interfaz/main.mm
VENDOR_SRCS := $(wildcard third_party/AVCVideoServices/*.cpp)
APP_OBJS   := $(patsubst %.cpp,$(OBJ_DIR)/%.o,$(VENDOR_SRCS) $(CORE_SRCS)) \
              $(patsubst %.mm,$(OBJ_DIR)/%.o,$(UI_SRCS))
APP        := $(BUILD)/TapePreserve.app
APP_BIN    := $(APP)/Contents/MacOS/TapePreserve

# --- Pruebas automáticas del núcleo de división (sin cámara) ---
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

# Instalador DMG para macOS (debe ejecutarse en el Mac, después de 'make app').
instalador: app
	bash herramientas/crear_instalador.sh

# Instalador DMG + paquete .pkg (en macOS).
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
