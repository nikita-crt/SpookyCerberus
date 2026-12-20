# Estudio: visor de modelos de Spooky Cerberus

Qué hace falta para tener en el launcher un visor de modelos y niveles como el de Ocean Crab y Cyborg Kitty.
Estado (2026-12-19, tarde): **pasos 1, 2 y 5 hechos en parte.** El launcher lee el `.fib` (`launcher/fib.cpp`, descompresor
copiado de la rutina del juego en `0x088F7E9C`), encuentra los nombres de 854 modelos y los muestra con sus texturas
(`launcher/fnmdl.cpp`). Los formatos están en `docs/formats/legohp.md`; este documento queda como el estudio original.

## El motor: TT Fusion

LEGO Harry Potter: Years 1-4 para PSP lo hizo **TT Fusion**, no TT Games. Su motor nombra todo con `fn`, y el EBOOT
pide estos archivos:

| Ruta | Qué es |
|---|---|
| `models/<nombre>/<nombre>.fnmdl` | modelo (personajes, piezas: `models/char_bits_arm/char_bits_arm.fnmdl`) |
| `models/<nombre>/<nombre>.fnskl`, `.bfnskl` | esqueleto (texto / binario) |
| `models/<nombre>/<nombre><anim>.bfnanm`, `.anb` | animaciones |
| `models/textures/<x>.tga` | texturas (el sufijo dice el formato: `_A5I3`, `_A3I5`, `Alphab64`…) |
| `levels/<nombre>.lvl` | niveles (`lvl_frontend.lvl`, `lvl_minigame_bricks.lvl`, `char_<x>.lvl` para personajes) |
| `localisation/<x>_uk.loc` | textos |
| `sprites/...tga` | interfaz |

Todo está en un solo archivo, `PSP_GAME/USRDIR/legoharrypotterpsp.fib` (559 MB). Las películas (`cutscenes/*.fmv`) y la
música (`music/*.at3`) están sueltas.

## El archivo `.fib` ("FUSE1.00")

- Cabecera: `"FUSE1.00"`, `u32` número de entradas (155 083), `u32 0`, `u32` dónde empieza el índice, `u32 0x400000C6`.
- Índice al final del archivo, 12 bytes por entrada, **ordenado por el primer campo**:
  `u32 hash del nombre`, `u32 posición` (al byte), `u32 bandera | tamaño` (`0x40000000` = comprimido; los 24 bits bajos son
  el tamaño ya descomprimido).
- Solo hay **9 236 archivos distintos**: cada uno está grabado varias veces (hasta ~17 copias) para que el UMD lea cerca de
  donde está. Todas las copias de un hash tienen el mismo tamaño.
- **El hash es CRC-32 sin el xor final** (`~crc32(ruta)`, con la tabla estándar `0xEDB88320`) de la ruta **en minúsculas
  y con `/`**. Comprobado con ocho rutas del EBOOT que aparecen en el índice: `localisation/{dialogtext,gametext,itemtext,
  questtext,randomdialogtext,credits}_uk.loc`, `levels/potionbook.txt`, `levels/exported_puzzles_psp.bin`.
- Las rutas de las `.tga` tal como están en el EBOOT **no** aparecen: el juego las cambia antes de buscarlas (otra
  extensión o carpeta de plataforma). Falta ver esa traducción en el código (el que imprime `fibfile entries: %8d` y
  `File Missing %s`, en `generated_unit_0061`, cerca de `0x088FA4xx`).

## La compresión

Cada archivo comprimido empieza con `u32 0x40000000 | tamaño comprimido` y luego un LZ de bytes: `0xE0 + n` abre una
corrida de `n + 1` literales y los demás bytes son referencias hacia atrás (largo y distancia en 2 bytes). El principio de
`localisation/credits_uk.loc` ya se lee: "LEGO Harry Potter: Years 1-4 … Developed by TT Fusion". Para escribir el
descompresor hay que leer la rutina del juego (la que llama el lector del `.fib`) en vez de adivinar las reglas.

## Cómo encontrar los nombres

No hay tabla de nombres, pero el hash permite **probar nombres**:

1. Las cadenas del EBOOT (formatos con `%s` incluidos: `models/%s/%s.fnmdl`, `levels/%s.lvl`).
2. Los nombres que salen **dentro** de los archivos ya descomprimidos (un `.lvl` nombra sus modelos y texturas, los
   `.loc`/scripts nombran niveles y personajes).
3. Lo que el juego pide al correr: un registro en el HLE de cada búsqueda en el `.fib` (`PSPRECOMP_FIB_LOG`) da la lista
   real de nombres por nivel. Es lo más rápido y seguro.

Con eso se arma un catálogo `hash → nombre` (como el `catalog.cpp` de Cyborg Kitty); lo que quede sin nombre se lista
como "archivo 0x…".

## El visor

Una vez leídos los archivos, el visor es el mismo de Cyborg Kitty (`launcher/models.cpp`: lista, render por software,
controles de trackpad, exportar a Blender). Lo nuevo es el decodificador de `.fnmdl` (y de las texturas):

- Los modelos de PSP casi siempre guardan los vértices **listos para el GE** (el formato `vtype` del GE: UV, color,
  normal, posición en 8/16 bits o float) con el `vtype` al lado. Si TT Fusion hizo eso, el decodificador sale de lo que
  el runtime ya sabe dibujar, y el trazador del GE (`PSPRECOMP_GE_TRACE_TEXTURE`) muestra un modelo en vivo para comparar.
- Las texturas serán formatos del GE (CLUT4/CLUT8, 4444, 5551, 8888, quizá swizzled), que el launcher de Cyborg Kitty ya
  decodifica para los GIM.
- Los personajes LEGO son piezas (`char_bits_arm`, `_body`, `_leg`) que el juego arma con el esqueleto: el visor puede
  mostrar las piezas sueltas primero y armar personajes después.

## Pasos propuestos

1. Leer el `.fib` en el launcher: índice, búsqueda por hash, una copia por archivo.
2. Descompresor, a partir de la rutina del juego (Ghidra o el código traducido).
3. `PSPRECOMP_FIB_LOG` en el HLE y una partida por los menús y el primer nivel → primeros nombres.
4. Pestaña **Files** en el museo (como la de Cyborg Kitty) para ver y extraer lo encontrado.
5. Decodificar `.fnmdl` + texturas → visor de modelos; luego `.lvl` → visor de niveles.

Los pasos 1-3 son la base de todo lo demás (también de Sounds, Textures y Text del museo).
