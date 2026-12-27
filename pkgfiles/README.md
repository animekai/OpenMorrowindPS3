# pkgfiles/

Esta carpeta contiene los **assets del PKG** que se empaquetan junto al ejecutable.
No se versionan en el repositorio.

Coloca aquí:

```
pkgfiles/
├── ICON0.PNG          icono del XMB (480x272, RGB)
├── PIC1.PNG           imagen de fondo de la ficha (1920x1080, RGB)
├── SND0.AT3           sonido de la ficha
└── USRDIR/
    └── ship.cel       celda MWC1 de Morrowind (imperial_prison_ship)
```

## ship.cel

`ship.cel` es la celda `imperial_prison_ship` de *The Elder Scrolls III: Morrowind* en
formato **MWC1 v10** comprimida con **MWZ1** (zlib). Se obtiene de los datos del juego a
través de un paquete de datos compatible con MWPSP.

**Debes poseer el juego original.**

El ejecutable lo busca en este orden dentro de la consola:

```
/dev_hdd0/game/MORR0004_/USRDIR/ship.cel
/dev_hdd0/game/MORR0004_/ship.cel
ship.cel
```

Si no lo encuentra, el programa arranca igual y dibuja el triángulo rojo de fallback
(útil para verificar que el RSX y el bucle principal viven sin necesidad de la celda).

## ICON0 / PIC1 / SND0

Son opcionales. Si faltan, `make pkg` sigue generando el PKG; solo cambia la presentación
en el XMB.