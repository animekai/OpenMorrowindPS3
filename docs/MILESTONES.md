# Milestones / Historial de builds

Cada milestone deja la consola en un estado **estable y verificado** antes de añadir la
siguiente capa de funcionalidad. Nada de "port completo de golpe".

---

## Resumen

| # | Meta | Build | Estado | Evidencia |
|---|------|-------|--------|-----------|
| 1 | Clear de pantalla celeste estable | — | ✅ | Sesión larga sin cuelgues |
| 2 | Salida limpia a XMB (`START+SELECT`) | — | ✅ | `SHUTDOWN limpio` + regreso a XMB |
| 3 | Triángulo rojo centrado | `1227-1706` | ✅ | ~3 min estable |
| 4 | Geometría del barco (`imperial_prison_ship.cel`) | `1227-1722` | ✅ | **5m27s**, 19,469 frames, 0 errores |
| 5 | Cámara + movimiento continuo + FPS | `1227-1759` | ✅ | ~60 FPS, 82,894 tris/frame |
| 6 | Texturas `PTX1` | — | ⏳ | — |
| 7 | Texto / menú / HUD | — | ⏳ | — |
| 8 | Loading screen y cambio de celda | — | ⏳ | — |
| 9 | Integración modular de MWPSP | — | ⏳ | — |

---

## Detalle por milestone

### Meta 1 — Clear estable

Objetivo: confirmar que el RSX inicializa, el command buffer vive y el clear de color se
mantiene sin stalls.

Resultado: pantalla celeste estable en sesión larga.

---

### Meta 2 — Salida limpia

Objetivo: poder salir del ejecutable a XMB sin cuelgues, tanto por botón PS (`SYSUTIL_EXIT_GAME`)
como por `START+SELECT`.

Resultado: `SHUTDOWN limpio` en el log y retorno correcto a XMB.

---

### Meta 3 — Geometría mínima

Objetivo: dibujar un triángulo centrado y sostenerlo.

Build `1227-1706` → snapshot `015_1227-1706_gcmrsx_triangulo_estable_3min`.

Resultado: ~3 minutos estables. Aquí se confirma el patrón de flip definitivo.

---

### Meta 4 — La celda completa

Objetivo: cargar y dibujar `imperial_prison_ship.cel`.

Build `1227-1722` → snapshot `016_1227-1722_gcmrsx_barco_5min_estable`.

```
327146 ms   (~5m27s)
19469       frames a 60 fps
15          CB WRAP limpios
0           WARN / ERROR / TIMEOUT / flip skip
arena=41292 KiB  usado=32771 KiB  libre=8520 KiB   (memoria estable)
```

Datos de la celda:

```
MWC1 v10 · MWZ1
117 batches · 79955 verts · 248682 indices · 82894 tris · 108 texturas
```

---

### Meta 5 — Cámara y movimiento

Builds: `1227-1750` (primer intento) → `1227-1754` → `1227-1759` (verificada) →
`1227-1833` (Z24S8 + velocidad MWPSP + L1/R1 debug).

#### Bug 1: el barco desaparecía y volvía el triángulo rojo

Se liberaba la malla (`shipCellFree`) justo después del upload inicial, pero la reproyección
de cada frame necesita los vértices en mundo. `numTris` quedaba a 0 → 0 triángulos →
el renderer caía al fallback.

```
SHIP: frame=0   tris=0 culled=0     ❌
SHIP: frame=60  tris=0 culled=0     ❌
```

Fix: mantener la malla viva todo el ciclo de vida.

```
SHIP: frame=0   tris=82894 culled=0 ✅
```

#### Bug 2: la cámara giraba sola

En los frames con `len == 0` el pad rellena `ANA_*=0`, y `normAxis(0)` lo interpretaba como
"stick al máximo" → `in=(1,-1,1,1)`.

Fix: leer analógicos **solo si `len > 0`** y retener el último estado válido.

#### Bug 3: la geometría explotaba en estrella

`shipCellBuildMvp()` guarda la matriz por **filas**, pero `shipCellProject()` leía la
**columna 3** como `w`. La traslación de la cámara terminaba siendo el denominador de la
división perspectiva.

Verificado numéricamente sobre el `.cel` real **antes** de recompilar:

```
antes:  x(-0.57, 70.99)   y(-65.40, 43.64)   z(-67.2, 8.2)    ❌
ahora:  z(0.64, 0.99)     geometría coherente                  ✅
```

Además se ajustó la cámara inicial a una vista 3/4 cercana
(`pos=(646,-904,357)`, `yaw=2.114`, `pitch=-0.128`, `FOV=70`) validada contra los bounds de
la celda, de modo que los 82,894 triángulos caben enteros en pantalla.

#### Resultado verificado (`1227-1759`)

```
91225 ms  (~1m31s)
4041      frames
82894     tris/frame, 0 culled
FPS avg ~59.9 · min ~52
0         WARN / ERROR / TIMEOUT
```

#### Ajustes posteriores (`1227-1833`)

- **Depth Z16 → Z24S8** (`pitch = w*4`, clear `0xFFFFFF00`): más precisión de profundidad.
- **Velocidad calzada con MWPSP**: 90 u/s → **150 u/s** (walk) y el sprint pasa de ×1.8 a
  **×2.25** (337.5 u/s), que son los valores reales de `walkSpeedFor`/`runSpeedFor`.
- **L1/R1** ajustan la velocidad de caminata en vivo (debug, ±25 u/s, clamp 10–1500).

Log de `1227-1833`: 145590 ms (~2m25s), 6545 frames, **0 WARN/ERROR/TIMEOUT**, salida
limpia. Pero el usuario reportó que **de lejos el barco se veía normal y de cerca los
polígonos se volvían locos**.

#### Bug 4: los polígonos "se reescaneaban" al acercarse (`1227-1850`)

No era z-fighting (eso empeora de lejos). Se reprodujo la proyección numéricamente sobre el
`.cel` real en el host:

```
LEJOS  (646,-904,357)   tris=82894   tris con NDC disparatado = 0     maxNDC 1.0
CERCA  surface          tris=32629   tris con NDC disparatado = 32    maxNDC 128.3
CERCA  inside hull      tris=26955   tris con NDC disparatado = 0     maxNDC 17.0
```

Causa: se rechazaba el vértice con `w > 1.0f` pero **no se recortaba el triángulo**.
Cualquier vértice con `w` pequeño y `x`/`y` grande producía NDC de centenas y el RSX
rasterizaba un triángulo gigante que barre la pantalla. Quietos son siempre los mismos
(estables); al moverte cambian de vértice cada frame → parpadeo.

Fix: **recorte Sutherland–Hodgman contra los 6 planos del frustum** en clip-space antes de
la división perspectiva, fan-triangulation del polígono convexo resultante (máx. 9 verts) y
camino rápido para triángulos enteramente interiores.

Verificado de nuevo sobre el `.cel` real:

```
LEJOS   tris=82894  recortados=0      fueraNDC=0  maxNDC=0.9993
CERCA   tris=33308  recortados=51492  fueraNDC=0  maxNDC=1.0000
DENTRO  tris=28021  recortados=57599  fueraNDC=0  maxNDC=1.0000
```

---

## Historial de cuelgues (para no repetir errores)

| Build | Síntoma | Causa raíz |
|-------|---------|------------|
| `1222-0050` | Freeze | `rsxFinish()` en cada frame |
| `0133` | Freeze | CB = 0x10000 con host de 1 MB |
| `0201` | Freeze | CB = 0x80000 sin `gcmSetWaitFlip` |
| `0337` | Freeze | Añadido `gcmSetWaitFlip` (bloqueante) |
| `0427` | Freeze | `ctrl->put = 0x1000` manual sin JUMP (`get=0x2000000`) |
| `1227-1706` | ✅ estable | Patrón completo de flip |
| `1227-1722` | ✅ estable | + geometría del barco |
| `1227-1759` | ✅ estable | + cámara dinámica |

---

## Convención de nombres

Cada PKG lleva la fecha y hora **exacta de compilación**:

```
OpenMorrowindPS3_v0.1_gcmrsx_MMDD-HHMM.pkg
```

Ese mismo sello viaja dentro del `PARAM.SFO` (`TITLE`), lo que permite confirmar en la
consola qué build se instaló realmente.

Los snapshots verificados se guardan como:

```
NNN_MMDD-HHMM_gcmrsx_<descripcion>
```

con `INFO.txt` (build, PKG, resultado verificado) y `NOTAS.txt` (qué hace y qué queda).