# Estudio: co-op en la historia y en H.E.A.V.E.N.

Estado: **investigación** (2026-12-19), nada implementado. Rengoku II no tiene co-op: la historia y
H.E.A.V.E.N. son de un jugador, y solo Purgatorium (versus, ad hoc) pone varios robots en un mapa.
Este documento junta lo que ya se sabe del juego para traer un segundo jugador, y lo que falta.

## Lo que ya se sabe

### El robot del jugador es un "GRAM"

- El juego describe cada clase de personaje con un bloque `tag, tamaño, 9, n, funciones...`:

  | Dirección | Tag | Tamaño | Qué es |
  |---|---|---|---|
  | `0x08930DF0` | `GRAM` | `0xBC0` | el robot que mueve un jugador (crear `0x088C0AE8`, actualizar `0x088C1B8C`, dibujar `0x088C1C74`...) |
  | `0x0892E988` | `ADAM` | `0xC30` | el mismo personaje + `0x70` bytes en `+0xBC0` (un "cerebro": `0x088D1A68` lo crea, `0x088CFC74` lo corre). Robots manejados por la máquina |
  | `0x0892E9F4`... | `ARMS`, `BRKN`, `DESN`, `DEVS`, `MOVE`, `DOOR` | `0x130`–`0x150` | objetos del mapa (armas, piezas, puertas...) |

- Los dos personajes se arman con la misma función, `0x088A8B90` ("make_character" en el log del
  juego), que recibe una vtable: GRAM `0x08930CC0`, ADAM `0x0892E858`. Está guardada en `+0xAC0`.
- El jugador vive **dentro** del estado del juego: `[0x0892F2B8] + 0x2C0` = `0x08AB4300`
  (`+0xAC0` = `0x08930CC0`, o sea GRAM). No sale de un heap: un segundo robot necesita sus `0xBC0`
  bytes en otro lado.
- `+0xAB8` = quién lo maneja (lo copia `make_character` de su descriptor):
  - **1 = jugador local**: `0x088C1B8C` lee los controles (`0x088C0D10`), dispara, cambia de arma...
  - **2 = jugador remoto** (Purgatorium): solo física y animación (`0x088A9CCC`, `0x088C10C0`); la
    posición llega por la red.

  El juego **ya sabe** tener robots GRAM que no son el jugador local. Es la puerta más prometedora.

### Los controles pasan por un puntero

- `0x088C0D10` no lee el control de la PSP: lee la estructura a la que apunta `+0x584`. Para el
  jugador es `0x08AAF848`, el control global del juego (lo leen también los menús):
  - `+0x00` botones en el formato del juego: el nibble bajo es la cruceta (1 arriba, 2 abajo,
    4 izquierda, 8 derecha; el stick también los enciende al pasar de 0.6), `0x2000` mantiene la
    dirección (strafe; sin él el robot gira), `0x1000`, `0x40`/`0x80` (L/R)...
  - `+0x04` botones recién pulsados; `+0x2A`/`+0x2B` el stick (con signo, −127..127).
  - `0x088C0B24` actualiza los historiales de pulsaciones (`+0x10`, `+0x20`, `+0x30`).
- **Consecuencia**: un segundo GRAM con `+0x584` apuntando a **otra** estructura igual, que el
  host llena con el control del jugador 2, se movería con su propio control y sin tocar el código
  del juego. Es el equivalente de lo que hace Ocean Crab con su segundo `CSpongeBobEnt`.

### El juego es determinista

Las grabaciones (`PSPRECOMP_INPUT_RECORD/REPLAY`) llegan al jefe del piso 1 igual cada vez. Eso
permite el co-op **en línea por lockstep**, como Ocean Crab: las dos PCs corren el mismo juego e
intercambian solo los controles. Purgatorium ya va por el ad hoc emulado (`spongebob_adhoc.*`).

### Cámara

Una sola cámara sigue al jugador (ojo `0x08A97DF0`, objetivo `0x08A97E00`, ~340 unidades detrás de
su orientación). No hay nada para dos vistas.

## Lo que falta averiguar (en orden)

1. **Dónde vive un segundo robot.** Buscar cómo crea Purgatorium a los rivales (¿un arreglo de
   GRAM en el estado del juego? ¿cuántos caben?). Grabar una partida de Purgatorium con dos copias
   locales (`PSPRECOMP_ADHOC=local`) y buscar la vtable `0x08930CC0` en un volcado
   (`PSPRECOMP_RAM_DUMP`) da la respuesta directa. Si el arreglo existe en la historia, el robot 2
   puede vivir ahí; si no, en memoria que el host reserve.
2. **Cómo se actualizan los personajes.** El gestor de personajes está en `0x08A97F80`
   (`+0x00` banderas: bit 0 = pausa, lo mira `0x088B4298`). Falta ver si recorre una lista
   (bastaría con meter al robot 2) o llama al jugador a mano (habría que llamar a la vtable desde
   un hook, como los `kHooks` de Ocean Crab).
3. **A quién atacan los enemigos.** Los `ADAM` y demás enemigos buscan un objetivo; si leen
   siempre `0x08AB4300`, ignorarán al jugador 2 (Ocean Crab tuvo lo mismo con los trampolines).
4. **Balas, daño y muerte del jugador 2.** Qué pasa cuando su salud (`+0x4F8`) llega a 0: en la
   historia, la muerte del jugador lleva al menú de continuar. El robot 2 tendría que reaparecer
   junto al 1 en vez de acabar la partida.
5. **Puertas y cambios de piso.** Lo dispara el jugador 1 (bloque de lugar en `estado+0x40`); el 2
   se recrea en cada carga, junto al 1 (en Ocean Crab, crearlo a mitad de nivel rompía el
   checkpoint).
6. **Equipo del jugador 2.** Su robot se arma desde un descriptor (piezas, armas: `make_character`
   copia de él `+0x10`, `+0x12`, `+0x14`, `+0x18` y el bloque al que apunta `+0x20`). Lo simple: copiar el del jugador 1.
   Lo bonito: su propio equipo, guardado por el host.
7. **H.E.A.V.E.N.** Además de lo anterior: sus pisos se cuentan de 33 en 33 (torres 2–4) y tiene
   sus propias reglas de equipo. Hay que ver si los pisos se generan con números al azar, y en ese
   caso que las dos PCs partan de la misma semilla (en lockstep sale solo).

## Camino propuesto

1. **Prueba de concepto local**: con la investigación 1–2 resuelta, crear un GRAM con
   `+0xAB8 = 1` y `+0x584` hacia una estructura de control propia, llenarla con el guion
   `PSPRECOMP_INPUT_SCRIPT2`, y comprobar en headless que camina y dispara.
2. **Cámara compartida**: seguir al punto medio de los dos (o al jugador 1 y traer al 2 si se
   aleja, como F8/F9 en Ocean Crab). La pantalla dividida del backend Vulkan de Ocean Crab
   (`ge_gpu_backend_set_split_view`) sirve después, pero exige actualizar la cámara dos veces.
3. **Enemigos, daño, reaparición** (3–4).
4. **En línea**: lockstep sobre el código de Ocean Crab (`spongebob_coop.cpp`, salas).
5. **H.E.A.V.E.N.**, cuando la historia funcione.

## Pista aparte: un editor de valores de depuración

`0x0887DDC4` y `0x0887D57C` editan variables enteras y de coma flotante con izquierda/derecha
(`0x08AAF84C & 0x1004` / `0x2008`), multiplicando el paso por 10, 100 o 1000 con L, R o L+R. Son
restos de un menú de depuración del juego. Vale la pena buscar quién los registra: podría dar
nombres a variables del juego (velocidades, daño, cámara).

## Herramientas para seguir

- `PSPRECOMP_RAM_DUMP=<cuadros>[:<carpeta>]`, `PSPRECOMP_POKE16=<cuadro>:<dirección>=<valor>`,
  `PSPRECOMP_PLAYER_LOG` (`host/rengoku_game.cpp`).
- Ghidra sobre la imagen reubicada (`out/kitty/dump_image`) y el desensamblado de `.text`.
