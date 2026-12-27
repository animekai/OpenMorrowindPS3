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
- [Datos del juego](#datos-del-juego)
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

**Meta 5 completada y verificada en hardware real** (`v0.1`, builds `1227-1759` → `1227-1850`).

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

## Por qué es difícil (y cómo se resolvió)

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

### 7. Los polígonos "se reescaneaban" al acercarse

Síntoma exacto reportado desde la consola: **de lejos el barco se veía normal, de cerca los
polígonos se volvían locos; quieto se mantenían, al moverse parecían re-escanearse.**

No era z-fighting (eso empeora de lejos, no de cerca). Se reprodujo la proyección
**numéricamente sobre el `.cel` real** en el host:

| Cámara | tris visibles | tris con NDC disparatado |
|--------|---------------|--------------------------|
| Lejos `(646,-904,357)` | 82894 | **0** (maxNDC 1.0) |
| Cerca de la superficie | 32629 | **32** (maxNDC **128**) |
| Dentro del casco | 26955 | 0 (maxNDC 17) |

La causa: se rechazaba el vértice con `w > 1.0f` pero **no se recortaba el triángulo**.
Cualquier vértice con `w` pequeño y `x`/`y` grande producía NDC de centenas, y el RSX
rasterizaba un triángulo gigante que barre la pantalla. Quietos son siempre los mismos
(estables); al moverte cambian de vértice cada frame → parpadeo.

**Solución:** recorte **Sutherland–Hodgman contra los 6 planos del frustum** en clip-space,
antes de la división perspectiva, con fan-triangulation del polígono convexo resultante
(máximo 9 vértices) y camino rápido para triángulos enteramente interiores:

```
near   f =  w - NEAR        left    f =  x + w
far    f =  FAR - w         right   f =  w - x
bottom f =  y + w           top     f =  w - y
```

Verificado de nuevo sobre el `.cel` real:

```
LEJOS   tris=82894  recortados=0      fueraNDC=0  maxNDC=0.9993
CERCA   tris=33308  recortados=51492  fueraNDC=0  maxNDC=1.0000
DENTRO  tris=28021  recortados=57599  fueraNDC=0  maxNDC=1.0000
```

`fueraNDC = 0` en todos los casos: ya ningún triángulo sale del rango `[-1, 1]`.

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

## Datos del juego

### ⚠️ Aviso legal — léelo antes de nada

**Este repositorio NO incluye ni un solo byte de datos del juego**, y no debe incluirlos
nunca. Los assets convertidos de *The Elder Scrolls III: Morrowind* contienen material con
copyright de Bethesda Softworks / ZeniMax Media.

- **Debes poseer una copia legítima del juego** para extraer los datos.
- **Nunca** subas, compartas ni adjuntes a issues los datos convertidos, los `.pkg` con
  datos dentro, ni capturas que los contengan.
- El converter **lee tu instalación local como entrada**; no la modifica ni la versiona.
- MWPSP / OpenMorrowind PS3 son proyectos de fans **no afiliados ni respaldados** por
  Bethesda Softworks ni ZeniMax Media.

Por eso `pkgfiles/` y la carpeta de datos de la consola están fuera de git (ver
[`.gitignore`](.gitignore)).

---

### Qué necesitas

| Requisito | Para qué |
|-----------|----------|
| **Morrowind** (juego base) | Fuente de los datos. Tribunal/Bloodmoon son opcionales |
| **Python 3.10+** | Ejecuta el converter de MWPSP |
| **MWPSP** (repo clonado) | Aporta `tools/convert/` y la lógica del juego |
| Dependencias de Python | `python3 -m pip install -r requirements.txt` (dentro de MWPSP) |

El converter resuelve `Morrowind.esm` y `Morrowind.bsa` a partir de la carpeta que apunte
`MW3DS_MORROWIND_DIR` (la que contiene `Morrowind.ini` y `Data Files/`).

---

### Paso 1 — Convertir los datos

Dentro del repo de **MWPSP**, apunta el converter a tu instalación y genera el paquete con
el **perfil `psp`** (el que produce celdas `MWC1` y texturas `PTX1`, que es lo que consume
este port):

```sh
# 1. Configura la ruta a tu Morrowind (no se sube a git)
cp .env.example .env
#    edita .env y pon:  MW3DS_MORROWIND_DIR=/ruta/a/tu/Morrowind

# 2. Instala las dependencias del converter
python3 -m pip install -r requirements.txt

# 3. Convierte (perfil PSP = MWC1 + PTX1)
MW3DS_PROFILE=psp MW3DS_OUT=out/psp-data \
  python3 tools/convert/level.py --max-tex 128
```

Notas importantes:

- El converter **siempre incluye** la nave de creación de personaje
  (`imperial_prison_ship`) y la oficina de censo de Seyda Neen.
- `--max-tex 128` es el valor por defecto y el recomendado: a 128 texels el set de
  texturas de una celda urbana cabe junto con su geometría. Subirlo a 256/512 gasta memoria
  y algunas texturas quedan aplazadas (se dibujan sin textura).
- Las expansiones se convierten con `--tribunal` / `--bloodmoon`, pero el port está
  validado contra el juego base.
- **Movies Bink omitidas**: no hay decoder Bink, así que los vídeos no se convierten.
- La salida va a `out/` (carpeta ignorada), **nunca** al repo.

Si ya tienes un paquete convertido con texturas de 16 bits, puedes re-codificarlo in situ
a PTX1 paletizado de 8 bits (la mitad de memoria):

```sh
python3 tools/convert/palettize.py <carpeta-de-datos>
```

---

### Paso 2 — Qué contiene el paquete

El resultado es un árbol de **~584 MB**. Esta es la estructura completa:

```
out/psp-data/
├── manifest.json              ← OBLIGATORIO. Identifica el paquete (ver abajo)
├── cell_entries.txt           nombre de celda → coordenadas (1128 entradas)
├── distant.bin                "distant land": mallas lejanas del exterior (9.5 MB)
├── map.ptx                    mapa mundial (PTX1)
├── map_d0.ptx … map_d3.ptx    tiles de detalle del mapa
│
├── game.json                  celda inicial, lista de celdas, spawn, clima,
│                              música, marcadores, quiz, levelup, mapa
├── game_gmst.json             GMST: fminwalkspeed, fbaserunmultiplier, climas…
├── game_objects_0…5.json      ítems, puertas, contenedores, NPCs, criaturas
├── game_scripts_0…1.json      scripts locales/globales compilados
├── game_dialogue_0…4.json     topics y respuestas pre-filtradas
├── game_journal.json          entradas de diario de las misiones
├── game_actors.json           actors / spawns
├── game_races.json            razas (peso, atributos, habilidades)
├── game_classes.json          clases y sus bonuses
├── game_birthsigns.json       signos zodiacales (birthsigns)
├── game_factions.json         facciones
├── game_spells.json           hechizos y poderes
├── game_voices.json           voces (Say / respuestas)
├── game_firstperson.json      meshes de brazos/armas en primera persona
├── game_ui.json               textos y layout de la interfaz
├── game_ref_cells.json        en qué celdas aparece cada reference
│
├── cells/                     GEOMETRÍA DE LAS CELDAS  (67 MB, 822 ficheros)
│   ├── 00/ … 3f/              shards por CRC32 del nombre & 63
│   │   ├── <celda>.cel        MWC1 v10/v11 — vértices, triángulos, batches
│   │   ├── <celda>.act        ACT1 — activadores, doors, containers
│   │   ├── <celda>.json       metadatos de la celda (bounds, water, lights)
│   │   ├── <celda>.aml        actor spawns de la celda
│   │   └── <celda>.skl        skeletons
│   └── actors/                shards de actors compartidos
│
├── tex/                       TEXTURAS DE MUNDO  (36 MB, 2617 .ptx)
│   └── 00/ … 3f/              shards por CRC32 del nombre COMPLETO (con .ptx)
│       └── tx_*.ptx           PTX1 v3, 8-bit paletizado (índices + CLUT)
│
├── snd/                       EFECTOS Y VOCES  (341 MB, 4225 .snd)
│   └── 00/ … 3f/              shards por CRC32 del nombre completo
│       └── *.snd              SND1 — PCM mono 16 bits
│
├── music/                     MÚSICA STREAMEDA  (102 MB, 15 .snd)
│   ├── music_explore_*.snd    música de exploración
│   ├── music_battle_*.snd     música de combate
│   └── music_special_morrowind_title.snd
│
├── fp/                        PRIMERA PERSONA  (15 MB)
│   ├── *.fpm                  meshes de brazos/armas (2363)
│   └── skeletons.skl          skeleton de primera persona
│
├── ui/                        INTERFAZ  (3.5 MB, 187 .ptx)
│   ├── font*.ptx              fuentes (gótica, daédrica, grande)
│   ├── icons_0…12.ptx         iconos de atributos/habilidades
│   ├── atlas.ptx, menu.ptx    atlas y menús
│   ├── keyicons/              iconos de tecla (38)
│   └── textures/              cursor, barras, menús (130)
│
└── art/                       ARTE  (9.6 MB, 135 ficheros)
    ├── splash/                splash screens (11)
    ├── book/, bookart/        libros y sus ilustraciones (14 + 34)
    ├── magicitem/             arte de objetos mágicos (32)
    ├── levelup/               subida de nivel (21)
    ├── birthsign/             signos (13)
    ├── water/                 texturas de agua (8)
    ├── hud/                   HUD (1)
    └── menu_morrowind.ptx     logo del menú
```

#### `manifest.json` — el paquete no arranca sin él

```json
{
  "magic": "MWPSP",
  "manifest_version": 1,
  "profile": "psp",
  "cell_format": "MWC1",
  "cell_versions": [10, 11],
  "texture_format": "PTX1",
  "texture_version": 3,
  "max_texture_edge": 128,
  "audio_format": "SND1-PCM16"
}
```

El runtime lo valida **antes** de cargar la base de datos: si falta, está corrupto, es de
otro perfil o los valores salen de rango, **arranca en error** en vez de caer a un fallback
silencioso. Si cambias el perfil de conversión, **regenera** el paquete.

#### El sharding (por qué hay carpetas `00/`…`3f/`)

Los ficheros se reparten en **64 subcarpetas** usando `CRC32(nombre) & 63`:

```python
shard = "%02x" % (zlib.crc32(nombre) & 63)
```

El detalle importa y es fácil de romper:

| Carpeta | Se shardea con… | Ejemplo |
|---------|-----------------|---------|
| `cells/` | el **stem** (sin extensión) | `imperial_prison_ship` → `cells/02/` |
| `tex/` | el nombre **completo con `.ptx`** | `tx_a_daedric_cuirass00.ptx` → `tex/00/` |
| `snd/` | el nombre **completo con `.snd`** | `sound_vo_a_f_hit_af010.snd` → `snd/00/` |

El motivo es de rendimiento: en FAT32 / Memory Stick escanear una carpeta con miles de
ficheros para abrir uno es carísimo. 64 shards planos lo arreglan.

#### Formatos que vas a encontrar

| Ext | Formato | Contenido |
|-----|---------|-----------|
| `.cel` | **MWC1** v10/v11 | Geometría: batches, vértices cuantizados a int16, índices u16, colores RGBA |
| `.act` | **ACT1** | Activadores, puertas, contenedores, traps |
| `.aml` | — | Actor spawns de una celda |
| `.skl` | — | Skeletons |
| `.ptx` | **PTX1** v3 | Texturas. En el perfil PSP van **paletizadas a 8 bits** (índices + CLUT RGBA8888), la mitad de memoria que los formatos de 16 bits |
| `.snd` | **SND1** | PCM mono 16 bits (efectos, voces y música) |
| `.fpm` | — | Meshes de primera persona (brazos/armas) |
| `.json` | **MWZ1** | JSON zlib-comprimido con cabecera propia (`"MWZ1"` + tamaño + datos) |
| `distant.bin` | **MWD1** / MWZ1 | Distant land del exterior |

> **Ojo con el endianess:** todo esto es **Little-Endian** (PC/PSP). El Cell es
> **Big-Endian**, así que el port hace byte-swap explícito con
> `__builtin_bswap16` / `__builtin_bswap32` en cada lectura. Olvidarlo produce bounds
> absurdos o crashes.

---

### Paso 3 — Copiar los datos a la PS3

El PKG **no lleva los datos del juego dentro** (serían ~584 MB y el PKG sería inmanejable).
El ejecutable los espera en una carpeta aparte del HDD, separada del install:

```
/dev_hdd0/openmorrowindps3/
```

Es decir, la estructura del paquete convertido va tal cual bajo esa ruta:

```
/dev_hdd0/openmorrowindps3/
├── manifest.json
├── game.json
├── cells/00/ … 3f/
├── tex/00/ … 3f/
├── snd/00/ … 3f/
├── music/
├── fp/
├── ui/
└── art/
```

Copia por FTP (anonimo) el árbol completo:

```sh
# con lftp (mirror recursivo, conserva la estructura)
lftp -u anonymous,anonymous@ 192.168.x.x -e "
  mirror --parallel 4 --reverse \
    out/psp-data /dev_hdd0/openmorrowindps3 ; quit"
```

O por bloques si prefieres FTP a mano: sube `manifest.json` y `game*.json` primero, luego
`cells/`, y después `tex/`, `snd/`, `music/`, `fp/`, `ui/`, `art/`.

> **Consejo:** `snd/` (341 MB) y `music/` (102 MB) son lo más pesado y **no hacen falta
> hasta la Meta 9** (audio). Para las metas 6–8 basta con `manifest.json`, `game*.json`,
> `cells/`, `tex/`, `ui/` y `art/` — unos **120 MB** en vez de 584.

#### Lo que sí va dentro del PKG

Solo lo mínimo para que el ejecutable arranque y dibuje algo, en `pkgfiles/`:

```
pkgfiles/
├── ICON0.PNG          icono del XMB (480x272, RGB)
├── PIC1.PNG           imagen de fondo de la ficha (1920x1080, RGB)
├── SND0.AT3           sonido de la ficha
└── USRDIR/
    └── ship.cel       la celda inicial (imperial_prison_ship), para la Meta 4/5
```

`ship.cel` es **una única celda** copiada de `cells/02/` del paquete convertido. El
ejecutable la busca en este orden dentro de la consola:

```
/dev_hdd0/game/MORR0004_/USRDIR/ship.cel
/dev_hdd0/game/MORR0004_/ship.cel
ship.cel
```

Si no la encuentra, el programa **arranca igual** y dibuja el triángulo rojo de fallback —
útil para verificar que el RSX y el bucle principal viven sin necesidad de la celda.

`ICON0` / `PIC1` / `SND0` son opcionales: si faltan, `make pkg` sigue generando el PKG y
solo cambia la presentación en el XMB.

---

### Qué datos consume cada meta

| Meta | Datos necesarios | ¿Dónde viven? |
|------|------------------|---------------|
| 1–3 | ninguno | — |
| 4–5 | `cells/02/imperial_prison_ship.cel` | **dentro del PKG** (`USRDIR/ship.cel`) |
| 6 | + `tex/**.ptx` (texturas de la celda) | `/dev_hdd0/openmorrowindps3/` |
| 7 | + `ui/**.ptx`, `game_ui.json` | `/dev_hdd0/openmorrowindps3/` |
| 8 | + `art/splash/`, `game.json` | `/dev_hdd0/openmorrowindps3/` |
| 9 | + `cells/**`, `snd/**`, `music/**`, `fp/**`, `distant.bin`, `map*.ptx` | `/dev_hdd0/openmorrowindps3/` |

Hoy (Meta 5) **solo se lee `ship.cel`**. Todo lo demás del paquete ya está convertida y
esperando en la carpeta de datos; se va cableando meta a meta.

---

### Verificar que el paquete está bien

Antes de copiar 584 MB a la consola, conviene validar el paquete en el host:

```sh
# 1. El manifest existe y es del perfil correcto
python3 -c "import json;print(json.load(open('out/psp-data/manifest.json')))"

# 2. La celda inicial se descodifica y tiene la forma esperada
python3 - <<'PY'
import zlib, struct
d = open('out/psp-data/cells/02/imperial_prison_ship.cel','rb').read()
assert d[:4] == b'MWC1', d[:4]
raw = zlib.decompress(d[8:])
ver, = struct.unpack_from('<I', raw, 4)
print('MWC1 version', ver, 'descomprimido', len(raw), 'bytes')
PY

# 3. Conteos (del orden de los de la tabla de arriba)
find out/psp-data/cells -name '*.cel' | wc -l
find out/psp-data/tex   -name '*.ptx' | wc -l
```

Y en la consola, el log del port (`/dev_hdd0/openmorrowindps3.log`) reporta lo que de
verdad carga:

```
SHIP: MWC1 v10 batches=117 verts=79955 indices=248682 tris=82894 textures=108 load=89ms
SHIP: bounds min=(-342.6,-782.7,-171.9) max=(363.4,1651.3,385.2)
```

Si el `MWC1 version` no es 10 ni 11, o el `manifest.json` no es del perfil `psp`, regenera
el paquete: el runtime lo rechaza a propósito en vez de fallar de forma confusa.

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