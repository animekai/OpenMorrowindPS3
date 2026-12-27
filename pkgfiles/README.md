# pkgfiles/

Assets que se empaquetan **dentro** del PKG. No se versionan (ver `.gitignore` en la raíz).

Coloca aquí:

```
pkgfiles/
├── ICON0.PNG          icono del XMB (480x272, RGB)
├── PIC1.PNG           imagen de fondo de la ficha (1920x1080, RGB)
├── SND0.AT3           sonido de la ficha
└── USRDIR/
    └── ship.cel       celda inicial de Morrowind (imperial_prison_ship)
```

## ship.cel

Es **una única celda**: `imperial_prison_ship`, la nave de creación de personaje. En el
paquete de datos convertido de MWPSP vive en:

```
<datos>/cells/02/imperial_prison_ship.cel
```

El `02` no es arbitrario: las celdas se sharden por `CRC32(stem) & 63`, y
`CRC32("imperial_prison_ship") & 63 == 2`.

Formato **MWC1 v10** comprimida con **MWZ1** (zlib con cabecera propia).

**Debes poseer el juego original.** Cómo convertir los datos y copiarlos a la consola está
explicado en la sección [Datos del juego](../README.md#datos-del-juego) del README.

El ejecutable la busca en este orden dentro de la consola:

```
/dev_hdd0/game/MORR0004_/USRDIR/ship.cel
/dev_hdd0/game/MORR0004_/ship.cel
ship.cel
```

Si no la encuentra, el programa arranca igual y dibuja el triángulo rojo de fallback: útil
para verificar que el RSX y el bucle principal viven sin necesidad de la celda.

## ICON0 / PIC1 / SND0

Opcionales. Si faltan, `make pkg` sigue generando el PKG; solo cambia la presentación en el
XMB. El `Makefile` copia cada uno solo si existe.

## Los demás datos del juego

`cells/`, `tex/`, `snd/`, `music/`, `fp/`, `ui/`, `art/`, los `game_*.json`,
`manifest.json`, `distant.bin` y `map*.ptx` **no van en el PKG** (son ~584 MB). Se copian a
la consola en `/dev_hdd0/openmorrowindps3/` por FTP. Detalle completo en el README.