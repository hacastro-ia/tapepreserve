#!/bin/bash
#
# crear_instalador.sh — construye un instalador macOS para TapePreserve.
#
# Uso (desde la raíz del proyecto o desde cualquier sitio):
#   bash herramientas/crear_instalador.sh          # solo DMG (recomendado)
#   bash herramientas/crear_instalador.sh --pkg    # DMG + paquete .pkg
#
# Requiere haber compilado antes la aplicación:  make app
# Solo funciona en macOS (usa hdiutil, codesign, pkgbuild).
#
set -euo pipefail

RAIZ="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$RAIZ"

HACER_PKG=0
for arg in "$@"; do
    case "$arg" in
        --pkg) HACER_PKG=1 ;;
        -h|--help)
            echo "Uso: bash herramientas/crear_instalador.sh [--pkg]"
            exit 0
            ;;
        *)
            echo "error: opción desconocida: $arg" >&2
            exit 2
            ;;
    esac
done

if [ "$(uname -s)" != "Darwin" ]; then
    echo "error: este script genera un instalador de macOS y solo puede ejecutarse en macOS (necesita hdiutil/codesign)." >&2
    exit 1
fi

APP="build/TapePreserve.app"
BIN="${APP}/Contents/MacOS/TapePreserve"
if [ ! -x "$BIN" ]; then
    echo "error: no existe ${BIN}." >&2
    echo "       Compila primero la aplicación en el Mac con:  make app" >&2
    exit 1
fi

VERSION="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' resources/Info.plist 2>/dev/null || echo '0.2.0')"
if [ -z "$VERSION" ]; then VERSION="0.2.0"; fi

echo "== TapePreserve ${VERSION}: preparando instalador =="

# Firma ad-hoc: no es una firma de desarrollador Apple, pero evita avisos
# innecesarios y es lo único posible sin una cuenta de desarrollador en 10.13.
if command -v codesign >/dev/null 2>&1; then
    echo "-- Firma ad-hoc de la aplicación..."
    codesign --force --deep --sign - "$APP" 2>/dev/null || echo "   (aviso: no se pudo firmar; la app sigue siendo ejecutable con clic derecho > Abrir)"
fi

STAGE="build/dmg_stage"
rm -rf "$STAGE"
mkdir -p "$STAGE"
cp -R "$APP" "$STAGE/TapePreserve.app"
ln -s /Applications "$STAGE/Aplicaciones"

cat > "$STAGE/LEEME.txt" <<'EOF'
TapePreserve
=============

Instalación:
  1. Arrastra TapePreserve.app a la carpeta "Aplicaciones" (icono de al lado).
  2. La primera vez, abre Aplicaciones, haz clic derecho sobre TapePreserve
     y elige "Abrir". macOS 10.13 puede avisar de que la aplicación es de un
     desarrollador no identificado: pulsa "Abrir" otra vez.
  3. A partir de ahí se abre normalmente con doble clic.

Notas:
  - Aplicación nativa para macOS 10.13 High Sierra (Intel x86_64).
  - La vista previa necesita ffmpeg (opcional); sin él la captura funciona igual.
  - El maestro y las escenas se guardan en la carpeta que elijas dentro de la app.
EOF

DMG="build/TapePreserve-${VERSION}.dmg"
echo "-- Creando ${DMG}..."
rm -f "$DMG"
hdiutil create -volname "TapePreserve ${VERSION}" -srcfolder "$STAGE" -ov -format UDZO "$DMG" >/dev/null
hdiutil verify "$DMG" >/dev/null
echo "   OK: ${DMG}"

if [ "$HACER_PKG" -eq 1 ]; then
    PKGROOT="build/pkg_root"
    rm -rf "$PKGROOT"
    mkdir -p "$PKGROOT/Applications"
    cp -R "$APP" "$PKGROOT/Applications/TapePreserve.app"
    PKG="build/TapePreserve-${VERSION}.pkg"
    echo "-- Creando paquete ${PKG}..."
    rm -f "$PKG"
    pkgbuild --root "$PKGROOT" --install-location "/" \
             --identifier "com.hacastro.tapepreserve" --version "$VERSION" \
             "$PKG" >/dev/null
    echo "   OK: ${PKG}"
    echo "   Para instalarlo: doble clic en el .pkg y sigue el Instalador."
fi

echo
echo "Listo."
echo "  Instalador DMG:  $RAIZ/${DMG}"
echo "  Instala: abre el DMG y arrastra TapePreserve.app a Aplicaciones."
echo "  Primera apertura en High Sierra: clic derecho sobre la app > Abrir."
