# TapePreserve — Propuesta de arquitectura (fase 1)

**Fecha:** 31 de diciembre de 2026
**Estado:** fase 1 (propuesta) aprobada. Fase 2 (sonda) confirmada como funcional por el usuario en su Mac con macOS 10.13.6 y FireWire integrado. Fases 3 y 4 implementadas (escenas, informe y aplicación AppKit); el núcleo de división está probado con `make probar`. La interfaz AppKit y la integración completa con cámara están pendientes de compilar y probar en el Mac.
**Objetivo:** digitalizar cintas MiniDV, Digital8 y HDV capturando el flujo original por FireWire en macOS 10.13 High Sierra, sin recomprimir ni transcodificar.

---

## 1. Resumen de la propuesta

Aplicación nativa de macOS para **x86_64** (High Sierra es Intel), escrita en **Objective-C++ sobre AppKit** con un núcleo de captura en **C++14** basado en el código de `tapecap` (MIT) y en **AVCVideoServices** de Apple (FireWire SDK 26, licencia de ejemplo de Apple que permite redistribuir conservando los avisos).

- **Captura maestra:** el receptor de `AVCVideoServices` entrega los bytes del bus; se escriben tal cual a disco:
  - DV / Digital8: DIF bruto → `.dv`
  - HDV: MPEG-2 Transport Stream bruto (paquetes de 188 bytes) → `.m2t`
- **Índice en paralelo:** por cada fotograma DV o por cada paquete TS se guardan desplazamientos, marcas de fecha/hora, timecode y errores. El índice es un archivo aparte; nunca modifica el maestro.
- **Escenas:** se calculan después de la captura leyendo el maestro y su índice. Cada escena es un rango de bytes del maestro, copiado sin modificar:
  - DV: corte en límite de fotograma DV.
  - HDV: corte en límite de GOP (inicio de PES de vídeo con *sequence header* / *GOP header*), nunca a mitad de un GOP y sin recodificar.
- **Volver a dividir:** la división se puede repetir desde el maestro sin cámara ni recaptura.
- **Vista previa:** va por un camino aparte con cola acotada y proceso decodificador independiente. Si la vista previa se atrasa, se descartan solo frames de vista previa; la escritura del maestro no se bloquea nunca.
- **Estilo:** paleta, tipografía y distribución tomadas de Video Lab y FAULT (ver sección 3).

### Tecnologías

| Pieza | Elección | Motivo |
|---|---|---|
| Sistema objetivo | macOS 10.13.6 High Sierra, x86_64 | Requisito |
| Compilador / SDK | Xcode 10.1 (10B61) o Command Line Tools 10.1; `clang++` de Apple LLVM 10.0; `-mmacosx-version-min=10.13`; SDK de macOS 10.14.1 que trae Xcode 10.1 | Xcode 10.1 es la última versión que corre en 10.13.6 (requiere 10.13.6; Xcode 10.2 ya exige 10.14.3) y trae Swift 4.2.1. El SDK 10.14 permite fijar como destino 10.13. |
| Interfaz | AppKit + Foundation + CoreFoundation, en Objective-C++ con ARC, construcción programática (sin storyboards) | Nativo, sin dependencias modernas y con puente directo al núcleo C++ |
| Núcleo de captura | C++14, IOKit FireWire + AVCVideoServices (FireWire SDK 26) | Es la única vía que entrega TS HDV completo (vídeo + audio MPEG-1 Layer II + PSI) en macOS; AVFoundation solo entrega el vídeo elemental MPEG-2 de HDV |
| Control de cinta | AV/C sobre la subunidad de cinta (`AVCCommand`): PLAY, STOP, PAUSA, FF, REW, PLAY inverso | Los mismos comandos que usa `tapecap` para PLAY/STOP/WIND |
| Vista previa | Proceso `ffmpeg` x86_64 estático compatible con 10.13 leyendo el flujo capturado por tubería y entregando fotogramas reducidos (p. ej. 640×480 / 720×405) | Decodifica DV y MPEG-2 TS sin tocar el maestro ni bloquear la captura. Si no está, la aplicación captura igual. |
| Integridad | SHA-256 con CommonCrypto (`CC_SHA256`), `statfs` para espacio libre, `fsync` y archivo `.part` hasta el cierre correcto | Verificar y no dejar maestros a medias |
| Compilación | Makefile con `xcrun clang++` (mismo enfoque que `tapecap`); `make sonda`, `make app` | Evita un `.xcodeproj` escrito a mano y permite compilar solo con las herramientas de línea de comandos de Xcode 10.1 |

No se usan dvgrab, libiec61883, SwiftUI (no existe en 10.13), ni bibliotecas que requieran macOS 11+.

---

## 2. Revisión de tapecap (licencia y adaptación a 10.13)

Repositorio revisado: `https://github.com/xingrz/tapecap`, rama `master`, commit `826b9a2a1c1982222114de2e52fc0f6652f2a222` (clon local temporal en `C:\Users\hami\AppData\Local\Temp\opencode\tapecap`).

### Licencia

| Componente | Licencia | Obligaciones |
|---|---|---|
| Código propio de tapecap (`src/`, Makefile, etc.) | **MIT** (`LICENSE`) | Conservar copyright y permiso en copias; se puede usar, modificar y redistribuir |
| `third_party/AVCVideoServices/` | **Apple sample-code license** (cabecera de cada archivo; resumen en `third_party/AVCVideoServices/NOTICE.md`) | Conservar el aviso de copyright y el descargo; no usar el nombre de Apple para promocionar el producto derivado |

**Conclusión:** se puede reutilizar e integrar en TapePreserve. Incluiremos `LICENCIAS.txt` en el bundle y una ventana «Acerca de / Licencias» con el texto MIT, el aviso de Apple y la procedencia de AVCVideoServices (FireWire SDK 26, `Examples/AVCVideoServices-42`). No hay licencia copyleft que obligue a abrir nuestro código.

### Lo que se reutiliza tal cual

- El motor de captura de `AVCVideoServices`: descubrimiento de dispositivos (`AVCDeviceController`), apertura y gestión de conexión, `CreateDVReceiverForDevicePlug` y `CreateMPEGReceiverForDevicePlug`, y la recepción en el *callback*.
- La lógica de detección de formato por el **oPCR del plug de salida 0** (opcode `0x19`: `0xA0` = HDV/MPEG-TS, `0x80` = DV), porque algunos decks (caso documentado del Sony HDR-HC9) reportan DV en el modo de señal del subunidad aunque estén enviando HDV.
- El modo de compatibilidad del receptor DV cuando el modo se desconoce (`0xFF` → NTSC SD `0x00`).
- El parser de metadatos `dvmeta`: packs VAUX de fecha (`0x62`), hora (`0x63`) y timecode de subcódigo (`0x13`) en DV; en HDV Sony, el flujo privado AUX del TS (stream_type `0xA1`, respaldo `0xA0`).
- El manejo de errores de transporte: continuidad de paquetes TS (`ccErrors`), frames DV descartados o corruptos, paquetes con modo distinto.

### Lo que hay que adaptar para macOS 10.13

| Punto | En tapecap | Adaptación en TapePreserve |
|---|---|---|
| Versión mínima | `Makefile`: `MIN ?= -mmacosx-version-min=11.0` | `-mmacosx-version-min=10.13` |
| Arquitecturas | `ARCHS ?= -arch arm64 -arch x86_64` | `-arch x86_64` (High Sierra es Intel; Xcode 10.1 no compila arm64 para macOS) |
| Formato de código | C++14 (`-std=c++14`); usa `std::mutex`, `std::atomic`, `std::thread`, `clock_gettime` (`src/tapecap.cpp:504`, disponible desde 10.12) y APIs IOKit FireWire obsoletas pero presentes en 10.13 | Sin cambios de lenguaje. No se ha detectado uso de `std::filesystem`, `std::optional`, `std::string_view` ni `@available` |
| Interfaz | Solo línea de comandos (`list`, `info`, `capture`, `cue`, `jog`, `wind`) | Refactorizar `src/tapecap.cpp` en una biblioteca de captura reutilizable; la UI nunca parsea la salida de un ejecutable |
| Pausa | No implementada (solo PLAY, STOP, WIND) | Añadir PAUSA con AV/C PLAY operando `0x7D` (pausa dirección reproducción) y respaldo WIND `0x62` si el deck la rechaza |
| Índice para dividir | No existe; solo métricas en vivo | Registrar por fotograma/TS: desplazamiento, tamaño, fecha/hora, timecode, GOP/PES y errores |
| Metadatos HDV | Solo la ruta Sony AUX (`dvmeta.cpp`, `HdvTsParser`) | Mantenerla y añadir lectura de timecode en *user_data* de GOP para HDV JVC/Canon si las pruebas con cintas reales lo necesitan |
| Vista previa y control | No existen | Añadir la cola de vista previa y el control de transporte desde el hilo de captura |
| Verificación | Imprime estado; no guarda informe ni hash | Añadir hash SHA-256, informe final y manifiesto JSON |

### Riesgos específicos de tapecap en High Sierra

- El README y el `Makefile` de tapecap declaran soporte para **macOS 11–15**; no está probado en 10.13. El análisis del código no muestra dependencias de macOS 11+, pero **la compilación y ejecución en tu Mac es obligatoria** antes de dar nada por bueno.
- El código de Apple AVCVideoServices es de la época de FireWire SDK 26, pensado para versiones antiguas de macOS; es precisamente el stack que High Sierra conserva. Aun así puede haber avisos o ajustes de compilación con el SDK 10.14 de Xcode 10.1.
- La detección de formato por oPCR puede fallar en decks concretos; por eso la interfaz tendrá selector `Automático / DV / HDV`.
- El parser de metadatos es «best-effort»: si una cinta no tiene fecha/hora o timecode, la captura se conserva igual y la escena se nombra con un respaldo.

---

## 3. Diseño visual (Video Lab y FAULT)

### Rutas revisadas

- **FAULT (código fuente):** `C:\Users\hami\fault\FAULT.html` (además de `main.cjs`, `preload.cjs`, `package.json`, `README.md`).
- **Video Lab (aplicación instalada):** `C:\Users\hami\AppData\Local\Programs\VideoLab\runtime\ui\theme.py` y el resto de `runtime\ui\` / `runtime\core\`. **No he encontrado el código fuente editable de Video Lab**, solo el runtime instalado. Si existe otra carpeta de proyecto, hay que indicarla.

### Tokens encontrados

**Video Lab — `ui/theme.py`:**
- Fondo `#111214`, panel `#191a1d`, tarjeta `#24262a`, tarjeta activa `#33363b`, borde `#303236`, texto `#e8e9e6`, texto atenuado `#b5b6be`, texto tenue `#94969e`.
- Acento verde `#39ff88`, acento claro `#88ffb4`, acento oscuro `#163c2c`, bueno `#49e2bb`, violeta `#b49aff`, aviso `#ffbf68`, peligro `#ff7887`.
- Tipografía: pila `Inter → Segoe UI Variable Text → Segoe UI → SF Pro Text → Helvetica Neue → Noto Sans → Ubuntu → DejaVu Sans`; monoespaciada `IBM Plex Mono → JetBrains Mono → Cascadia Mono → Consolas → Menlo`. Tema ttk `clam`, controles oscuros compactos, `padding` de 4–6 px.

**FAULT — `FAULT.html`, bloque `:root`:**
- `--accent:#39ff88`, `--accent2:#8b6cff`, `--case:#121314`, `--panel:#18191b`, `--line:#26272a`, `--key:#222326`, `--keyon:#1b1c1e`, `--keyline:#303135`, `--shadow:#070708`, `--text:#e4e4e1`, `--muted:#929399`, `--track:#2e2f33`, `--well:#141517`.
- Tipografía: `Archivo` (títulos, display) y `IBM Plex Mono` (telemetría).
- Distribución: cabecera con estado e indicadores tipo LED; cuerpo en tres columnas (fuente / banco de trabajo / inspector); monitor de vídeo grande dentro de un «pocillo» muy oscuro (`#0b0b0c`, radio 12 px); etiquetas de sección en mayúsculas, monoespaciadas, de 8–9 px con `letter-spacing` de `0.08–0.14em`; lecturas tipo LCD en verde acento; controles rectangularos y compactos, sin tarjetas grandes redondeadas; pista de teclas al pie.

### Traducción a la interfaz de TapePreserve (en español)

- **Optimización para máquina antigua (decisión del usuario):** interfaz deliberadamente sencilla y ligera: una sola ventana de 1180×760 (mínimo 1000×680), **dos columnas**, sin animaciones, sin blur/vibrancy y sin jerarquías de capas complejas. La UI se refresca 5 veces por segundo; la captura corre en un hilo aparte y no toca AppKit.
- **Ventana:** fondo `#111214`; en 10.13 se fija el color de cada vista explícitamente porque `NSAppearanceNameDarkAqua` no existe (llegó en 10.14).
- **Cabecera:** nombre «TAPEPRESERVE» en verde acento, subtítulo micro y estado de la operación a la derecha.
- **Columna izquierda (300 px):**
  - «CÁMARA» (alto fijo 132 px): modelo, fabricante + GUID, formato detectado (**DV/Digital8** o **HDV**), estado y timecode/estado de transporte.
  - «TRANSPORTE» (alto fijo 104 px): seis botones en dos filas de tres: `Rebobinar`, `Atrás`, `Parar`, `Pausa`, `Reproducir`, `Adelantar`.
  - «CINTA» (alto variable): etiqueta, carpeta de destino, formato (`Automático → DV/Digital8 → HDV`), botón principal `● CAPTURAR CINTA` / `■ DETENER CAPTURA`, y `Abrir carpeta` / `Volver a dividir`.
- **Columna derecha (resto del ancho):**
  - Monitor de vista previa en pocillo `#0b0b0c` (640×360, «SIN SEÑAL» si no hay imagen).
  - Tira LCD (`#0b0b0c`, 54 px) con 6 bloques: timecode (`00:00:00:00`), fecha/hora de grabación, duración, tamaño, libre en disco y errores (CC en HDV; DV corruptos/modo incorrecto en DV).
  - «ESCENAS» (170 px): tabla monoespaciada con número, archivo, fecha/hora, duración, tamaño y causa del corte.
  - «REGISTRO» (96 px): registro de la captura y resultado final.
- **Paleta concreta implementada en `src/interfaz/Tema.mm`:** `#111214` fondo, `#191a1d` panel, `#24262a` panel2, `#303236` borde, `#e8e9e6` texto, `#b5b6be` atenuado, `#94969e` tenue, `#39ff88` acento, `#88ffb4` acento hover, `#163c2c` acento oscuro, `#49e2bb` bueno, `#b49aff` violeta, `#ffbf68` aviso, `#ff7887` peligro, `#0b0b0c` pocillo. Fuentes: sistema (San Francisco en 10.13) y Menlo para telemetría.
- **Colores nativos:** verde `#39ff88` para acento/estado correcto, violeta `#8b6cff` para información secundaria, ámbar `#ffbf68` para advertencias, rojo `#ff7887` para errores, panel `#191a1d`, borde `#303236`, texto `#e8e9e6`, atenuado `#b5b6be`.

---

## 4. Funciones y cómo se cubren

| Requisito | Diseño |
|---|---|
| 1. Detectar cámara, modelo, formato y estado | `AVCDeviceController` + `AVCDevice` (`deviceName`, `vendorName`, `guid`, `isAttached`, `hasTapeSubunit`), detección de formato por oPCR (opcode `0x19`) y lectura del estado de transporte (opcode `0xD0`) y timecode (opcode `0x51`). La UI refresca cada ~0,5 s. |
| 2. Play, stop, pausa, rebobinar, adelantar | Comandos AV/C al subunidad de cinta sobre el hilo de captura: PLAY `0xC3 0x75`, STOP `0xC4 0x60`, PAUSA `0xC3 0x7D` (respaldo `0xC4 0x62`), FF `0xC4 0x75`, REW `0xC4 0x65`. Mientras hay captura, las acciones que rompen la secuencia (rebobinar/adelantar) obligan a detener antes; pausa/reanudar marcan una discontinuidad en el informe y en las escenas. |
| 3. Vista previa en vivo | El callback de captura copia el fragmento bruto a una cola acotada (unos 8 MB) solo si hay hueco; un proceso `ffmpeg` independiente decodifica DV o MPEG-TS y entrega fotogramas reducidos a una vista AppKit. Si la cola se llena, se descartan datos de vista previa y se incrementa un contador; nunca se espera al decodificador. |
| 4. Detección de cortes por metadatos | Se analiza por fotograma DV o por PES/GOP HDV: fecha/hora de grabación y timecode. Hay corte cuando cambia la fecha, retrocede el reloj, salta la fecha/hora más que una tolerancia configurable (p. ej. 2 s), o el timecode no avanza el número de fotogramas esperado (incluye reinicios a `00:00:00:00`). Si faltan metadatos y luego reaparecen con salto, también se marca. No se usa análisis de imagen como método principal. |
| 5. Un clip por escena, con nombre fecha/hora | Las escenas se escriben en `escenas/` como `AAAA-MM-DD_HH-MM-SS.dv` o `.m2t` (con sufijo `_002` si se repite). En HDV el corte cae siempre en un límite de GOP: se localiza el inicio del PES de vídeo que contiene la cabecera de secuencia/GOP y se copian paquetes TS completos hasta el GOP siguiente. Si el primer GOP no incluye PAT/PMT, se copia delante el PAT/PMT original sin modificar ningún paquete. No se recodifica nada. |
| 6. Maestro completo | El maestro se escribió antes y no se toca: `maestro/<nombre>.dv` o `.m2t`. La división guarda `indice/<nombre>.idx` y `<nombre>.cinta.json` con los rangos de bytes de cada escena. «Volver a dividir» solo lee el maestro. |
| 7. Timecode, duración, tamaño, disco, errores e informe | Todo en la tira LCD en vivo; al terminar se generan `informe_<cinta>.txt`, `informe_<cinta>.json` y el manifiesto de la cinta con totales, errores, hash y espacio libre antes/después. |

### Ahorro de bytes y conservación

- No se reescribe ni se repaqueta el maestro: los bytes se escriben en el mismo orden en que llegan del receptor (paquetes TS completos de 188 bytes o frames DIF completos).
- Los frames DV corruptos se escriben igualmente (son datos reales de la cinta) y se cuentan como corruptos.
- El maestro se escribe en `<nombre>.dv.part` / `.m2t.part` y se renombra al finalizar correctamente; un corte de luz deja el `.part` recuperable, nunca un maestro falso completo.
- Se actualiza el espacio libre cada segundo; si baja de un umbral de seguridad (configurable, p. ej. 500 MB) se detiene la cinta limpiamente, se cierra el maestro y se anota el motivo en el informe.
- Se avisa si el destino es FAT32 (límite de 4 GB): un minuto de DV ocupa ≈ 216 MB (≈ 13 GB/h) y un minuto de HDV a 25 Mbps ≈ 187 MB (≈ 11,25 GB/h); un maestro de cinta completa supera los 4 GB. Se recomienda Mac OS Extended (Journaled) o APFS.
- Durante la captura se evita App Nap y la suspensión del equipo con `NSProcessInfo` (`beginActivityWithOptions:`) y `IOPMAssertionCreateWithName`.

---

## 5. Arquitectura de procesos e hilos

```text
Cámara DV/Digital8/HDV
        │  FireWire (IEEE 1394)
        ▼
┌─────────────────────────────────────────────────────────────────────┐
│ TapePreserve.app  (AppKit, Objective-C++, x86_64, macOS 10.13)   │
│                                                                     │
│  Hilo principal (UI)                                              │
│   · dibuja monitor, LCD, tabla de escenas, informes              │
│   · cada 100 ms lee una copia de solo lectura del estado         │
│                                                                     │
│  Hilo de captura (CFRunLoop propio)                              │
│   · AVCDeviceController / AVCDevice / DVReceiver / MPEG2Receiver │
│   · callback → escribe maestro (.part) + índice (.idx)            │
│   · parser DV VAUX / HDV TS → fecha, hora, timecode, errores     │
│   · ejecuta comandos AV/C de transporte encolados por la UI       │
│                                                                     │
│  Cola de vista previa (acotada, sin bloqueo)                     │
│   · si está llena: descarta datos de vista previa                 │
│   · si está vacía: no hace nada                                   │
│                                     │                               │
│  Hilo de división (solo tras detener)                             │
│   · lee maestro + índice, escribe escenas y manifiesto           │
└─────────────────────────────────────┼───────────────────────────────┘
                                      │ tubería (stdin)
                                      ▼
                        ┌──────────────────────────────┐
                        │ ffmpeg x86_64 (proceso hijo)│
                        │ decodifica DV / MPEG-TS    │
                        │ salida: fotogramas RGBA/BGRA│
                        └──────────────┬───────────────┘
                                       │ stdout → NSView / CGImage
                                       ▼
                                Monitor de vista previa
```

Puntos clave de aislamiento:

1. El *callback* de captura solo hace: `fwrite` al maestro, actualización del índice y, como mucho, un `try_lock` sobre la cola de vista previa. Nunca llama a AppKit, nunca espera a `ffmpeg` y nunca se bloquea por la vista previa.
2. La UI consulta el estado por temporizador; no comparte objetos con el hilo de captura más allá de estructuras protegidas.
3. La división por escenas corre después; si el usuario pulsa «Volver a dividir» mientras no hay captura, se hace en segundo plano sin bloquear la UI.
4. El maestro es la única fuente de verdad: las escenas y el informe se pueden regenerar a partir de él.

---

## 6. Estructura de archivos prevista

```text
C:\Proyectos\tapepreserve\
├── Makefile
├── docs\ARQUITECTURA.md          ← este documento
├── src\
│   ├── nucleo\                    ← C++14 reutilizable (sin AppKit)
│   │   ├── dispositivo.{h,mm, cpp}    descubrimiento, formato, estado, AV/C
│   │   ├── capturador.{h,cpp}         recepción, escritura, índice, métricas
│   │   ├── dvmeta.{h,cpp}             fecha/hora/timecode (base tapecap)
│   │   ├── ts_indexador.{h,cpp}       PAT/PMT, PES, GOP, continuidad
│   │   ├── divisor.{h,cpp}            escenas sin recodificar (DV y HDV)
│   │   ├── informe.{h,cpp}            txt/json y SHA-256
│   │   └── util.{h,cpp}
│   ├── interfaz\                  ← Objective-C++ AppKit
│   │   ├── main.mm
│   │   ├── AppDelegate.mm
│   │   ├── VentanaPrincipal.mm
│   │   ├── PanelCamara.mm
│   │   ├── MonitorVista.mm
│   │   ├── TiraLCD.mm
│   │   ├── TablaEscenas.mm
│   │   └── Tema.{h,mm}
│   ├── sonda_main.cpp             ← prueba mínima de hardware (fase 2)
│   └── app_main.mm
├── third_party\
│   ├── AVCVideoServices\          ← código de Apple, con sus avisos
│   └── tapecap\                   ← LICENSE MIT y avisos de procedencia
└── build\
    ├── sonda                       ← ejecutable CLI de la fase 2
    └── TapePreserve.app\
```

---

## 7. Fases de trabajo

### Fase 1 (esta entrega)
Arquitectura, tecnologías, versiones, riesgos y estilo. Sin código todavía.

### Fase 2 — prueba mínima (escrita; pendiente de compilar y probar en tu Mac)
Ejecutable `build/sonda` (mismo núcleo C++14 que usará la app), implementado en
`src/sonda_main.cpp`. Pasos detallados para ejecutarla en el Mac: `docs/PRUEBA_MINIMA.md`.
Comandos:

- `sonda list`: detecta cámaras FireWire y muestra modelo, fabricante, GUID, formato y estado.
- `sonda info`: muestra modo, formato del plug de salida, timecode actual.
- `sonda capturar --segundos 60 --formato auto --salida <archivo>`: captura 60 s en bruto y guarda `.dv` o `.m2t` según el flujo.
- `sonda validar <archivo>`: comprueba que el archivo es un flujo DV o TS bruto coherente (sin reescribirlo), cuenta frames/GOPs, errores de continuidad y calcula SHA-256.

Comandos previstos para tu Mac (se ajustarán al nombre final de la carpeta):

```sh
cd /ruta/a/tapepreserve
make sonda
./build/sonda list
./build/sonda info
# Con una cinta DV/Digital8 en la cámara:
./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_dv.dv
# Con una cinta HDV en la cámara:
./build/sonda capturar --segundos 60 --formato auto --salida ~/PruebasCintas/prueba_hdv.m2t
./build/sonda validar ~/PruebasCintas/prueba_dv.dv
./build/sonda validar ~/PruebasCintas/prueba_hdv.m2t
```

Criterios de aceptación de la fase 2: que `list` muestre la cámara, que se creen ambos archivos de 60 s, que `validar` confirme el flujo y que tú lo confirmes en tu Mac. **No se continúa a las escenas ni a la interfaz hasta tu confirmación.**

### Fase 3 — escenas y maestro (implementada)
- Indexador DV y TS, detección de cortes por metadatos, división sin recodificar, manifiesto JSON, informe y «volver a dividir».
- Pruebas con los archivos de 60 s de la fase 2 y con flujos sintéticos para los casos límite (cambios de fecha, saltos de timecode, falta de metadatos, PAT/PMT ausente al inicio).

### Fase 4 — interfaz completa (implementada, pendiente de compilar/probar en el Mac)
- AppKit en español con el estilo descrito, control de cinta, vista previa, monitor, LCD, tabla de escenas, informes, selector de disco, manejo de espacio y cierre limpio.

### Fase 5 — empaquetado y verificación en tu Mac
- `.app` x86_64 para 10.13, firma ad-hoc, instrucciones de apertura si Gatekeeper avisa, prueba final con cinta real.

---

## 8. Riesgos y lo que no se puede probar sin tu hardware

| # | Riesgo | Nivel | Mitigación / qué hace falta |
|---|---|---|---|
| 1 | No puedo compilar ni ejecutar en macOS desde este equipo (Windows, sin Mac ni FireWire) | Alto | Todo el código de Mac se entrega para compilar y probar en tu Mac; los errores de compilación del SDK 10.14/10.13 se corrigen con los registros que me envíes |
| 2 | `tapecap` está declarado para macOS 11–15, no para 10.13 | Medio | Se ajusta a `-mmacosx-version-min=10.13` y `x86_64`; la fase 2 valida compilación, detección y captura reales en 10.13 |
| 3 | La cámara/deck puede no soportar PAUSA, o responder distinto a FF/REW | Medio | Se prueba en la fase 2; la UI muestra la respuesta AV/C real y ofrece alternativas (parar y rebobinar) |
| 4 | Metadatos HDV en cámaras no Sony (JVC/Canon): tapecap solo implementa Sony AUX | Alto si tu HDV no es Sony | Hay que conocer el modelo de tu cámara; si es JVC/Canon, añadir el parser de timecode en `user_data` de GOP y probar con una muestra real |
| 5 | Formato DV/HDV mal reportado por el oPCR en algún deck | Medio | Selector manual `Automático / DV / HDV` y validación del flujo recibido |
| 6 | Disco lleno o destino FAT32 (4 GB) | Alto | Aviso previo, monitorización de `statfs`, parada limpia y bloqueo/aviso en FAT32 |
| 7 | Corte de luz o cierre forzado durante la captura | Medio | Archivo `.part`, `fflush`/`fsync` periódicos, renombrado al finalizar y manifiesto con hash |
| 8 | Ausencia de `ffmpeg` o versión incompatible con 10.13 | Medio | La captura no depende de la vista previa; se incluye ruta configurable y búsqueda en `/usr/local/bin`, `/opt/local/bin` y binario embebido. La versión exacta se verifica en tu Mac |
| 9 | FireWire: adaptador Thunderbolt→FireWire, permisos de cámara, otro programa usando el dispositivo | Medio | Instrucciones de conexión; cerrar iMovie/Final Cut/Premiere/QuickTime; conceder permiso a la app si 10.13 lo pide |
| 10 | Firma de código y Gatekeeper | Bajo | Firma ad-hoc; en High Sierra se abre con clic derecho → Abrir la primera vez si está en cuarentena |

---

## 9. Datos que necesito antes de escribir código

1. **Rutas de Video Lab y FAULT.** Por ahora he encontrado:
   - FAULT: `C:\Users\hami\fault` (código fuente).
   - Video Lab: `C:\Users\hami\AppData\Local\Programs\VideoLab\runtime` (runtime instalado; no hay fuente editable).
   ¿Son esas las que querías pasar o hay otra carpeta de proyecto de Video Lab?
2. **Mac de pruebas:** modelo, versión exacta de macOS (¿10.13.6?), versión de Xcode o Command Line Tools instalada, y si la conexión FireWire es integrada o por adaptador Thunderbolt.
3. **Cámaras y cintas:** marca y modelo de cada cámara, y qué cintas tienes (MiniDV, Digital8, HDV) para probar DV y HDV.
4. **Confirmación de la arquitectura** (AppKit + C++14 con AVCVideoServices + vista previa opcional con FFmpeg) y del nombre `TapePreserve`.
5. **Espacio en disco y sistema de archivos** de la carpeta donde quieres guardar los maestros.

---

## 10. Anexo: referencia de comandos AV/C y eventos

- PLAY adelante: opcode `0xC3`, operando `0x75` (`kTapePlayForward` en `tapecap.cpp`).
- PLAY atrás: `0xC3`, `0x65`.
- STOP: `0xC4`, `0x60` (`kTapeWindStop`).
- FF: `0xC4`, `0x75` (`kTapeWindFastFwd`).
- REW: `0xC4`, `0x65` (`kTapeWindRewind`).
- PAUSA adelante: `0xC3`, `0x7D` (`kAVCTapePlayFwdPause` en `TapeSubunitController.h`); respaldo `0xC4`, `0x62`.
- Consulta de estado de transporte: opcode `0xD0`; consulta de timecode: opcode `0x51`.
- Formato en oPCR 0: opcode `0x19` (`0xA0` HDV/MPEG-TS, `0x80` DV).
- Callbacks de captura: DV → `DVFrameReceiveMessage` (`kDVFrameReceivedSuccessfully`, `kDVFrameCorrupted`, `kDVFrameDropped`, `kDVFrameWrongMode`); HDV → lotes de paquetes TS de 188 bytes.
