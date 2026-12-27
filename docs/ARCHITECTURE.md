# Arquitectura

Documento técnico del port de MWPSP a PlayStation 3.

---

## 1. Resumen

```
┌───────────────────────────────────────────────────────────────────┐
│  PPU — Cell Broadband Engine (Big-Endian)                         │
│                                                                   │
│  main.cpp                                                         │
│    bucle principal · entrada DualShock 3 · cámara · FPS           │
│      │                                                            │
│      ├─ ship_cell.cpp                                             │
│      │    MWC1 v10 + MWZ1 → malla de mundo                        │
│      │    byte-swap BE · unplane · undelta16                      │
│      │    MVP por frame · proyección de vértices únicos           │
│      │    culling near/frustum · expansión a lista no indexada    │
│      │                                                            │
│      ├─ renderer_gcm.cpp                                          │
│      │    command buffer 8 MB · makeRoom()/rsxSetJumpCommand      │
│      │    shaders RSX cargados una vez en init                    │
│      │    doble buffer de posiciones (memcpy, sin alloc por frame)│
│      │    flip gestionado a mano                                  │
│      │                                                            │
│      └─ ps3_log.cpp / ps3_memory.h                                │
│           telemetría y reporte de memoria                         │
└───────────────────────────────────────────────────────────────────┘
                              │
                              ▼
                   ┌───────────────────────┐
                   │  RSX — GPU            │
                   │  1280x720 · Z24S8     │
                   │  1 draw por frame     │
                   └───────────────────────┘
```

---

## 2. El pipeline de datos: de `.cel` a triángulos

### 2.1 Formato MWC1

Las celdas de Morrowind usan el contenedor **MWC1**. El archivo viene comprimido con
**MWZ1**, que es zlib con cabecera propia:

```
offset 0   "MWZ1"  (4 bytes)
offset 4   tamaño descomprimido (u32 LE)
offset 8   datos zlib
```

Todo el parsing hace **byte-swapping explícito** (`__builtin_bswap16/32`) porque los datos
son Little-Endian y el Cell es Big-Endian. Olvidarlo produce bounds absurdos o crashes.

### 2.2 Estructura de un batch

Cada batch declara `vertices`, `indices` y una textura. Los vértices vienen **cuantizados a
int16** con un origen y un paso (`point_origin` / `point_scale`) por batch:

```
posición_real[k] = point_origin[k] + int16_value[k] * point_scale[k]
```

Antes de decodificar hay que deshacer dos capas de compresión:

| Paso | Función | Qué hace |
|------|---------|----------|
| 1 | `unplane()` | Reordena los planos (interleaved → planar) |
| 2 | `undelta16()` | Reconstruye el delta encoding por componente |

### 2.3 Malla de mundo

`ship_cell.cpp` consolida todos los batches en una única malla:

```cpp
struct ShipMesh {
    float*    worldPos;  // 3 floats por vértice ÚNICO
    uint32_t* colors;    // 1 u32 por vértice único (bytes R,G,B,A en BE)
    uint32_t* triIdx;    // 3 índices u32 por triángulo
    uint32_t  numVerts;
    uint32_t  numTris;
};
```

Para `imperial_prison_ship.cel`:

```
batches   117
verts     79955   (únicos, consolidados)
indices   248682
tris      82894
textures  108     (aún sin usar en Meta 5)
carga     ~103 ms
```

> **Detalle importante:** los índices originales son `uint16`, pero el mesh consolidado tiene
> **79,955 vértices**, que desborda los 65,535. Por eso la tabla de índices se expande a
> `uint32` durante la carga.

---

## 3. Cámara y proyección

### 3.1 MVP

`shipCellBuildMvp()` construye `perspective * lookAt` y la guarda **por filas**:

```
mvp[i*4 + j] = M.row[i][j]
```

Es una convención fácil de romper: la proyección debe leer **filas**, no columnas.

```cpp
// clip[row] = sum(mvp[row*4 + col] * v[col])
float w = mvp[12]*x + mvp[13]*y + mvp[14]*z + mvp[15];
clipX = (mvp[0]*x + mvp[1]*y + mvp[2]*z  + mvp[3])  / w;
clipY = (mvp[4]*x + mvp[5]*y + mvp[6]*z  + mvp[7])  / w;
clipZ = (mvp[8]*x + mvp[9]*y + mvp[10]*z + mvp[11]) / w;
```

Leer la columna 3 (`mvp[3], mvp[7], mvp[11]`) como `w` hace que la división perspectiva use
la traslación de la cámara como denominador: la geometría explota radialmente desde el
centro de la pantalla.

### 3.2 Proyección una vez por vértice

En vez de proyectar los 248,682 índices, se proyectan los **79,955 vértices únicos** y luego
se expanden los triángulos copiando los 4 floats ya transformados:

```cpp
memcpy(outClip + outVerts*4,       cp + i0*4, 4 * sizeof(float));
memcpy(outClip + (outVerts+1)*4,   cp + i1*4, 4 * sizeof(float));
memcpy(outClip + (outVerts+2)*4,   cp + i2*4, 4 * sizeof(float));
```

Esto reduce un ~68% el trabajo de la PPU por frame.

### 3.3 Culling y recorte del frustum

El vertex se guarda en **clip-space sin dividir** (`x, y, z, w`). Después, por triángulo:

1. **Camino rápido**: si los 3 vértices están dentro de los 6 planos, se dividen y se
   emiten directamente (caso habitual cuando la cámara está lejos).
2. **Recorte Sutherland–Hodgman** contra los 6 planos si algún vértice lo viola:

```
near   f =  w - NEAR        left    f =  x + w
far    f =  FAR - w         right   f =  w - x
bottom f =  y + w           top     f =  w - y
```

3. **Fan-triangulation** del polígono convexo resultante (máximo 9 vértices).

> **Por qué es obligatorio recortar y no solo rechazar vértices:** un triángulo que
> atraviesa el near plane (o los planos laterales, con la cámara dentro de la geometría)
> tiene un vértice con `w` pequeño y `x`/`y` grandes. Dividir por ese `w` produce NDC de
> centenas (medido: hasta **445**) y el RSX rasteriza un triángulo gigante que barre la
> pantalla. El síntoma en consola era que "los polígonos se reescaneaban" al moverse.

El resultado se loguea como `SHIP: frame=N tris=... culled=...` para poder medir el coste
real de la geometría visible.

`SHIP_MAX_TRIS_PER_FRAME` (en `ship_cell.cpp`) es una perilla de diagnóstico: poniéndola a
un valor fijo se puede medir cuánto cuestan los triángulos antes de tocar la resolución.

---

## 4. Renderer RSX/GCM

### 4.1 Command buffer

```c
#define CMD_SIZE     0x800000u   /* 8 MB de comandos */
#define CMD_RESERVE  0x200000u   /* 2 MB de margen antes del wrap */
#define HOST_SIZE    (32u*1024u*1024u)
```

`setupCommands()` recalcula el límite del contexto:

```c
g_cmdBytes = CMD_SIZE - (g_cmdBegin & 0xFFFFFu) - 64u;
g_ctx->end = g_ctx->begin + g_cmdBytes / 4;
```

El command buffer por defecto de PSL1GHT es de 32 KB. Con un pipeline real se llena en
questones de frames y el callback de espacio se dispara constantemente.

### 4.2 makeRoom(): el wrap del command buffer

Antes de cada frame, si queda poco espacio:

```c
used = (g_ctx->current - g_ctx->begin) * 4;
if (used + CMD_RESERVE > g_cmdBytes) {
    rsxSetJumpCommand(g_ctx, g_cmdBegin);   // el RSX salta al inicio
    __sync();
    ctrl->put = g_cmdBegin;                 // solo DESPUÉS del JUMP
    g_ctx->current = g_ctx->begin;
}
```

Luego espera a que el `get` del RSX salga de la zona pendiente.

> **Regla crítica:** nunca resetear `ctrl->put` a mano sin un `rsxSetJumpCommand` previo.
> Deja el `get` en una dirección inválida y la consola se congela.

En una sesión de 5m27s se observan **15 `CB WRAP` limpios** (~uno cada 1443 frames / ~24 s).

### 4.3 Flip

```c
if (!flipDone()) { /* log flip skip */ }
else {
    rsxSetWriteBackendLabel(g_ctx, GCM_LABEL_INDEX, s_labelVal);
    gcmResetFlipStatus();
    gcmSetFlip(g_ctx, g_curBuf);
    rsxFlushBuffer(g_ctx);
    s_labelVal++;
}
g_curBuf ^= 1;
```

`flipDone()` hace **poll** de `gcmGetFlipStatus()` con timeout (no bloquea el frame).

> **Prohibido:** `rsxFinish()` por frame. Congela el pipeline y provoca stalls severos.

### 4.4 Buffers de vértices

Las posiciones se proyectan en un staging del PPU y se `memcpy` a uno de **dos buffers en
memoria RSX**, alternando cada frame:

```
g_meshPos[0]  ← frame par
g_meshPos[1]  ← frame impar
```

Así nunca se pisa el buffer que el RSX está leyendo, y no hay `rsxMemalign`/`free` por
frame. Los **colores son estáticos**: se suben una sola vez.

### 4.5 Shaders

El vertex program y el fragment program se cargan **una vez en `init`**. Recargarlos por
frame es un coste grande e innecesario.

### 4.6 Viewport / scissor

Se reaplican **todos los frames**, porque algunas configuraciones los pierden tras el flip:

```c
f32 scale[4]  = { w*0.5f, -h*0.5f, 0.5f, 0.0f };
f32 offset[4] = { w*0.5f,  h*0.5f, 0.5f, 0.0f };
rsxSetViewport(g_ctx, 0, 0, w, h, 0.0f, 1.0f, scale, offset);
rsxSetScissor(g_ctx, 0, 0, w, h);
```

### 4.7 Depth buffer

```c
sf.depthFormat = GCM_SURFACE_ZETA_Z24S8;
g_depthPitch   = g_w * 4;
rsxSetClearDepthStencil(g_ctx, 0xFFFFFF00);   // depth=0xFFFFFF, stencil=0
```

Con **Z16** y `near/far = 1/15000` la precisión a la distancia de la celda era de decenas de
unidades del mundo: las caras casi coplanarias hacían z-fighting visible al mover la cámara.
Con **Z24S8** y `near/far = 2/8000` la precisión baja a sub-décimas de unidad.

---

## 5. Entrada

### 5.1 El problema del `len == 0`

`ioPadGetData()` devuelve `len == 0` en frames intermitentes y rellena los analógicos a `0`.
Dos bugs clásicos salen de ahí:

1. Exigir `len > 0` para aceptar la lectura → el movimiento se corta.
2. Interpretar `normAxis(0)` como "stick empujado al máximo" → la cámara gira sola.

### 5.2 La solución

```cpp
bool padValid       = (dataRc == 0) && padConnected;      // botones
bool padSampleValid = padValid && (paddata.len > 0);      // analógicos

if (padSampleValid) {
    /* leer ejes y botones, guardar en inFwd/inStrafe/inYaw/inPitch */
} else {
    /* RETENER el último estado válido; no pisar con ceros */
}
```

Y la integración es **siempre** por frame, nunca un impulso:

```cpp
cam.pos[0] += (fwdX * inFwd + rightX * inStrafe) * speed * dt;
cam.pos[1] += (fwdY * inFwd + rightY * inStrafe) * speed * dt;
cam.yaw   += inYaw   * CAM_ROT_MAX * dt;
cam.pitch += inPitch * CAM_ROT_MAX * dt;
```

con `dt = min((now - last) / 1e6, 0.10f)` para que un stall no teleporte la cámara.

### 5.3 Deadzone

```cpp
float x = (float)v - 128.0f;
if (fabsf(x) < 20.0f) return 0.0f;                 // deadzone 20/128
float mag = (fabsf(x) - 20.0f) / (127.0f - 20.0f); // rango útil reescalado
```

---

## 6. Velocidad: valores reales del juego

No son arbitrarios. Se calzan con la lógica de MWPSP y sus `GMST`:

```
walkSpeedFor(speed) = fminwalkspeed + 0.01 * speed * (fmaxwalkspeed - fminwalkspeed)
runSpeedFor(...)    = walk * (0.01 * athletics * fathleticsrunbonus + fbaserunmultiplier)
```

Con los `GMST` por defecto (`fminwalkspeed=100`, `fmaxwalkspeed=200`,
`fbaserunmultiplier=1.75`, `fathleticsrunbonus=1.0`) y un personaje `Speed=50`,
`Athletics=50`:

```
walk = 150 u/s
run  = 337.5 u/s
```

---

## 7. Telemetría

| Archivo | Contenido |
|---------|-----------|
| `/dev_hdd0/openmorrowindps3.log` | Log con timestamps, nivel y nombre exacto del PKG |
| `/dev_hdd0/openmorrowindps3_diag.log` | Marcadores crudos (wraps, flips, frames) |

Se borran antes de cada prueba. Cada build escribe el nombre exacto del PKG al inicio para
poder confirmar que el log corresponde a la build que se prueba.

Se registra además:

- `FPS avg/min/dt/avgDt` cada 500 ms
- `HEARTBEAT` con posición, yaw, pitch, FOV, velocidad e inputs
- `SHIP: frame=N tris=... culled=...`
- `CB WRAP` con `used/get/put`
- Reporte de memoria (arena usada/libre)

---

## 8. Cosas que se intentaron y descartaron

| Enfoque | Por qué se descartó |
|------------|---------------------|
| `rsxFinish()` por frame | Congela el pipeline; freezes garantizados |
| `gcmSetWaitFlip` | Bloqueante; Provoca stalls |
| Command buffer de 32 KB / 64 KB | Se llena demasiado rápido; wraps constantes |
| Host de 1 MB | Insuficiente para la malla + comandos |
| Reset manual de `ctrl->put` sin JUMP | `get` inválido → freeze |
| `libtiny3d` / framebuffer de CPU | Rendimiento insuficiente para 82k triángulos |
| Rellenar triángulos en el PPU | Es justo lo que queríamos evitar: GPU only |