# TapePreserve para Linux Mint

Portación de TapePreserve a **Linux Mint** (base Ubuntu/Debian, x86_64) usando
las herramientas nativas de FireWire de Linux:

- **libraw1394** + **libiec61883** para recibir el flujo isócrono bruto:
  - DV / Digital8 → `iec61883_dv_fb_*` → fotogramas DIF completos (`.dv`)
  - HDV → `iec61883_mpeg2_recv_*` → MPEG-2 Transport Stream de 188 bytes (`.m2t`)
- **libavc1394** / **rom1394** para descubrir la cámara y enviar los comandos
  AV/C de transporte (play, stop, pausa, rebobinar, adelantar, atrás).
- **GTK 3** para la interfaz gráfica, en español, con el mismo diseño oscuro y
  simplificado que en macOS.
- **ffmpeg** (opcional) para la vista previa en vivo, en un proceso aparte.

El maestro, las escenas y el informe se generan con el mismo núcleo C++14 que en
macOS (`src/nucleo/comun.*`, `divisor.*`, `informe.*`, `dvmeta.*`).

---

## 1. Requisitos

- Linux Mint (probado pensando en Mint 19/20/21/22, x86_64) con FireWire OHCI
  (`firewire-ohci`) y el dispositivo `/dev/fw0`.
- Paquetes de desarrollo:

```sh
sudo apt update
sudo apt install build-essential pkg-config \
                 libgtk-3-dev libraw1394-dev libiec61883-dev libavc1394-dev \
                 ffmpeg git
```

- Cámara/grabadora MiniDV, Digital8 o HDV encendida, en modo **VTR/PLAY** y con
  el cable FireWire conectado.
- Espacio en disco: ≈ 13 GB por hora de DV y ≈ 11,25 GB por hora de HDV a
  25 Mbit/s. Evita FAT32.
- La vista previa necesita `ffmpeg` (se instala arriba); si no está, la captura
  funciona igual.

### Comprobar FireWire y permisos

```sh
ls -l /dev/fw*
lsmod | grep firewire
groups
```

Debe existir `/dev/fw0`. Si no existe:

```sh
sudo modprobe firewire-ohci
ls -l /dev/fw*
```

Si `/dev/fw0` pertenece a `root:video` (habitual) y tu usuario no está en
`video`:

```sh
sudo usermod -aG video "$USER"
# cierra sesión y vuelve a entrar (o reinicia) para que surta efecto
```

También puedes crear una regla udev si tu distribución no da permisos al grupo
`video`:

```sh
echo 'KERNEL=="fw*", GROUP="video", MODE="0660"' | sudo tee /etc/udev/rules.d/60-firewire.rules
sudo udevadm control --reload-rules
sudo udevadm trigger
```

Cierra cualquier otro programa que esté usando la cámara (Kdenlive, Shotcut,
dvgrab, Kino, etc.).

---

## 2. Obtener el proyecto y compilar

```sh
git clone https://github.com/hacastro-ia/tapepreserve.git
cd tapepreserve
```

```sh
make probar     # pruebas del núcleo de división (DV/PAL/HDV sintéticos, sin cámara)
make sonda      # -> build/sonda        (CLI de diagnóstico y captura de prueba)
make app        # -> build/tapepreserve (aplicación GTK)
```

Si falta algún paquete, `pkg-config` o el compilador avisará con el nombre del
paquete que falta; instálalo con `sudo apt install ...`.

Para abrir la aplicación directamente:

```sh
./build/tapepreserve
```

---

## 3. Probar la cámara con la sonda (sin interfaz)

Con la cámara encendida, en modo VTR y con una cinta cargada:

```sh
./build/sonda list
./build/sonda info
```

Captura corta de prueba (60 s por defecto; guarda en `~/PruebasCintas`):

```sh
./build/sonda capturar --segundos 60 --formato auto --etiqueta prueba --destino ~/PruebasCintas
```

Opciones de `capturar`:

- `--segundos N`: duración de la prueba (60 por defecto).
- `--formato auto|dv|hdv`: detecta por AV/C o fuerza el formato.
- `--etiqueta X`: etiqueta de la cinta (nombre de carpeta).
- `--destino RUTA`: carpeta base de salida.
- `--puerto N`: número de puerto FireWire (0 = `/dev/fw0`).
- `--guid HEX`: elegir una cámara concreta.

Cuando termine, la salida indicará la carpeta de la cinta, el maestro, las
escenas y el informe.

---

## 4. Usar la aplicación gráfica

```sh
./build/tapepreserve
```

La ventana tiene el mismo diseño que la versión macOS:

- **CÁMARA**: modelo, fabricante/GUID, formato detectado (DV/Digital8 o HDV),
  estado de transporte y timecode.
- **TRANSPORTE**: `Rebobinar`, `Atrás`, `Parar`, `Pausa`, `Reproducir`,
  `Adelantar`. Con la captura en marcha, solo `Pausa/Reanudar` y `Detener`.
- **CINTA**: etiqueta, carpeta de destino (`Elegir…`), formato
  (`Automático → DV/Digital8 → HDV`), `● CAPTURAR CINTA` / `■ DETENER CAPTURA`,
  `Abrir carpeta` y `Volver a dividir`.
- **Monitor** de vista previa (640×360 máximo, se escala a 560×315 en Linux).
- **Tira LCD**: timecode, fecha/hora de grabación, duración, tamaño, libre en
  disco y errores (CC en HDV; DV corruptos/modo incorrecto en DV).
- **ESCENAS** y **REGISTRO**.

Flujo:

1. Conecta la cámara al FireWire, enciéndela en **VTR/PLAY** con una cinta
   grabada.
2. Elige la etiqueta, la carpeta de destino y el formato (Automático o manual).
3. Pulsa `● CAPTURAR CINTA`.
4. Al terminar la cinta, pulsa `■ DETENER CAPTURA`.
5. Espera a «Listo: captura y división terminadas.».

### Archivos generados

```text
<destino>/
└── <Etiqueta>_<AAAAMMDD-HHMMSS>/
    ├── maestro/
    │   └── MAESTRO_<Etiqueta>_<AAAAMMDD-HHMMSS>.dv | .m2t
    ├── escenas/
    │   ├── AAAA-MM-DD_HH-MM-SS.dv | .m2t
    │   └── ...
    ├── <Etiqueta>.cinta.json
    ├── informe_<Etiqueta>.txt
    ├── informe_<Etiqueta>.json
    └── captura.txt
```

- El **maestro** es la copia completa y sin modificar de la cinta. Se escribe en
  `.part` y se renombra al cerrar correctamente.
- Las **escenas** son copias literales de rangos de bytes del maestro:
  - DV: límite de fotograma DV (120000 o 144000 bytes).
  - HDV: límite de GOP (inicio de PES de vídeo con `sequence_header` o
    `GOP header`), copiando paquetes TS completos. Si hace falta, se anteponen
    los paquetes PAT y PMT originales del maestro, sin modificar ningún byte.
- **Volver a dividir** regenera las escenas desde el maestro, sin recapturar. Si
  la aplicación se reinició, pide elegir el archivo maestro `.dv`, `.m2t` o
  `.ts`.

---

## 5. Crear e instalar el paquete `.deb`

En Linux Mint, después de `make app`:

```sh
make instalador
```

Genera:

```text
build/tapepreserve_0.3.0_amd64.deb
```

Instalar:

```sh
sudo apt install ./build/tapepreserve_0.3.0_amd64.deb
```

Después aparece **TapePreserve** en el menú de aplicaciones y también se puede
ejecutar con:

```sh
tapepreserve
```

El paquete instala:

- `/usr/bin/tapepreserve`
- `/usr/share/applications/tapepreserve.desktop`
- `/usr/share/icons/hicolor/scalable/apps/tapepreserve.svg`
- documentación y licencias en `/usr/share/doc/tapepreserve/`

Dependencias del paquete: `libgtk-3-0`, `libraw1394-11`, `libiec61883-0`,
`libavc1394-0` (con alternativas `t64` para Ubuntu 24.04/Mint 22) y recomienda
`ffmpeg`.

---

## 6. Diferencias y limitaciones conocidas en Linux

- **Detectar formato automático**: en macOS se consulta el oPCR; en Linux se
  consulta por AV/C el modo de señal de salida (opcode `0x78`), el mismo método
  que usa `dvgrab`. Algunas cámaras pueden reportar DV estando en HDV o no
  responder: en ese caso elige `DV / Digital8` o `HDV` manualmente.
- Si la negociación CMP (`iec61883_cmp_connect`) falla, se intenta el canal
  broadcast 63. Si no llegan datos, comprueba que la cámara está en PLAY y que el
  cable/IRM funcionan.
- En HDV, el stream de metadatos de fecha/hora y timecode que se interpreta es
  el flujo AUX de Sony (el mismo que en macOS). Cámaras HDV JVC/Canon que no
  incluyan ese flujo no darán fecha/timecode: se capturará el vídeo igual y las
  escenas quedarán sin cortes automáticos.
- La duración de cada escena HDV es estimada; los rangos de bytes del maestro son
  exactos.
- La vista previa usa `ffmpeg`; si no está instalado, la captura y la división
  funcionan sin ella.
- Si el disco de destino es FAT32, se avisa; usa ext4, btrfs, xfs, etc.

---

## 7. Verificación realizada

En este entorno de desarrollo (Windows, sin Linux ni FireWire):

- `make probar` equivalente compilado con clang 22 (Zig) y ejecutado contra
  stubs de POSIX/CommonCrypto: **TODO OK (0 fallos)**. Cubre DV NTSC con
  3 escenas, DV PAL, HDV con 10 GOPs y 2 escenas, prefijo PAT/PMT, copia literal,
  re-división sin modificar el maestro y lectura de `captura.txt`.
- `src/nucleo/motor_linux.cpp` y `src/linux/sonda_linux.cpp`: compilados con
  clang contra las cabeceras reales de libraw1394, libiec61883 y libavc1394
  (objetivo Linux musl), **sin errores**.
- El **paquete GTK no se ha podido compilar ni ejecutar en un Linux real** desde
  esta máquina Windows. La interfaz GTK y la integración FireWire en Linux deben
  probarse en tu Linux Mint.

Si `make app` o `make sonda` da un error en tu Mint, envía el texto completo
del error tal cual para corregirlo.
