# Prueba mínima en tu Mac (fase 2)

> **Estado:** el usuario confirmó que esta prueba funciona en su Mac con macOS 10.13.6, FireWire integrado y cámara real. La aplicación completa (fases 3 y 4) se construye sobre este mismo núcleo; ver `README.md`.

Objetivo: comprobar en tu Mac con **macOS 10.13.6 + Xcode 10.1** que la sonda:

1. detecta la cámara FireWire,
2. captura **60 segundos en DV/Digital8** en un archivo `.dv` bruto,
3. captura **60 segundos en HDV** en un archivo `.m2t` bruto, y
4. valida ambos archivos sin modificarlos.

**No se continúa con las escenas ni con la interfaz hasta que confirmes que esta
prueba funciona.**

## 0. Preparar el Mac

Copia la carpeta `tapepreserve` al Mac (por ejemplo a `~/tapepreserve`) y abre
Terminal. Comprueba el entorno y compila:

```sh
cd ~/tapepreserve
sw_vers
xcodebuild -version
xcrun clang++ --version
make sonda
ls -l build/sonda
```

- `sw_vers` debe decir `10.13.6` (o 10.13.x).
- Si `make sonda` da un error, copia **todo** el texto del error y envíamelo tal cual;
  no lo resumas.

## 1. Detectar la cámara

1. Conecta la cámara al puerto FireWire integrado (MacBook Pro 2011 / Mac Pro).
2. Enciende la cámara, pon el selector en **VTR** o **PLAY/EDIT** (no cámara) y
   mete una cinta grabada.
3. Cierra iMovie, Final Cut, QuickTime, Premiere, dvrescue o cualquier otro
   programa que use vídeo.
4. Ejecuta:

```sh
./build/sonda list
./build/sonda info
```

Salida esperada (los valores concretos dependen de tu cámara):

```text
CÁMARAS / GRABADORAS FIREWIRE DETECTADAS: 1
  [0] <modelo de la cámara>
       Fabricante:      <fabricante>
       GUID:            0x...
       Formato (cap.):  DV   (o HDV / MPEG-TS)
       Subunidad cinta: sí   FCP: sí   Entradas/Salidas: .../1
       Conectada:       sí
```

En `info` debe aparecer además:

```text
Plug de salida 0: DV ...
Timecode actual:  HH:MM:SS.FF
```

(El timecode puede salir `--:--:--` si la cinta está en una zona en blanco.)

## 2. Captura de 60 segundos en DV/Digital8

1. Ponte al principio de una cinta **MiniDV o Digital8** grabada, en modo VTR.
2. Crea la carpeta de salida y ejecuta:

```sh
mkdir -p ~/PruebasCintas
./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_dv.dv
```

- La sonda envía AV/C **PLAY** al empezar y **STOP** al terminar; no hace falta pulsar
  play en la cámara, pero puedes hacerlo si tu cámara ignora el comando
  (`--no-control`).
- Espera a que termine sola (60 s). No expulses la cinta ni apagues la cámara.
- Nota: si la sonda ha tenido que iniciar la reproducción para detectar el formato (porque la cámara aún no lo reportaba), los primeros ~1,5 s pueden no quedar en el archivo. Es normal en esta prueba; la captura completa de cinta se diseñará sin esa pérdida.
- Al final debe imprimir `RESUMEN DE LA CAPTURA`, luego `VALIDACIÓN DE ARCHIVO`
  y `Código de validación: 0` (o 2 si hay advertencias).

Si `--formato auto` no detecta el formato, repite forzando:

```sh
./build/sonda capturar --segundos 60 --formato dv --salida ~/PruebasCintas/prueba_dv.dv
```

## 3. Captura de 60 segundos en HDV

1. Cambia a la cámara **HDV** y a una cinta HDV grabada, en modo VTR.
2. Ejecuta:

```sh
./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_hdv.m2t
```

Salida esperada (resumen):

```text
Formato a capturar: HDV — MPEG-2 TS bruto (se escribe .m2t sin modificar)
...
  Flujos:  video + audio (MPEG-1 Layer II) + AUX de timecode
  Vídeo:    1440x1080  25.00 fps  ~25000000 Mbit/s
...
RESUMEN DE LA CAPTURA
  Formato: HDV — MPEG-2 TS bruto (.m2t)
  Archivo: /Users/.../PruebasCintas/prueba_hdv.m2t
  Motivo de parada: duración alcanzada
  Duración medida: 60.0xx s
  Bytes escritos: ...
  Paquetes TS recibidos: ...
  Cuadros codificados: ...   GOPs: ...
  Errores de continuidad (CC): 0
  Flujos: video=sí audio=sí AUX-timecode=sí
...
VALIDACIÓN DE ARCHIVO
  Tipo: HDV (MPEG-2 Transport Stream bruto)
  ...
  SHA-256: ...
  Resultado: VÁLIDO
```

Si `--formato auto` no detecta el formato, repite con `--formato hdv`.

## 4. Validar y comprobar los archivos

```sh
ls -l ~/PruebasCintas/
./build/sonda validar ~/PruebasCintas/prueba_dv.dv
./build/sonda validar ~/PruebasCintas/prueba_hdv.m2t
shasum -a 256 ~/PruebasCintas/prueba_dv.dv ~/PruebasCintas/prueba_hdv.m2t
```

Comprobaciones concretas:

- `prueba_dv.dv` debe existir, pesar aproximadamente 200 MB (216 MB en NTSC/PAL a
  60 s) y validar como `DV (DIF bruto)` con `Resultado: VÁLIDO`.
- `prueba_hdv.m2t` debe existir, pesar aproximadamente 190 MB (187,5 MB a 25
  Mbit/s) y validar como `HDV (MPEG-2 Transport Stream bruto)` con
  `audio=sí` y `Resultado: VÁLIDO` (o advertencias si la cinta tiene daños).
- El SHA-256 impreso por `validar` debe coincidir con el de `shasum -a 256`.

## 5. Qué enviarme

Pega en el chat, tal cual, la salida completa de:

1. `sw_vers`, `xcodebuild -version`, `uname -m`
2. `make sonda` (si hay error, el error completo)
3. `./build/sonda list`
4. `./build/sonda info`
5. La captura DV completa (desde la línea del comando hasta el final)
6. La captura HDV completa (desde la línea del comando hasta el final)
7. `ls -l ~/PruebasCintas/` y `shasum -a 256 ~/PruebasCintas/*`

Si puedes, copia también a una carpeta compartida los primeros ~2 MB de cada
archivo para probar los parsers de escenas:

```sh
head -c 2000000 ~/PruebasCintas/prueba_dv.dv  > ~/PruebasCintas/muestra_dv.bin
head -c 2000000 ~/PruebasCintas/prueba_hdv.m2t > ~/PruebasCintas/muestra_hdv.bin
ls -l ~/PruebasCintas/muestra_*.bin
```

## Problemas frecuentes

| Síntoma | Qué revisar |
|---|---|
| `list` dice «No se encontró ningún dispositivo AV/C» | Cámara encendida y en modo VTR (no cámara), cable FireWire firme, probar otro cable/puerto, cerrar iMovie/Final Cut/QuickTime/Premiere |
| `info` dice «Apertura: FALLÓ» | Otro programa tiene tomada la cámara; sal de él. Si macOS pide permiso de cámara, acéptalo. No hace falta `sudo` |
| No se detecta el formato con `--formato auto` | Usa `--formato dv` o `--formato hdv`; algunos decks solo reportan el formato cuando ya están reproduciendo |
| La captura dura 60 s pero pesa 0 bytes | La cinta está en una zona en blanco o la cámara no está reproduciendo; rebobina/adelanta a zona grabada y repite |
| `validar` da `VÁLIDO CON ADVERTENCIAS` | Envíamelo igualmente: los errores de continuidad en HDV o cabeceras DV inválidas son datos reales de la cinta y hay que verlos |
| Error de compilación en `make sonda` | Copia el texto completo del error tal cual |
