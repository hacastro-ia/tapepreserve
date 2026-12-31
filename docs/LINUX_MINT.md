# TapePreserve para Linux Mint

Portación de TapePreserve a **Linux Mint** (base Ubuntu/Debian, x86_64) usando
herramientas nativas de Linux:

- **dvgrab** para la captura (obligatorio): `-format raw` para DV/Digital8 y
  `-format hdv` para HDV.
- **libraw1394 / rom1394** para detectar la cámara en cualquier `/dev/fw*`
  (no se asume `/dev/fw1`) y **libavc1394** para los controles de transporte
  cuando no se está capturando.
- **GTK 3** para la interfaz en español, con el diseño oscuro y simplificado de
  Video Lab / FAULT.
- **ffmpeg** (opcional) para la vista previa en vivo, en un proceso aparte.

El maestro, las escenas y el informe usan el mismo núcleo C++14 que en macOS
(`src/nucleo/comun.*`, `divisor.*`, `informe.*`, `dvmeta.*`).

---

## Estado por etapas

La portación sigue el orden pedido: captura, división de escenas, controles y
vista previa, y por último diseño.

1. **Etapa 1 — Captura con dvgrab (implementada, pendiente de probar en tu Mint):**
   detección de cámara en todos los `/dev/fw*`, captura con dvgrab en modo
   interactivo, maestro único `.dv`/`.m2t`, estadísticas en vivo leyendo el
   maestro en crecimiento, vista previa opcional desde ese mismo archivo,
   aviso previo de espacio libre, informe y script de permisos udev.
2. **Etapa 2 — División de escenas (pendiente de pulir):** renombrar escenas
   como `<Etiqueta>_escena-001_<AAAA-MM-DD_HH-MM-SS>.<dv|m2t>`, `SHA256SUMS.txt`
   y ajustes del informe.
3. **Etapa 3 — Controles y vista previa (pendiente de pulir):** controles por
   teclas de dvgrab durante la captura y vista previa final con ffmpeg.
4. **Etapa 4 — Diseño e instalador (pendiente de pulir):** acabado visual GTK
   final, `.deb`, acceso directo y guía de permisos.

---

## 1. Requisitos y paquetes

```sh
sudo apt update
sudo apt install build-essential pkg-config \
                 libgtk-3-dev libraw1394-dev libavc1394-dev \
                 dvgrab ffmpeg git
```

- `dvgrab` es imprescindible para capturar.
- `ffmpeg` es opcional: sin él se captura igual, solo no hay vista previa.
- En Linux Mint, el FireWire se expone como `/dev/fw0`, `/dev/fw1`, etc. La
  aplicación detecta en qué puerto está la cámara y pasa a dvgrab la opción
  `-card <número>` correspondiente.

### Si `apt` dice que no encontró `libgtk-3-dev` o `dvgrab`

`dvgrab` está en el componente **universe** de Ubuntu/Linux Mint. Primero comprueba tu sistema y tus repositorios:

```sh
lsb_release -a
uname -r
apt-cache policy dvgrab libgtk-3-dev libraw1394-dev libavc1394-dev
grep -Rhv '^#' /etc/apt/sources.list /etc/apt/sources.list.d/*.list 2>/dev/null | grep -v '^
```sh
ls -l /dev/fw*
lsmod | grep firewire
groups
dvgrab -v
dvgrab --help | head -40
```

Debe existir al menos un `/dev/fw*`. Si no aparece:

```sh
sudo modprobe firewire-ohci
ls -l /dev/fw*
```

---

## 2. Permisos limitados para /dev/fw* (la app nunca corre como root)

La aplicación **no se ejecuta como root**, no usa setuid y no pide contraseña.
Solo necesita poder abrir el nodo del FireWire (por ejemplo `/dev/fw1`).

El script `herramientas/configurar_firewire.sh` hace **solamente** esto:

1. Crea `/etc/udev/rules.d/60-tapepreserve-firewire.rules` con:

   ```text
   SUBSYSTEM=="firewire", GROUP="video", MODE="0660"
   ```

2. Añade tu usuario al grupo `video`.
3. Recarga las reglas de udev.

No toca otros dispositivos ni cambia permisos de la aplicación. Se ejecuta solo
cuando tú lo decides, con `sudo`, y solo para esos cambios:

```sh
sudo bash herramientas/configurar_firewire.sh
```

El script pide confirmación; si prefieres que no pregunte:

```sh
sudo bash herramientas/configurar_firewire.sh --yes
```

Después **cierra sesión y vuelve a entrar** (o reinicia) para que tu usuario tenga
el grupo `video`. Comprueba con:

```sh
id
ls -l /dev/fw*
```

Si no quieres ejecutar el script, puedes hacerlo a mano:

```sh
echo 'SUBSYSTEM=="firewire", GROUP="video", MODE="0660"' | sudo tee /etc/udev/rules.d/60-tapepreserve-firewire.rules
sudo usermod -aG video "$USER"
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=firewire
```

---

## 3. Obtener el proyecto y compilar

```sh
git clone https://github.com/hacastro-ia/tapepreserve.git
cd tapepreserve
```

```sh
make probar     # pruebas del núcleo de división (DV/PAL/HDV sintéticos, sin cámara)
make sonda      # -> build/sonda        (CLI de diagnóstico y captura de prueba)
make app        # -> build/tapepreserve (aplicación GTK)
```

Si falta algún paquete, `pkg-config` o el compilador indicará cuál.

---

## 4. Probar la captura con la sonda (sin interfaz)

Con la cámara encendida, en modo VTR/PLAY y con una cinta cargada:

```sh
./build/sonda list
./build/sonda info
```

La salida muestra el modelo, el fabricante, el nodo FireWire real (por ejemplo
`/dev/fw1`), la tarjeta (`0`, `1`, …) y el GUID.

Captura de prueba de 60 segundos:

```sh
./build/sonda capturar --segundos 60 --formato auto --etiqueta prueba --destino ~/PruebasCintas
```

Opciones:

- `--segundos N`: duración de la prueba (60 por defecto).
- `--formato auto|dv|hdv`: detecta por AV/C o fuerza el formato.
- `--etiqueta X`: etiqueta de la cinta.
- `--destino RUTA`: carpeta base de salida.
- `--puerto N`: forzar tarjeta FireWire (`0` = `/dev/fw0`, `1` = `/dev/fw1`, …).
- `--guid HEX`: elegir una cámara concreta.

La sonda avisa si hay menos de 15 GB libres y se niega si hay menos de 1 GB.

---

## 5. Usar la aplicación gráfica

```sh
./build/tapepreserve
```

La ventana mantiene el diseño de macOS:

- **CÁMARA**: modelo, fabricante, nodo FireWire (`/dev/fwN`), GUID, formato
  detectado (DV/Digital8 o HDV), estado de transporte y timecode.
- **TRANSPORTE**: `Rebobinar`, `Atrás`, `Parar`, `Pausa`, `Reproducir`,
  `Adelantar`. En reposo usan libavc1394; durante la captura solo está activa
  `Pausa/Reanudar` (se envía a dvgrab) y `Detener captura`.
- **CINTA**: etiqueta, carpeta de destino (`Elegir…`), formato
  (`Automático → DV/Digital8 → HDV`), `● CAPTURAR CINTA` / `■ DETENER CAPTURA`,
  `Abrir carpeta` y `Volver a dividir`.
- **Monitor** de vista previa (la vista previa se alimenta del maestro que dvgrab
  va escribiendo; si ffmpeg falta, se indica y la captura sigue).
- **Tira LCD**: timecode, fecha/hora de grabación, duración, tamaño, libre en
  disco y errores.
- **ESCENAS** y **REGISTRO**.

Flujo:

> La vista previa y los datos en vivo de la tira LCD (timecode, fecha/hora de
> grabación, duración, tamaño, errores) aparecen **al empezar la captura** con
> `● CAPTURAR CINTA`. Los botones de transporte en reposo mueven la cinta, pero
> no inician la captura ni la vista previa. La vista previa tampoco se muestra si
> `ffmpeg` no está instalado.


1. Conecta la cámara al FireWire, enciéndela en **VTR/PLAY** con una cinta
   grabada.
2. Elige la etiqueta, la carpeta de destino y el formato (`Automático` o manual).
3. Pulsa `● CAPTURAR CINTA`. La app comprueba el espacio libre y lanza dvgrab.
4. Al terminar la cinta, pulsa `■ DETENER CAPTURA`. La app envía `q` a dvgrab
   para que cierre el archivo limpiamente (con `SIGINT` de respaldo).
5. Espera a «Listo: captura y división terminadas.».

### Comando exacto que ejecuta dvgrab

La aplicación ejecuta, sin pasar por un shell:

```text
dvgrab -interactive -card <puerto> -guid <guid> -format raw|hdv -s 0 -F 0 <ruta_base>-
```

- `-card <puerto>`: índice de tarjeta raw1394 que corresponde a `/dev/fwN`.
- `-guid <guid>`: selecciona la cámara detectada.
- `-format raw`: DV/Digital8 → `.dv`; `-format hdv`: HDV → `.m2t`.
- `-s 0 -F 0`: sin límite de tamaño ni de fotogramas, para que la cinta completa
  quede en un solo maestro. No se usa `-autosplit`.
- dvgrab escribe `<ruta_base>-001.dv|.m2t`; al cerrar, la aplicación lo renombra
  a `<ruta_base>.dv|.m2t` sin modificar ningún byte.
- Teclas interactivas usadas: `c` (iniciar captura), `k` (pausa), `p`
  (reproducir), `q` (salir y cerrar el archivo).
- Antes de capturar se ejecuta `dvgrab -v` y `dvgrab --help` para registrar la
  versión instalada y comprobar que la versión de dvgrab anuncia las opciones
  usadas (`-card`, `-guid`, `-format`, `-interactive`, `-size`). Si alguna no
  existe, se avisa o se detiene con un mensaje claro.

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

- El **maestro** es la copia completa y sin modificar de la cinta.
- Las **escenas** son copias literales de rangos de bytes del maestro, sin
  recodificar (DV: límite de fotograma; HDV: límite de GOP con PAT/PMT originales
  si hace falta).
- Las capturas existentes no se sobrescriben: si la carpeta ya existe se añade
  `_2`, `_3`, … y nunca se reemplaza un maestro existente.
- En la etapa 2 se cambiará el nombre de cada escena para incluir también la
  etiqueta de la cinta y el número de escena.

---

## 6. Crear e instalar el paquete `.deb`

En Linux Mint, después de `make app`:

```sh
make instalador
```

Genera:

```text
build/tapepreserve_0.4.0_amd64.deb
```

Instalar:

```sh
sudo apt install ./build/tapepreserve_0.4.0_amd64.deb
```

Después aparece **TapePreserve** en el menú de aplicaciones y se puede ejecutar
como `tapepreserve`. El paquete depende de `dvgrab`, `libgtk-3-0`,
`libraw1394-11` y `libavc1394-0` (con alternativas `t64` en Ubuntu 24.04/Mint
22) y recomienda `ffmpeg`.

---

## 7. Limitaciones conocidas

- La detección automática de formato consulta por AV/C el modo de señal de
  salida (opcode `0x78`, el mismo método de dvgrab). Algunas cámaras pueden
  reportar mal o no responder: en ese caso elige `DV / Digital8` o `HDV`
  manualmente.
- En HDV, el stream de metadatos AUX que se interpreta es el de Sony. Cámaras
  HDV JVC/Canon que no incluyan ese flujo no darán fecha/timecode y no se
  cortarán automáticamente.
- La duración por escena HDV es estimada; los rangos de bytes del maestro son
  exactos.
- La vista previa depende de `ffmpeg`; sin él, la captura y la división
  funcionan igual.
- Si el disco de destino es FAT32 se avisa; usa ext4, btrfs, xfs, etc.

---

## 8. Verificación realizada

En este entorno de desarrollo (Windows, sin Linux ni FireWire):

- Pruebas del núcleo (`tests/prueba_nucleo.cpp`): **TODO OK (0 fallos)**,
  incluyendo DV NTSC/PAL, HDV con corte en GOP, prefijo PAT/PMT, copia literal,
  re-división sin modificar el maestro, `captura.txt`, argumentos de dvgrab y
  lectura de sus líneas de estado/advertencias.
- `src/nucleo/motor_linux.cpp`, `src/nucleo/dvgrab_util.cpp`,
  `src/linux/sonda_linux.cpp` y todo el núcleo común: compilados con clang
  contra las cabeceras reales de libraw1394 y libavc1394 para Linux glibc y
  musl, **sin errores**.
- `herramientas/crear_deb.sh` y `herramientas/configurar_firewire.sh`:
  sintaxis comprobada con `bash -n`.

**Pendiente de probar en tu Linux Mint:**

- Compilación y arranque de la interfaz GTK.
- `make app` en tu versión de Linux Mint.
- Captura real con dvgrab, cámara en `/dev/fw1`, pausa/reanudar, parada y
  generación del maestro.
- Vista previa con ffmpeg y creación del `.deb`.

Si `make app` o `make sonda` da un error en tu Mint, envía el texto completo del
error tal cual para corregirlo.

```

Si `apt-cache policy` no muestra ningún `Candidate` o las líneas de Ubuntu no incluyen `universe`, habilítalo y actualiza:

```sh
sudo apt update
sudo apt install software-properties-common
sudo add-apt-repository universe
sudo add-apt-repository multiverse
sudo apt update
apt-cache policy dvgrab libgtk-3-dev
sudo apt install build-essential pkg-config libgtk-3-dev libraw1394-dev libavc1394-dev dvgrab ffmpeg git
```

También puedes activar los componentes de Ubuntu (`main`, `universe`, `multiverse`, `restricted`) desde la aplicación **Fuentes de software** de Linux Mint.

Si `sudo apt update` muestra errores `404`, «Release file expired» o «no se pudo encontrar el recurso», los repositorios de tu versión de Mint pueden estar caducados o incompletos. En ese caso envíame la salida completa de:

```sh
lsb_release -a
uname -r
sudo apt update
apt-cache policy dvgrab libgtk-3-dev
grep -Rhv '^#' /etc/apt/sources.list /etc/apt/sources.list.d/*.list 2>/dev/null | grep -v '^
```sh
ls -l /dev/fw*
lsmod | grep firewire
groups
dvgrab -v
dvgrab --help | head -40
```

Debe existir al menos un `/dev/fw*`. Si no aparece:

```sh
sudo modprobe firewire-ohci
ls -l /dev/fw*
```

---

## 2. Permisos limitados para /dev/fw* (la app nunca corre como root)

La aplicación **no se ejecuta como root**, no usa setuid y no pide contraseña.
Solo necesita poder abrir el nodo del FireWire (por ejemplo `/dev/fw1`).

El script `herramientas/configurar_firewire.sh` hace **solamente** esto:

1. Crea `/etc/udev/rules.d/60-tapepreserve-firewire.rules` con:

   ```text
   SUBSYSTEM=="firewire", GROUP="video", MODE="0660"
   ```

2. Añade tu usuario al grupo `video`.
3. Recarga las reglas de udev.

No toca otros dispositivos ni cambia permisos de la aplicación. Se ejecuta solo
cuando tú lo decides, con `sudo`, y solo para esos cambios:

```sh
sudo bash herramientas/configurar_firewire.sh
```

El script pide confirmación; si prefieres que no pregunte:

```sh
sudo bash herramientas/configurar_firewire.sh --yes
```

Después **cierra sesión y vuelve a entrar** (o reinicia) para que tu usuario tenga
el grupo `video`. Comprueba con:

```sh
id
ls -l /dev/fw*
```

Si no quieres ejecutar el script, puedes hacerlo a mano:

```sh
echo 'SUBSYSTEM=="firewire", GROUP="video", MODE="0660"' | sudo tee /etc/udev/rules.d/60-tapepreserve-firewire.rules
sudo usermod -aG video "$USER"
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=firewire
```

---

## 3. Obtener el proyecto y compilar

```sh
git clone https://github.com/hacastro-ia/tapepreserve.git
cd tapepreserve
```

```sh
make probar     # pruebas del núcleo de división (DV/PAL/HDV sintéticos, sin cámara)
make sonda      # -> build/sonda        (CLI de diagnóstico y captura de prueba)
make app        # -> build/tapepreserve (aplicación GTK)
```

Si falta algún paquete, `pkg-config` o el compilador indicará cuál.

---

## 4. Probar la captura con la sonda (sin interfaz)

Con la cámara encendida, en modo VTR/PLAY y con una cinta cargada:

```sh
./build/sonda list
./build/sonda info
```

La salida muestra el modelo, el fabricante, el nodo FireWire real (por ejemplo
`/dev/fw1`), la tarjeta (`0`, `1`, …) y el GUID.

Captura de prueba de 60 segundos:

```sh
./build/sonda capturar --segundos 60 --formato auto --etiqueta prueba --destino ~/PruebasCintas
```

Opciones:

- `--segundos N`: duración de la prueba (60 por defecto).
- `--formato auto|dv|hdv`: detecta por AV/C o fuerza el formato.
- `--etiqueta X`: etiqueta de la cinta.
- `--destino RUTA`: carpeta base de salida.
- `--puerto N`: forzar tarjeta FireWire (`0` = `/dev/fw0`, `1` = `/dev/fw1`, …).
- `--guid HEX`: elegir una cámara concreta.

La sonda avisa si hay menos de 15 GB libres y se niega si hay menos de 1 GB.

---

## 5. Usar la aplicación gráfica

```sh
./build/tapepreserve
```

La ventana mantiene el diseño de macOS:

- **CÁMARA**: modelo, fabricante, nodo FireWire (`/dev/fwN`), GUID, formato
  detectado (DV/Digital8 o HDV), estado de transporte y timecode.
- **TRANSPORTE**: `Rebobinar`, `Atrás`, `Parar`, `Pausa`, `Reproducir`,
  `Adelantar`. En reposo usan libavc1394; durante la captura solo está activa
  `Pausa/Reanudar` (se envía a dvgrab) y `Detener captura`.
- **CINTA**: etiqueta, carpeta de destino (`Elegir…`), formato
  (`Automático → DV/Digital8 → HDV`), `● CAPTURAR CINTA` / `■ DETENER CAPTURA`,
  `Abrir carpeta` y `Volver a dividir`.
- **Monitor** de vista previa (la vista previa se alimenta del maestro que dvgrab
  va escribiendo; si ffmpeg falta, se indica y la captura sigue).
- **Tira LCD**: timecode, fecha/hora de grabación, duración, tamaño, libre en
  disco y errores.
- **ESCENAS** y **REGISTRO**.

Flujo:

1. Conecta la cámara al FireWire, enciéndela en **VTR/PLAY** con una cinta
   grabada.
2. Elige la etiqueta, la carpeta de destino y el formato (`Automático` o manual).
3. Pulsa `● CAPTURAR CINTA`. La app comprueba el espacio libre y lanza dvgrab.
4. Al terminar la cinta, pulsa `■ DETENER CAPTURA`. La app envía `q` a dvgrab
   para que cierre el archivo limpiamente (con `SIGINT` de respaldo).
5. Espera a «Listo: captura y división terminadas.».

### Comando exacto que ejecuta dvgrab

La aplicación ejecuta, sin pasar por un shell:

```text
dvgrab -interactive -card <puerto> -guid <guid> -format raw|hdv -s 0 -F 0 <ruta_base>-
```

- `-card <puerto>`: índice de tarjeta raw1394 que corresponde a `/dev/fwN`.
- `-guid <guid>`: selecciona la cámara detectada.
- `-format raw`: DV/Digital8 → `.dv`; `-format hdv`: HDV → `.m2t`.
- `-s 0 -F 0`: sin límite de tamaño ni de fotogramas, para que la cinta completa
  quede en un solo maestro. No se usa `-autosplit`.
- dvgrab escribe `<ruta_base>-001.dv|.m2t`; al cerrar, la aplicación lo renombra
  a `<ruta_base>.dv|.m2t` sin modificar ningún byte.
- Teclas interactivas usadas: `c` (iniciar captura), `k` (pausa), `p`
  (reproducir), `q` (salir y cerrar el archivo).
- Antes de capturar se ejecuta `dvgrab -v` y `dvgrab --help` para registrar la
  versión instalada y comprobar que la versión de dvgrab anuncia las opciones
  usadas (`-card`, `-guid`, `-format`, `-interactive`, `-size`). Si alguna no
  existe, se avisa o se detiene con un mensaje claro.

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

- El **maestro** es la copia completa y sin modificar de la cinta.
- Las **escenas** son copias literales de rangos de bytes del maestro, sin
  recodificar (DV: límite de fotograma; HDV: límite de GOP con PAT/PMT originales
  si hace falta).
- Las capturas existentes no se sobrescriben: si la carpeta ya existe se añade
  `_2`, `_3`, … y nunca se reemplaza un maestro existente.
- En la etapa 2 se cambiará el nombre de cada escena para incluir también la
  etiqueta de la cinta y el número de escena.

---

## 6. Crear e instalar el paquete `.deb`

En Linux Mint, después de `make app`:

```sh
make instalador
```

Genera:

```text
build/tapepreserve_0.4.0_amd64.deb
```

Instalar:

```sh
sudo apt install ./build/tapepreserve_0.4.0_amd64.deb
```

Después aparece **TapePreserve** en el menú de aplicaciones y se puede ejecutar
como `tapepreserve`. El paquete depende de `dvgrab`, `libgtk-3-0`,
`libraw1394-11` y `libavc1394-0` (con alternativas `t64` en Ubuntu 24.04/Mint
22) y recomienda `ffmpeg`.

---

## 7. Limitaciones conocidas

- La detección automática de formato consulta por AV/C el modo de señal de
  salida (opcode `0x78`, el mismo método de dvgrab). Algunas cámaras pueden
  reportar mal o no responder: en ese caso elige `DV / Digital8` o `HDV`
  manualmente.
- En HDV, el stream de metadatos AUX que se interpreta es el de Sony. Cámaras
  HDV JVC/Canon que no incluyan ese flujo no darán fecha/timecode y no se
  cortarán automáticamente.
- La duración por escena HDV es estimada; los rangos de bytes del maestro son
  exactos.
- La vista previa depende de `ffmpeg`; sin él, la captura y la división
  funcionan igual.
- Si el disco de destino es FAT32 se avisa; usa ext4, btrfs, xfs, etc.

---

## 8. Verificación realizada

En este entorno de desarrollo (Windows, sin Linux ni FireWire):

- Pruebas del núcleo (`tests/prueba_nucleo.cpp`): **TODO OK (0 fallos)**,
  incluyendo DV NTSC/PAL, HDV con corte en GOP, prefijo PAT/PMT, copia literal,
  re-división sin modificar el maestro, `captura.txt`, argumentos de dvgrab y
  lectura de sus líneas de estado/advertencias.
- `src/nucleo/motor_linux.cpp`, `src/nucleo/dvgrab_util.cpp`,
  `src/linux/sonda_linux.cpp` y todo el núcleo común: compilados con clang
  contra las cabeceras reales de libraw1394 y libavc1394 para Linux glibc y
  musl, **sin errores**.
- `herramientas/crear_deb.sh` y `herramientas/configurar_firewire.sh`:
  sintaxis comprobada con `bash -n`.

**Pendiente de probar en tu Linux Mint:**

- Compilación y arranque de la interfaz GTK.
- `make app` en tu versión de Linux Mint.
- Captura real con dvgrab, cámara en `/dev/fw1`, pausa/reanudar, parada y
  generación del maestro.
- Vista previa con ffmpeg y creación del `.deb`.

Si `make app` o `make sonda` da un error en tu Mint, envía el texto completo del
error tal cual para corregirlo.

```

y te doy el ajuste exacto para tu versión de Mint.

### Comprobar la cámara y el FireWire

```sh
ls -l /dev/fw*
lsmod | grep firewire
groups
dvgrab -v
dvgrab --help | head -40
```

Debe existir al menos un `/dev/fw*`. Si no aparece:

```sh
sudo modprobe firewire-ohci
ls -l /dev/fw*
```

---

## 2. Permisos limitados para /dev/fw* (la app nunca corre como root)

La aplicación **no se ejecuta como root**, no usa setuid y no pide contraseña.
Solo necesita poder abrir el nodo del FireWire (por ejemplo `/dev/fw1`).

El script `herramientas/configurar_firewire.sh` hace **solamente** esto:

1. Crea `/etc/udev/rules.d/60-tapepreserve-firewire.rules` con:

   ```text
   SUBSYSTEM=="firewire", GROUP="video", MODE="0660"
   ```

2. Añade tu usuario al grupo `video`.
3. Recarga las reglas de udev.

No toca otros dispositivos ni cambia permisos de la aplicación. Se ejecuta solo
cuando tú lo decides, con `sudo`, y solo para esos cambios:

```sh
sudo bash herramientas/configurar_firewire.sh
```

El script pide confirmación; si prefieres que no pregunte:

```sh
sudo bash herramientas/configurar_firewire.sh --yes
```

Después **cierra sesión y vuelve a entrar** (o reinicia) para que tu usuario tenga
el grupo `video`. Comprueba con:

```sh
id
ls -l /dev/fw*
```

Si no quieres ejecutar el script, puedes hacerlo a mano:

```sh
echo 'SUBSYSTEM=="firewire", GROUP="video", MODE="0660"' | sudo tee /etc/udev/rules.d/60-tapepreserve-firewire.rules
sudo usermod -aG video "$USER"
sudo udevadm control --reload-rules
sudo udevadm trigger --subsystem-match=firewire
```

---

## 3. Obtener el proyecto y compilar

```sh
git clone https://github.com/hacastro-ia/tapepreserve.git
cd tapepreserve
```

```sh
make probar     # pruebas del núcleo de división (DV/PAL/HDV sintéticos, sin cámara)
make sonda      # -> build/sonda        (CLI de diagnóstico y captura de prueba)
make app        # -> build/tapepreserve (aplicación GTK)
```

Si falta algún paquete, `pkg-config` o el compilador indicará cuál.

---

## 4. Probar la captura con la sonda (sin interfaz)

Con la cámara encendida, en modo VTR/PLAY y con una cinta cargada:

```sh
./build/sonda list
./build/sonda info
```

La salida muestra el modelo, el fabricante, el nodo FireWire real (por ejemplo
`/dev/fw1`), la tarjeta (`0`, `1`, …) y el GUID.

Captura de prueba de 60 segundos:

```sh
./build/sonda capturar --segundos 60 --formato auto --etiqueta prueba --destino ~/PruebasCintas
```

Opciones:

- `--segundos N`: duración de la prueba (60 por defecto).
- `--formato auto|dv|hdv`: detecta por AV/C o fuerza el formato.
- `--etiqueta X`: etiqueta de la cinta.
- `--destino RUTA`: carpeta base de salida.
- `--puerto N`: forzar tarjeta FireWire (`0` = `/dev/fw0`, `1` = `/dev/fw1`, …).
- `--guid HEX`: elegir una cámara concreta.

La sonda avisa si hay menos de 15 GB libres y se niega si hay menos de 1 GB.

---

## 5. Usar la aplicación gráfica

```sh
./build/tapepreserve
```

La ventana mantiene el diseño de macOS:

- **CÁMARA**: modelo, fabricante, nodo FireWire (`/dev/fwN`), GUID, formato
  detectado (DV/Digital8 o HDV), estado de transporte y timecode.
- **TRANSPORTE**: `Rebobinar`, `Atrás`, `Parar`, `Pausa`, `Reproducir`,
  `Adelantar`. En reposo usan libavc1394; durante la captura solo está activa
  `Pausa/Reanudar` (se envía a dvgrab) y `Detener captura`.
- **CINTA**: etiqueta, carpeta de destino (`Elegir…`), formato
  (`Automático → DV/Digital8 → HDV`), `● CAPTURAR CINTA` / `■ DETENER CAPTURA`,
  `Abrir carpeta` y `Volver a dividir`.
- **Monitor** de vista previa (la vista previa se alimenta del maestro que dvgrab
  va escribiendo; si ffmpeg falta, se indica y la captura sigue).
- **Tira LCD**: timecode, fecha/hora de grabación, duración, tamaño, libre en
  disco y errores.
- **ESCENAS** y **REGISTRO**.

Flujo:

1. Conecta la cámara al FireWire, enciéndela en **VTR/PLAY** con una cinta
   grabada.
2. Elige la etiqueta, la carpeta de destino y el formato (`Automático` o manual).
3. Pulsa `● CAPTURAR CINTA`. La app comprueba el espacio libre y lanza dvgrab.
4. Al terminar la cinta, pulsa `■ DETENER CAPTURA`. La app envía `q` a dvgrab
   para que cierre el archivo limpiamente (con `SIGINT` de respaldo).
5. Espera a «Listo: captura y división terminadas.».

### Comando exacto que ejecuta dvgrab

La aplicación ejecuta, sin pasar por un shell:

```text
dvgrab -interactive -card <puerto> -guid <guid> -format raw|hdv -s 0 -F 0 <ruta_base>-
```

- `-card <puerto>`: índice de tarjeta raw1394 que corresponde a `/dev/fwN`.
- `-guid <guid>`: selecciona la cámara detectada.
- `-format raw`: DV/Digital8 → `.dv`; `-format hdv`: HDV → `.m2t`.
- `-s 0 -F 0`: sin límite de tamaño ni de fotogramas, para que la cinta completa
  quede en un solo maestro. No se usa `-autosplit`.
- dvgrab escribe `<ruta_base>-001.dv|.m2t`; al cerrar, la aplicación lo renombra
  a `<ruta_base>.dv|.m2t` sin modificar ningún byte.
- Teclas interactivas usadas: `c` (iniciar captura), `k` (pausa), `p`
  (reproducir), `q` (salir y cerrar el archivo).
- Antes de capturar se ejecuta `dvgrab -v` y `dvgrab --help` para registrar la
  versión instalada y comprobar que la versión de dvgrab anuncia las opciones
  usadas (`-card`, `-guid`, `-format`, `-interactive`, `-size`). Si alguna no
  existe, se avisa o se detiene con un mensaje claro.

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

- El **maestro** es la copia completa y sin modificar de la cinta.
- Las **escenas** son copias literales de rangos de bytes del maestro, sin
  recodificar (DV: límite de fotograma; HDV: límite de GOP con PAT/PMT originales
  si hace falta).
- Las capturas existentes no se sobrescriben: si la carpeta ya existe se añade
  `_2`, `_3`, … y nunca se reemplaza un maestro existente.
- En la etapa 2 se cambiará el nombre de cada escena para incluir también la
  etiqueta de la cinta y el número de escena.

---

## 6. Crear e instalar el paquete `.deb`

En Linux Mint, después de `make app`:

```sh
make instalador
```

Genera:

```text
build/tapepreserve_0.4.0_amd64.deb
```

Instalar:

```sh
sudo apt install ./build/tapepreserve_0.4.0_amd64.deb
```

Después aparece **TapePreserve** en el menú de aplicaciones y se puede ejecutar
como `tapepreserve`. El paquete depende de `dvgrab`, `libgtk-3-0`,
`libraw1394-11` y `libavc1394-0` (con alternativas `t64` en Ubuntu 24.04/Mint
22) y recomienda `ffmpeg`.

---

## 7. Limitaciones conocidas

- La detección automática de formato consulta por AV/C el modo de señal de
  salida (opcode `0x78`, el mismo método de dvgrab). Algunas cámaras pueden
  reportar mal o no responder: en ese caso elige `DV / Digital8` o `HDV`
  manualmente.
- En HDV, el stream de metadatos AUX que se interpreta es el de Sony. Cámaras
  HDV JVC/Canon que no incluyan ese flujo no darán fecha/timecode y no se
  cortarán automáticamente.
- La duración por escena HDV es estimada; los rangos de bytes del maestro son
  exactos.
- La vista previa depende de `ffmpeg`; sin él, la captura y la división
  funcionan igual.
- Si el disco de destino es FAT32 se avisa; usa ext4, btrfs, xfs, etc.

---

## 8. Verificación realizada

En este entorno de desarrollo (Windows, sin Linux ni FireWire):

- Pruebas del núcleo (`tests/prueba_nucleo.cpp`): **TODO OK (0 fallos)**,
  incluyendo DV NTSC/PAL, HDV con corte en GOP, prefijo PAT/PMT, copia literal,
  re-división sin modificar el maestro, `captura.txt`, argumentos de dvgrab y
  lectura de sus líneas de estado/advertencias.
- `src/nucleo/motor_linux.cpp`, `src/nucleo/dvgrab_util.cpp`,
  `src/linux/sonda_linux.cpp` y todo el núcleo común: compilados con clang
  contra las cabeceras reales de libraw1394 y libavc1394 para Linux glibc y
  musl, **sin errores**.
- `herramientas/crear_deb.sh` y `herramientas/configurar_firewire.sh`:
  sintaxis comprobada con `bash -n`.

**Pendiente de probar en tu Linux Mint:**

- Compilación y arranque de la interfaz GTK.
- `make app` en tu versión de Linux Mint.
- Captura real con dvgrab, cámara en `/dev/fw1`, pausa/reanudar, parada y
  generación del maestro.
- Vista previa con ffmpeg y creación del `.deb`.

Si `make app` o `make sonda` da un error en tu Mint, envía el texto completo del
error tal cual para corregirlo.
