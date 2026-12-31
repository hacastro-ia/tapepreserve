# TapePreserve

Captura y preservación de cintas **MiniDV, Digital8 y HDV** por FireWire en
**macOS 10.13 High Sierra** (Intel x86_64) y **Linux Mint** (x86_64, GTK 3 + dvgrab + libraw1394/libavc1394), **sin recomprimir ni transcodificar**.

- **DV / Digital8** → DIF bruto en archivos `.dv`
- **HDV** → MPEG-2 Transport Stream bruto en archivos `.m2t` (vídeo + audio
  MPEG-1 Layer II + PSI/metadatos, tal como los entrega la cámara)

Cada cinta produce siempre un **maestro completo** y, a partir de él, **un clip
por escena** y un **informe**. El maestro no se modifica al dividir, así que las
escenas se pueden volver a generar sin recapturar.

---

## Estado

- **Fase 2 (sonda mínima `build/sonda`):** el usuario la compiló y probó en su
  Mac con macOS 10.13.6, FireWire integrado y cámara real: detección, captura de
  60 s en DV y 60 s en HDV y validación. Confirmado como funcional.
- **Fases 3 y 4 (escenas, informe y aplicación AppKit):** implementadas en este
  repositorio. El núcleo de división tiene pruebas automáticas (`make probar`).
  **La interfaz AppKit y la integración completa con cámara están pendientes de
  compilar y probar en el Mac del usuario**: este desarrollo se hizo desde Windows,
  sin macOS, Xcode ni FireWire.
- **Portación a Linux Mint (etapa 1: captura):** usa **dvgrab** para capturar
  (`-format raw` / `-format hdv`) y libraw1394/libavc1394 para detectar la
  cámara en cualquier `/dev/fw*` y controlar el transporte en reposo. Código en
  `src/nucleo/motor_linux.cpp`, `src/nucleo/dvgrab_util.*`,
  `src/linux/main_gtk.cpp`, `src/linux/sonda_linux.cpp`,
  `herramientas/crear_deb.sh` y `herramientas/configurar_firewire.sh`. Ver
  `docs/LINUX_MINT.md`. El núcleo común y el motor Linux se compilaron con clang
  contra las cabeceras reales de las bibliotecas; la interfaz GTK y la captura
  real con dvgrab están pendientes de probar en un Linux Mint real.

Documentación adicional:
- `docs/ARQUITECTURA.md` — decisiones técnicas, versiones, riesgos (macOS).
- `docs/PRUEBA_MINIMA.md` — pasos y criterios de la sonda de 60 s en macOS.
- `docs/LINUX_MINT.md` — **portación a Linux Mint**, dependencias, compilación, `.deb` y uso.
- `LICENCIAS.md` — licencias de terceros.

---

## Requisitos

> Para **Linux Mint**, los requisitos, dependencias (`apt install`), permisos de
> FireWire, compilación y paquete `.deb` están en [`docs/LINUX_MINT.md`](docs/LINUX_MINT.md).

- Mac Intel con **macOS 10.13 High Sierra** (probado en 10.13.6) y **FireWire
  integrado** (MacBook Pro 2011, Mac Pro, etc.).
- **Xcode 10.1** o **Command Line Tools 10.1** (última versión que corre en
  10.13.6; Swift 4.2.1). El proyecto fija `-arch x86_64` y
  `-mmacosx-version-min=10.13`.
- Cámara/grabadora MiniDV, Digital8 o HDV con FireWire, encendida y en modo
  VTR/PLAY.
- Espacio libre: un minuto de DV ocupa ≈ 216 MB (≈ 13 GB/h); un minuto de HDV a
  25 Mbit/s ≈ 187 MB (≈ 11,25 GB/h). Evita FAT32 (límite de 4 GB por archivo).
- **Opcional para la vista previa:** un `ffmpeg` x86_64 ejecutable compatible
  con 10.13. Sin él, la captura funciona igual.

---

## Compilar

```sh
cd ~/tapepreserve        # o la carpeta donde copies el proyecto en el Mac
xcodebuild -version      # debe ser Xcode 10.1 o CLT 10.1
xcrun clang++ --version
sw_vers                   # 10.13.x

make probar              # pruebas del núcleo de división (sin cámara)
make sonda                # build/sonda      (prueba mínima de hardware)
make app                  # build/TapePreserve.app
make                       # sonda + app
make abrir                # abre build/TapePreserve.app
```

El Makefile usa `xcrun clang++`, `-std=c++14`, `-arch x86_64` y
`-mmacosx-version-min=10.13`. No necesita CocoaPods, Homebrew ni Swift.

---

## Crear un instalador para Mac

El instalador se construye **en el Mac**, después de compilar la aplicación (no se
puede generar el binario `.app` desde Windows):

```sh
cd ~/tapepreserve
make app
make instalador        # -> build/TapePreserve-0.4.0.dmg   (recomendado)
# o, si además quieres un paquete .pkg para el Instalador de macOS:
make paquete           # -> build/TapePreserve-0.2.0.dmg + build/TapePreserve-0.2.0.pkg
```

`make instalador` ejecuta `herramientas/crear_instalador.sh`, que:

1. Firma la app en modo ad-hoc (`codesign --sign -`), suficiente para High Sierra.
2. Crea un DMG con `TapePreserve.app`, un acceso directo a `Aplicaciones` y un
   `LEEME.txt` con instrucciones.
3. Verifica el DMG con `hdiutil verify`.

`make paquete` añade un `.pkg` creado con `pkgbuild` que instala la aplicación en
`/Applications`.

### Instalar en el Mac

1. Copia `build/TapePreserve-0.2.0.dmg` al Mac.
2. Doble clic para abrir el DMG.
3. Arrastra `TapePreserve.app` a `Aplicaciones`.
4. La primera vez: abre `Aplicaciones`, haz clic derecho sobre `TapePreserve` y
   elige **Abrir** (High Sierra avisa por ser una firma ad-hoc de desarrollador no
   identificado). Después se abre con doble clic normal.

Si usas el `.pkg`, basta con doble clic en `TapePreserve-0.2.0.pkg` y seguir el
Instalador; la aplicación queda en `/Applications/TapePreserve.app`.

> **Estado:** el script y los objetivos `make instalador` / `make paquete` están
> preparados y revisados sintácticamente, pero el DMG final debe generarse en el
> Mac cuando la app compile allí. En este entorno Windows no hay `hdiutil` ni
> `codesign`.

---

## Usar la aplicación

1. Conecta la cámara al puerto FireWire integrado, enciéndela, pon el selector en
   **VTR/PLAY** e inserta una cinta grabada.
2. Cierra iMovie, Final Cut, QuickTime, Premiere, dvrescue o cualquier otro
   programa que pueda estar usando la cámara.
3. Abre `build/TapePreserve.app`.
4. En el panel **CÁMARA** deben aparecer el modelo, el fabricante, el formato
   detectado (DV / Digital8 o HDV) y el estado. Se actualiza cada pocos segundos.
5. Elige la **etiqueta de la cinta**, la **carpeta de destino** (botón
   `Elegir…`) y el **formato** (el botón alterna `Automático → DV / Digital8 →
   HDV`). Con `Automático` se consulta el plug de salida (oPCR) de la cámara.
6. Con la captura parada puedes usar el transporte:
   `Rebobinar`, `Atrás`, `Parar`, `Pausa`, `Reproducir`, `Adelantar`.
7. Pulsa `● CAPTURAR CINTA`. La aplicación envía AV/C PLAY, empieza a escribir
   el maestro y muestra en vivo timecode, fecha/hora de grabación, duración,
   tamaño, velocidad, espacio libre y errores.
   - Durante la captura, `Pausa` / `Reanudar` pausan o reanudan la cinta y
     `■ DETENER CAPTURA` termina. Rebotinar/adelantar se deshabilitan mientras
     se captura para no romper el flujo.
8. Cuando la cinta termine, pulsa `■ DETENER CAPTURA`. Espera a que aparezca
   «Listo: captura y división terminadas.»: el maestro se cierra, se generan las
   escenas y el informe.
9. `Abrir carpeta` abre la carpeta de la cinta. `Volver a dividir` vuelve a
   generar las escenas desde el maestro sin recapturar (si la app se reinició,
   pide elegir el archivo maestro `.dv`, `.m2t` o `.ts`).

### Notas importantes durante la captura

- La captura se escribe primero en `<maestro>.part` y solo se renombra al cerrar
  correctamente. Si se interrumpe, el `.part` sirve para recuperar lo capturado.
- Si con `Automático` el formato no se reporta, la app arranca brevemente la
  reproducción para detectarlo y lo avisa en el registro: en ese caso los primeros
  ~1,5 s pueden no quedar en el archivo. Para evitarlo, pon la cinta en PLAY un
  momento antes o elige `DV / Digital8` o `HDV` manualmente.
- No se para automáticamente por silencio: así no se corta una cinta con líder en
  blanco. La cinta se da por terminada cuando tú pulsas `Detener`.

---

## Dónde se guarda todo

```text
<destino>/
└── <Etiqueta>_<AAAAMMDD-HHMMSS>/
    ├── maestro/
    │   └── MAESTRO_<Etiqueta>_<AAAAMMDD-HHMMSS>.dv | .m2t   (copia completa, intacta)
    ├── escenas/
    │   ├── 2005-07-14_18-32-05.dv | .m2t                   (escena 1)
    │   ├── 2005-07-14_18-45-10.dv | .m2t                   (escena 2)
    │   └── ...                                              (_002 si se repite nombre)
    ├── <Etiqueta>.cinta.json                               (manifiesto de la cinta)
    ├── informe_<Etiqueta>.txt                              (informe legible)
    ├── informe_<Etiqueta>.json                             (informe máquina)
    └── captura.txt                                          (datos de la captura para redivisiones)
```

Las rutas del manifiesto usan el formato de la cinta: `.dv` para DV/Digital8 y
`.m2t` para HDV.

---

## Cómo se detectan las escenas y se corta sin recodificar

### Detección (metadatos, no imagen)

- **DV / Digital8:** se lee fotograma a fotograma el flujo DIF:
  - fecha y hora de grabación de los packs VAUX `0x62` (fecha) y `0x63` (hora);
  - timecode del pack de subcódigo `0x13`.
- **HDV:** se lee el MPEG-2 TS y el flujo privado AUX de Sony
  (`stream_type 0xA1`, respaldo `0xA0`), que lleva fecha/hora y timecode.

Se abre una escena nueva cuando:

- la fecha/hora de grabación retrocede o avanza más de **2 s** por encima de lo
  que debería haber avanzado según los fotogramas recibidos; o
- el timecode retrocede o salta más de **1 + 2 fotogramas** respecto a lo
  esperado (incluye reinicios a `00:00:00:00`).

Ambos valores son configurables en `tp::OpcionesDivision`. Los fotogramas sin
metadatos no generan cortes por sí mismos. El nombre de cada clip es la fecha y
hora de grabación (`AAAA-MM-DD_HH-MM-SS`); si no hay fecha se usa
`TC-HH-MM-SS-FF` y, si tampoco hay timecode, `sin-fecha`.

### Corte sin recodificar

- **DV:** cada escena es un rango contiguo de bytes del maestro alineado a un
  fotograma DV completo (120000 bytes en 525/60, 144000 en 625/50).
- **HDV:** cada escena es un rango contiguo de paquetes TS de 188 bytes que empieza
  en un inicio de PES de vídeo que contiene un `sequence_header` o un
  `GOP header` (frontera de GOP válida), nunca a mitad de GOP. Para que cada
  escena sea reproducible por sí sola, delante se copian los paquetes PAT y PMT
  originales (copias literales de paquetes del propio maestro; no se modifica
  ningún byte).
- El maestro nunca se reescribe. El manifiesto guarda, por escena, el
  `offset_maestro`, los `bytes`, los offsets de PAT/PMT si los hay y el
  SHA-256 del archivo resultante.

### Limitaciones conocidas

- Los metadatos HDV de tapecap son los de las cámaras **Sony** (flujo AUX). Si tu
  cámara HDV es JVC o Canon, habrá que añadir el parser de timecode en el
  `user_data` del GOP.
- La duración por escena en HDV es estimada (el maestro sí tiene la duración por
  `picture_header`, y los rangos se reportan en bytes exactos).
- Algunos decks no aceptan el comando AV/C de pausa; la app lo indica en el
  registro.

---

## Informe de la cinta

`informe_<Etiqueta>.txt` incluye:

- Maestro: ruta, tamaño, SHA-256, duración, formato, resolución/fps, fecha/hora y
  timecode de inicio y fin, streams HDV detectados (vídeo, audio, AUX),
  paquetes TS y errores de sincronismo.
- Captura: dispositivo y GUID, inicio/fin, motivo de parada, bytes escritos,
  espacio libre antes y después, errores/cuadros perdidos (DV corruptos, DV con
  modo incorrecto, errores de continuidad CC en HDV).
- Escenas: número, archivo, fecha/hora de grabación, timecode inicio/fin,
  duración, tamaño, GOPs o fotogramas, causa del corte, rango exacto en el
  maestro, prefijo PAT/PMT si existe y SHA-256.
- Parámetros de división y avisos.

El mismo contenido estructurado está en `<Etiqueta>.cinta.json` e
`informe_<Etiqueta>.json`.

---

## Vista previa en vivo

La vista previa es opcional y está aislada de la captura:

- La captura copia datos brutos a una cola acotada de 8 MB sin bloquear. Si la
  cola está llena, se descartan datos **solo de la vista previa**.
- Un proceso `ffmpeg` aparte decodifica DV o MPEG-TS y entrega fotogramas
  reducidos de **640×360** que se dibujan en el monitor.
- Si `ffmpeg` no está, la aplicación lo indica en el registro y la captura sigue
  normal.
- Búsqueda de `ffmpeg`: variable `TAPEPRESERVE_FFMPEG`, luego
  `/usr/local/bin/ffmpeg`, `/opt/local/bin/ffmpeg`, `/opt/homebrew/bin/ffmpeg`,
  `/usr/bin/ffmpeg` y por último `PATH`.

---

## Diseño: más sencillo y ligero para una máquina antigua

La interfaz se ha reducido a lo esencial, sin animaciones, sin blur/vibrancy y
sin jerarquías de capas complejas:

- Una sola ventana con dos columnas: controles a la izquierda; monitor, tira LCD,
  escenas y registro a la derecha.
- La interfaz se refresca solo 5 veces por segundo (`NSTimer` de 0,2 s); la
  captura corre en su propio hilo y no toca AppKit.
- Paleta tomada de **Video Lab** (`C:\Users\hami\AppData\Local\Programs\VideoLab\runtime\ui\theme.py`)
  y **FAULT** (`C:\Users\hami\fault\FAULT.html`):
  - fondo `#111214`, panel `#191a1d`, tarjeta `#24262a`, borde `#303236`
  - texto `#e8e9e6`, atenuado `#b5b6be`, tenue `#94969e`
  - acento verde `#39ff88`, violeta `#b49aff`, ámbar `#ffbf68`, peligro `#ff7887`
  - pocillo del monitor `#0b0b0c`
  - fuente del sistema (San Francisco en 10.13) y monoespaciada Menlo para
    telemetría; etiquetas micro en mayúsculas de 9 pt.
- Se conservan la estética oscura y el acento verde de Video Lab/FAULT, pero con
  menos paneles, texto más grande y únicamente controles estándar de AppKit.

Toda la interfaz está en español.

---

## Sonda de línea de comandos (fase 2)

```sh
./build/sonda list
./build/sonda info
./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_dv.dv
./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_hdv.m2t
./build/sonda validar ~/PruebasCintas/prueba_dv.dv
./build/sonda validar ~/PruebasCintas/prueba_hdv.m2t
```

`validar` devuelve `0` = válido, `2` = válido con advertencias, `1` = inválido.
Ver `docs/PRUEBA_MINIMA.md` para el detalle.

---

## Pruebas automáticas del núcleo

```sh
make probar
```

`tests/prueba_nucleo.cpp` genera flujos sintéticos y comprueba, sin cámara:

- DV NTSC de 225 fotogramas con tres escenas: cambio de fecha/hora + timecode
  reiniciado, y reinicio solo de timecode.
- DV PAL de 60 fotogramas (tamaño de fotograma 144000).
- HDV TS con 10 GOPs y dos escenas: detección de streams, corte en frontera de
  GOP, prefijo PAT/PMT literal, alineación a 188 bytes y copia byte a byte.
- Re-división sin modificar el maestro (SHA-256 antes y después), y lectura de
  `captura.txt`.

---

## Verificación: qué se ha probado y qué falta

Probado en este entorno de desarrollo (Windows, sin macOS, Linux ni FireWire):

- `tests/prueba_nucleo.cpp` compilado con clang 22 (Zig) contra shims de POSIX:
  **todos los casos OK**, incluida la verificación del SHA-256 propio frente a
  `hashlib` de Python.
- Compilación de sintaxis de `src/nucleo/motor.cpp` y
  `src/nucleo/vista_previa.cpp` contra un stub mínimo de AVCVideoServices:
  **OK**.
- `src/sonda_main.cpp` compilado y su comando `validar` ejecutado sobre flujos DV
  y HDV sintéticos: **VÁLIDO**.
- **Linux:** `src/nucleo/motor_linux.cpp`, `src/linux/sonda_linux.cpp` y todo el
  núcleo común compilados con clang contra las cabeceras reales de libraw1394,
  libavc1394 para objetivos Linux glibc y musl: **sin errores**.
- La fase 2 (`build/sonda`) fue probada por el usuario en su Mac con macOS
  10.13.6 y cámara real: **confirmada como funcional**.

Pendiente de probar en hardware real (no se puede hacer desde Windows):

- **macOS:** `make app` con Xcode 10.1 / SDK 10.14 y arranque de la interfaz
  AppKit.
- **Linux Mint:** `make app` con GTK 3, arranque de la interfaz GTK y captura con
  cámara real usando **dvgrab** (incluida la cámara en `/dev/fw1`).
- Captura completa de una cinta real desde la app, con pausa, vista previa y
  detección de cámara (en ambas plataformas).
- Vista previa con `ffmpeg` concreto en cada sistema.
- Metadatos HDV de cámaras que no sean Sony.

---

## Licencias

Ver `LICENCIAS.md`. Resumen:
- `tapecap` (orquestación de captura AV/C y detección de formato): **MIT**.
- `dvmeta` (portado de `iina-dv-timecode`): **MIT**.
- `third_party/AVCVideoServices`: código de ejemplo de Apple (FireWire SDK 26),
  licencia de ejemplo de Apple que permite redistribuir conservando los avisos.

En macOS no se usa dvgrab ni bibliotecas que no funcionen en High Sierra; en Linux
Mint la captura se hace con el `dvgrab` nativo.
