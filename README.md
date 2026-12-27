<div align="center">

# OpenMorrowind PS3

**Un port de [MWPSP](https://github.com/Kenzuka/MWPSP) a PlayStation 3 real — sin emulator, sin OpenGL, solo RSX/GCM.**

`The Elder Scrolls III: Morrowind` corriendo de forma progresiva en hardware Cell,
construido milestone a milestone y verificado en consola con telemetría agresiva.

![PS3](https://img.shields.io/badge/platform-PlayStation%203-003087?style=for-the-badge&logo=playstation&logoColor=white)
![RSX](https://img.shields.io/badge/renderer-RSX%20GCM-ff6600?style=for-the-badge)
![Toolchain](https://img.shields.io/badge/toolchain-PSL1GHT-blue?style=for-the-badge)
![Version](https://img.shields.io/badge/version-v0.1-lightgrey?style=for-the-badge)
![Status](https://img.shields.io/badge/status-meta%205-yellow?style=for-the-badge)

</div>

---

## Tabla de contenidos

- [¿Qué es esto?](#qué-es-esto)
- [Estado actual](#estado-actual)
- [Por qué es difícil (y cómo se resolvio)](#por-qué-es-difícil-y-cómo-se-resolvió)
- [Arquitectura](#arquitectura)
- [Controles](#controles)
- [Compilar](#compilar)
- [Instalar en la consola](#instalar-en-la-consola)
- [Telemetría](#telemetría)
- [Roadmap](#roadmap)
- [Assets y datos del juego](#assets-y-datos-del-juego)
- [Créditos](#créditos)

---

## ¿Qué es esto?

**OpenMorrowind PS3** es el intento de correr *The Elder Scrolls III: Morrowind* —usando los
datos y la lógica de [MWPSP](https://github.com/Kenzuka/MWPSP), el port a PSP— sobre una
**PlayStation 3 Super Slim con HEN**, sin ninguna capa de emulación:

- ❌ **No** es un emulador de PSP. No hay un PSP simulado encima.
- ❌ **No** usa OpenGL, Vulkan ni SDL.
- ❌ **No** usa `libtiny3d` ni el framebuffer de CPU (se probó y se descartó por rendimiento).
- ✅ Usa **RSX/GCM directamente**: command buffer propio, shaders RSX, `rsxDrawVertexArray`,
  doble buffer de color y flip gestionado a mano.
- ✅ Todo el pipeline de datos (celdas `MWC1`, texturas `PTX1`, `GMST`, scripts) se lee del
  formato original de Morrowind con **byte-swapping Big-Endian explícito**, porque los datos
  son Little-Endian (PC/PSP) y el Cell es Big-Endian.

La idea es **ir subiendo de meta**: cada milestone deja la consola en un estado estable y
verificado antes de añadir la siguiente capa. Nada de "port completo de golpe".

---

## Estado actual

**Meta 5 completada y verificada en hardware real** (`v0.1`, build `1227-1759`).

| Meta | Contenido | Estado |
|------|-----------|--------|
| **1** | Clear de pantalla celeste estable en RSX | ✅ Verificado |
| **2** | Salida limpia a XMB con `START+SELECT` | ✅ Verificado |
| **3** | Triángulo rojo centrado, ~3 min sin cuelgues | ✅ Verificado |
| **4** | Geometría del barco: `imperial_prison_ship.cel` (MWC1 v10) | ✅ Verificado, 5m27s estable |
| **5** | **Cámara libre + movimiento continuo + telemetría de FPS** | ✅ Verificado, ~60 FPS |
| 6 | Texturas `PTX1` sobre la geometría | ⏳ Pendiente |
| 7 | Texto / menú / HUD | ⏳ Pendiente |
| 8 | Loading screen y transición de celdas | ⏳ Pendiente |
| 9 | Integración modular del resto de MWPSP | ⏳ Pendiente |

### Lo que ya funciona en la Meta 5

- **Carga real de una celda de Morrowind**: `imperial_prison_ship.cel`
  - formato **MWC1 v10** con compresión **MWZ1** (zlib)
  - **117** batches, **79,955** vértices únicos, **82,894** triángulos, **108** texturas declaradas
  - decodificación de `unplane` + `undelta16` (delta encoding por componente)
  - carga completa en **~103 ms**
- **Renderizado GPU-only**: los vértices se proyectan en el PPU una sola vez por frame
  (por vértice único, no por índice), se expanden a una lista no indexada en clip-space y se
  suben con **un único `rsxDrawVertexArray`**.
- **Cámara dinámica** con yaw/pitch/FOV y movimiento continuo independiente de la tasa de
  refresco (integración `estado * velocidad * dt`).
- **Doble buffer de posiciones en memoria RSX**: cero `malloc`/`free` por frame.
- **Velocidad calzada con los valores reales del juego** (ver [Controles](#controles)).
- **Telemetría completa** en `/dev_hdd0/openmorrowindps3.log`: FPS avg/min, heartbeat de
  cámara, memoria, wraps del command buffer y contadores de culled.

### Números medidos en la consola

```
91225 ms  (~1m31s)   sesión continua
4041      frames
82894     triángulos por frame
0         triángulos culled (cámara inicial)
~59.9 FPS promedio   ~52 FPS mínimo
0         WARN / ERROR / TIMEOUT / flip skip
~60       FPS con 15 CB WRAP limpios
```

---

## Por qué es difícil (y cómo se résolvió)

Esta sección es la parte interesante del port: **la mayoría del tiempo no se fue en gráficos,
sino en que el RSX se cuelgue**.

### 1. El command buffer de 32 KB se moría

El command buffer por defecto de PSL1GHT es diminuto. Con un pipeline real se llena en
questones de frames y el callback de espacio volvía a dispararse constantemente.

**Solución:** command buffer de **8 MB** (`CMD_SIZE = 0x800000`) con host de 32 MB, y un
`makeRoom()` que antes de cada frame, si queda poco espacio, emite un `rsxSetJumpCommand`
al inicio del buffer y espera a que el RSX salga de la zona pendiente.

```
CB WRAP cada ~1443 frames (~24 s) — 15 wraps limpios en 5m27s, cero stalls
```

### 2. El "fix" manual del puntero `put` rompía todo

Resetear `ctrl->put = 0x1000` a mano sin un JUMP previo deja el `get` del RSX en una
dirección inválida (`0x2000000`) y la consola se congela. Esto costó **cuatro builds
consecutivos** diagnosticar.

**Solución:** adoptar el patrón completo de *flip* probado en hardware:
`flipDone()` (poll no bloqueante) → `rsxSetWriteBackendLabel` → `gcmResetFlipStatus` →
`gcmSetFlip` → `rsxFlushBuffer`. **Nunca** `rsxFinish()` por frame.

### 3. Historial de cuelgues (para no repetir errores)

| Build | Síntoma | Causa |
|-------|---------|-------|
| `1222-0050` | Freeze | `rsxFinish()` en cada frame |
| `0133` | Freeze | CB = 0x10000 con host de 1 MB |
| `0201` | Freeze | CB = 0x80000 sin `gcmSetWaitFlip` |
| `0337` | Freeze | Añadido `gcmSetWaitFlip` (bloqueante) |
| `0427` | Freeze | `ctrl->put = 0x1000` manual sin JUMP |
| `1227-1706` | ✅ estable | Patrón completo de flip |
| `1227-1722` | ✅ estable | + geometría del barco, 5m27s |
| `1227-1759` | ✅ estable | + cámara dinámica, ~60 FPS |

### 4. Z-fighting por precisión de profundidad

Con un depth buffer **Z16** y un plano cercano/lejos `1 / 15000`, a la distancia del barco cada
paso del buffer de profundidad equivalía a **decenas de unidades del mundo**. Las caras casi
coplanarias de la celda peleaban por dibujarse y parpadeaban al mover la cámara.

**Solución:** depth **Z24S8** (`pitch = width * 4`, clear `0xFFFFFF00`) y plano
`near/far = 2 / 8000`. Precisión sub-décima de unidad a la distancia de la celda.

### 5. El input "cortaba" el movimiento

`ioPadGetData()` devuelve `len == 0` en frames intermitentes y rellena los analógicos a `0`.
El código original exigía `len > 0` para aceptar la lectura, así que el personaje se
congelaba en cuanto una lectura fallaba; y peor aún, `normAxis(0)` interpretaba el `0`
como *"stick empujado al máximo"*, haciendo que la cámara girara sola.

**Solución:**
- `padValid = (dataRc == 0) && padConnected` (sin exigir `len > 0` para los botones)
- los **analógicos** solo se leen si `len > 0`; si no, se **retiene el último estado válido**
- la integración de movimiento es `estado * velocidad * dt` **todos los frames**, nunca un
  impulso por frame

### 6. Una matriz transpuesta

`shipCellBuildMvp()` guarda la matriz por **filas**, pero `shipCellProject()` leía la
**columna 3** como `w`. El resultado: la división perspectiva usaba la traslación de la
cámara como denominador y toda la geometría explotaba radialmente desde el centro de la
pantalla (NDC hasta `x = 71`).

Se verificó la corrección **numéricamente sobre el `.cel` real** antes de recompilar:

```
antes:  x(-0.57, 70.99)   y(-65.40, 43.64)   z(-67.2, 8.2)    ❌
ahora:  z(0.64, 0.99)     geometría coherente                  ✅
```

---

## Arquitectura

```
┌─────────────────────────────────────────────────────────────┐
│  PPU (Cell Broadband Engine, Big-Endian)                    │
│                                                             │
│  main.cpp ── bucle principal, entrada, cámara, FPS          │
│     │                                                       │
│     ├── ship_cell.cpp ── MWC1 v10 + MWZ1 → malla de mundo   │
│     │        • byte-swap BE, unplane/undelta16              │
│     │        • MVP por frame, proyección de verts únicos    │
│     │        • culling near/frustum, expansión a tris       │
│     │                                                       │
│     ├── renderer_gcm.cpp ── RSX/GCM                         │
│     │        • command buffer 8 MB + makeRoom()/JUMP        │
│     │        • shaders RSX cargados 1 vez en init           │
│     │        • doble buffer de posiciones (memcpy, no alloc)│
│     │        • flip gestionado a mano                       │
│     │                                                       │
│     └── ps3_log.cpp ── telemetría a /dev_hdd0               │
└─────────────────────────────────────────────────────────────┘
                            │
                            ▼
                 ┌──────────────────────┐
                 │  RSX (GPU)           │
                 │  1280x720, Z24S8     │
                 │  1 draw por frame    │
                 └──────────────────────┘
```

### Decisiones de diseño

| Decisión | Motivo |
|----------|--------|
| Proyectar en el PPU y subir clip-space | El RSX lee la malla ya transformada: 1 solo `rsxDrawVertexArray`, sin state changes por batch |
| Proyectar por **vértice único** | 79,955 vértices en vez de 248,682 índices → 3× menos trabajo de PPU |
| Doble buffer de posiciones | Nunca pisar el buffer que el RSX está leyendo; cero allocs por frame |
| Colores estáticos | No cambian entre frames; se suben una vez |
| Shaders cargados en `init` | Recargarlos por frame era un coste grande e innecesario |
| Viewport/scissor reaplicados por frame | Algunas configuraciones los pierden tras el flip |
| `SHIP_MAX_TRIS_PER_FRAME` | Perilla de diagnóstico para medir el coste de triángulos |

---

## Controles

| Entrada | Acción |
|---------|--------|
| **Joy izquierdo** | Adelante / atrás + strafe |
| **L3** (clic joy izq.) | Correr (×2.25) |
| **Joy derecho** | Cámara yaw / pitch |
| **L2 / R2** | Bajar / subir altura (vuelo debug) |
| **L1 / R1** | Disminuir / aumentar velocidad de caminata (debug) |
| **D-Pad ↑ / ↓** | FOV +2° / −2° (debug) |
| **SELECT + L1** | Reset de cámara a la vista inicial |
| **START + SELECT** | Salir a XMB |
| **PS button** | `SYSUTIL_EXIT_GAME` |

### Velocidad: los valores reales del juego

La velocidad no es arbitraria. Se calzó con la lógica y los `GMST` de MWPSP:

```
walkSpeedFor(speed) = fminwalkspeed + 0.01 * speed * (fmaxwalkspeed - fminwalkspeed)
                    = 100 + 0.01 * 50 * 100
                    = 150 u/s

runSpeedFor(...)    = walk * (0.01 * athletics * fathleticsrunbonus + fbaserunmultiplier)
                    = 150 * (0.01 * 50 * 1.0 + 1.75)
                    = 337.5 u/s
```

> Los pasos de velocidad con `L1/R1`, el FOV con el D-Pad y la altura con `L2/R2` son
> **herramientas de debug**. En la fase de gameplay se eliminan.

---

## Compilar

### Dependencias

- **PSL1GHT** (`psl1ght`)
- **ps3toolchain** (toolchain `powerpc64-ps3-elf`)
- **zlib** compilada para PPU (los datos MWC1/MWZ1 vienen comprimidos)
- Python 3 (para el script de despliegue)

### Variables de entorno

```bash
export PS3DEV=/ruta/a/ps3toolchain
export PSL1GHT=/ruta/a/psl1ght
export PATH=$PATH:$PS3DEV/bin:$PS3DEV/ppu/bin:$PS3DEV/spu/bin
```

> El `Makefile` deriva las rutas de zlib a partir de `$PS3DEV`, así que no hay rutas
> absolutas quemadas.

### Build

```bash
make clean
make pkg
```

Esto genera:

```
OpenMorrowindPS3_v0.1_gcmrsx_MMDD-HHMM.pkg
OpenMorrowindPS3_v0.1_gcmrsx_MMDD-HHMM.gnpdrm.pkg
```

El nombre del PKG lleva la **fecha y hora exacta de compilación**, y ese mismo sello viaja
dentro del `PARAM.SFO` (`TITLE`) para poder confirmar en la consola qué build se instaló.

| Campo | Valor |
|-------|-------|
| `TITLE_ID` / `APPID` | `MORR0004` |
| `CONTENTID` | `UP0001-MORR0004_00-0000000000000000` |
| Versión | `v0.1` |

### Estructura

```
.
├── Makefile
├── source/
│   ├── main.cpp              bucle, entrada, cámara, FPS
│   ├── renderer_gcm.cpp      RSX/GCM: command buffer, shaders, flip
│   ├── renderer_gcm.h
│   ├── ship_cell.cpp         MWC1 → malla de mundo + MVP + proyección
│   ├── ship_cell.hpp
│   ├── mwc1_cell_ps3.cpp     parser MWC1/MWZ1 (byte-swap BE)
│   ├── mwc1_cell_ps3.hpp
│   ├── mwc1_vp_ucode.h       vertex program RSX
│   ├── mwc1_fp_ucode.h       fragment program RSX
│   ├── ps3_log.cpp/.h        telemetría
│   ├── ps3_memory.h          reporte de memoria
│   └── ps3_compat.h
├── pkgfiles/                 assets del PKG (ver más abajo)
├── tools/
│   └── deploy_pkg.py         subida FTP + instalación webMAN + verificación
└── docs/
    ├── ARCHITECTURE.md
    └── MILESTONES.md
```

---

## Instalar en la consola

Requiere una PS3 con **HEN** y **webMAN MOD**, accesible por FTP.

```bash
export PS3_HOST=192.168.x.x          # IP de tu consola
python3 tools/deploy_pkg.py \
    OpenMorrowindPS3_v0.1_gcmrsx_MMDD-HHMM.pkg \
    OpenMorrowindPS3_v0.1_gcmrsx_MMDD-HHMM.pkg \
    MMDD-HHMM \
    MORR0004
```

El script hace, en este orden:

1. Sube el `.pkg` por FTP a `/dev_hdd0/packages/`
2. Dispara la instalación con `http://<host>/install.ps3/dev_hdd0/packages/<pkg>`
3. Espera y **verifica** que aparezca el `TITLE_ID` instalado
4. **Borra el `.pkg` de la consola** (deja el HDD limpio)

> La IP de la consola **no** está quemada en el repo: se pasa por `PS3_HOST` o por argumento.

---

## Telemetría

Cada build escribe dos archivos en la consola:

| Archivo | Contenido |
|---------|-----------|
| `/dev_hdd0/openmorrowindps3.log` | Log detallado con timestamps y nombre exacto del PKG |
| `/dev_hdd0/openmorrowindps3_diag.log` | Marcadores crudos (wraps, flips, frames) |

Se borran antes de cada prueba para no mezclar sesiones.

### Ejemplo de salida

```
[22:57:02] [INFO] [2381ms] [BOOT] [PAD] mask=0x0000 len=8 LH=128 LV=128 RH=128 RV=128 conn=1
[22:57:02] [INFO] [2400ms] [BOOT] SHIP: MWC1 v10 batches=117 verts=79955 indices=248682 tris=82894 textures=108 load=89ms
[22:57:02] [INFO] [2400ms] [BOOT] SHIP: bounds min=(-342.6,-782.7,-171.9) max=(363.4,1651.3,385.2)
[22:57:03] [INFO] [2905ms] [BOOT] FPS avg=59.0 min=38.9 dt=16.70ms avgDt=16.94ms frames=30 pad=1
[22:57:03] [INFO] [2911ms] [BOOT] HEARTBEAT frame=31 t=2911ms cam=(646.0,-904.0,357.0) yaw=2.114 pitch=-0.128 fov=70.0 spd=150.0 in=(0.00,0.00,0.00,0.00) padBad=0
```

Campos útiles para diagnóstico:

- `FPS avg / min / dt / avgDt` → fluctuaciones al mover la cámara
- `SHIP: frame=N tris=... culled=...` → cuánta geometría se está enviando de verdad
- `cam=(...) yaw pitch fov spd` → estado de la cámara en el heartbeat
- `padBad` → lecturas del pad descartadas por `len == 0`
- `CB WRAP` en el log crudo → wraps del command buffer

---

## Roadmap

- [x] **Meta 1** — Clear estable en RSX
- [x] **Meta 2** — Salida limpia a XMB
- [x] **Meta 3** — Geometría mínima verificada
- [x] **Meta 4** — Celda `MWC1` completa (barco)
- [x] **Meta 5** — Cámara + movimiento + FPS
- [ ] **Meta 6** — Texturas `PTX1` (hoy la geometría va a color por vértice, sin texturas)
- [ ] **Meta 7** — Texto, menú y HUD
- [ ] **Meta 8** — Loading screen y cambio de celda
- [ ] **Meta 9** — Integración modular del resto de MWPSP (interiores, exterior, NPCs, audio)

### Pendientes técnicos conocidos

- Colisión y física del jugador (hoy es vuelo libre con `L2/R2`)
- Backface culling y orden de dibujo para reducir relleno
- Streaming de texturas `PTX1` desde el HDD

---

## Assets y datos del juego

**Este repositorio NO incluye datos del juego.**

Los assets binarios (`pkgfiles/`) no se versionan. Para construir un PKG funcional necesitas
colocarlos tú mismo en `pkgfiles/`:

```
pkgfiles/
├── ICON0.PNG          icono del XMB (480x272)
├── PIC1.PNG           imagen de fondo (1920x1080)
├── SND0.AT3           sonido de la ficha
└── USRDIR/
    └── ship.cel       celda MWC1 de Morrowind (imperial_prison_ship)
```

`ship.cel` se obtiene de los datos de *The Elder Scrolls III: Morrowind* a través de un
paquete de datos compatible con MWPSP. **Debes poseer el juego original.**

Si `pkgfiles/` está vacío, `make pkg` sigue generando el PKG (el ejecutable corre y dibuja
el triángulo de fallback), pero sin la celda ni la presentación del juego.

---

## Créditos

- [MWPSP](https://github.com/Kenzuka/MWPSP) — el port a PSP del que se toman los datos,
  los formatos y la lógica de juego.
- [PSL1GHT](https://github.com/ps3dev/psl1ght) — toolchain y librerías para PS3 homebrew.
- El patrón de command buffer / flip se validó contra implementaciones existentes de
  renderizado GCM en PS3 homebrew.

*The Elder Scrolls III: Morrowind* es una marca registrada de Bethesda Softworks. Este
proyecto es un experimento técnico personal de ingeniería inversa y renderizado; no está
afiliado ni respaldado por Bethesda.

---

<div align="center">

**Hecho con PSL1GHT, RSX/GCM y demasiadas sesiones de telemetría.**

</div>