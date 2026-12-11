# Monster Rancher 2 para Nintendo 3DS (modelo original)

Port de Monster Rancher 2 (PlayStation, NTSC-U) a la 3DS original (ARM11 a
268 MHz, 64 MB) por recompilación estática: el código MIPS del juego se traduce
a C y se enlaza con un runtime propio (BIOS de alto nivel, GPU, SPU, CD-ROM,
MDEC, memory card). El dibujo lo hace la GPU de la consola (PICA200), con un
rasterizador por software exacto como alternativa. Incluye avance rápido, un
panel en la pantalla táctil y, en el Templo, una lista de discos para crear
monstruos sin cambiar de CD.

No se distribuye ningún dato del juego: hace falta la imagen de tu propio disco.

## Cómo obtenerlo: el constructor

Como el programa se hace a partir del código de tu disco, no hay un `mr2.cia`
para descargar: lo crea en tu PC el **constructor** (`mr2builder`, Windows de
64 bits), que no necesita instalar nada más.

1. Descarga `mr2builder-win64.zip` de la página de versiones, descomprímelo y
   abre `mr2builder.exe`.
2. Elige la imagen de tu disco (`.bin` o `.cue`, versión de EE. UU., SLUS-00917).
3. Opcional: la carpeta de tu Monster Rancher 1 & 2 DX, para añadir los siete
   monstruos que el disco americano no trae.
4. Elige la carpeta de salida (puede ser la tarjeta SD) y pulsa **Construir**.

La primera vez descarga el compilador devkitARM, libctru y citro3d del servidor
de paquetes de devkitPro (unos 96 MB); después tarda alrededor de un minuto. El
resultado queda ordenado como va en la tarjeta:

```
cias/mr2.cia                           instálalo con FBI
3ds/mr2/Monster Rancher 2.cue
3ds/mr2/Monster Rancher 2.bin
3ds/mr2/lang.pat                       traducción al español (opcional)
3ds/mr2/dxmon.pat                      monstruos del DX (opcional)
```

El icono y el banner del menú HOME se dibujan con la pantalla de título de tu
disco (`builder/art.py`); el repositorio solo trae unos sencillos.

La imagen tiene que ser una copia completa del CD (2352 bytes por sector). Los
formatos `.iso`, `.chd`, `.pbp` o `.ecm` hay que convertirlos antes a `.bin/.cue`.
El compilador y los archivos intermedios se guardan en `%LOCALAPPDATA%\mr23ds`
(unos 200 MB); se puede borrar cuando ya no haga falta.

También funciona sin ventana:

```
mr2builder.exe --cli <disco.bin|.cue> <carpeta de salida> [--dx <carpeta del DX>] [--no-spanish] [--no-disc]
```

La partida se guarda en `sdmc:/3ds/mr2/carda.sav` (memory card de PlayStation,
128 KB). El registro queda en `sdmc:/3ds/mr2/log.txt`.

## Controles

| 3DS | PlayStation |
| --- | --- |
| Cruceta / Circle Pad | Cruceta |
| B, A, X, Y | ✕, ○, △, □ |
| L, R | L1, R1 |
| START, SELECT | START, SELECT |

| Combinación | Función |
| --- | --- |
| SELECT + R | Avance rápido (activar / desactivar) |
| SELECT + L | Velocidad del avance rápido |
| SELECT + START | Contador de fps |
| SELECT + X | Dibujo: GPU de la 3DS (por defecto) / software |
| SELECT + Y | Solo en software, detalle de texturas 3D: rápido / completo |

Si existe `sdmc:/3ds/mr2/sw.txt` el juego arranca dibujando por software.

## Pantalla táctil

La pantalla inferior muestra un panel que cambia según lo que pide el juego:

- **Durante el juego**: avance rápido y su velocidad, contador de fps y
  pantalla ancha. La caja de abajo explica lo que se toca.
  - *Avance*: en avance rápido el juego corre adelantado, con su música.
  - *Fps*: muestra las imágenes por segundo arriba a la derecha del panel.
  - *Pant.*: en ancha el 3D se proyecta para 400 columnas y la imagen se
    estira a ese ancho, suavizada, al mostrarla. Se recuerda en `wide.txt` de
    la carpeta de datos.
- **El monstruo** (icono de la cabeza): dos pestañas leídas de la memoria del
  juego. "Estado" muestra el estrés, la fatiga y cuántas semanas de vida de más
  pierde por semana (fatiga + 2 × estrés; por encima de 70 hay desgaste).
  "Técnicas" lista las que conoce con las veces que las usó.
- **En el Templo**, cuando el juego pide insertar un CD: la lista de discos.
  Se puede recorrer arrastrando (o con la barra de la derecha), buscar por
  artista o álbum con el teclado en pantalla, o pedir uno al azar. Al tocar un
  disco y luego "Usar este disco" el juego lo lee como si se hubiera cambiado
  el CD, y el panel responde también al aviso de volver a poner el disco de
  Monster Rancher 2. "Cancelar" equivale a △. Si en lugar de elegir se pulsa
  ✕, el juego lee su propio disco, como en una PlayStation.

El panel sale en español cuando está puesta la traducción (`lang.pat`) y en
inglés cuando no.

### Discos

El juego identifica un CD por seis bytes de su tabla de contenidos: minuto y
segundo de la duración total, del comienzo de la segunda pista y del comienzo
de la última. Con eso decide la especie, la subespecie y las estadísticas, así
que un disco de la lista da el mismo monstruo que daría el CD real.

La lista incluida (`assets/discs.txt`) se genera con `tools/mkdiscs.py` a
partir de MusicBrainz, cuyos datos de discos son de dominio público (CC0): los
álbumes oficiales de los artistas de `tools/disc_artists.txt`.

Al principio de la lista están los **monstruos especiales** de Monster Rancher 2 DX
(`assets/dxmon.txt`, generado con `tools/mkdxmon.py` a partir de la tabla del DX
propio): el Templo los crea como si fueran uno de sus discos especiales, así que
la raza principal tiene que estar desbloqueada. Los jefes de expedición y los dos
de la Legend Cup aparecen como "Sin vencer" hasta que los derrotas, y además hay que haber vencido a uno de los dos campeones de la Legend Cup; lo
ya vencido se guarda en `dxseen.bin`, junto a la partida.

Siete de ellos no tienen archivos en el disco americano: los seis especiales
japoneses que la versión de EE. UU. reemplazó por los suyos (en Wracky, Golem,
Hare, Baku, Kato y Bajarl) y Proto Messiah (Henger/Gali). Sus modelos y texturas
salen del DX propio y van en un archivo aparte, `dxmon.pat`:

```
python tools/mkdxpat.py <carpeta del DX> "disc/Monster Rancher 2.bin" build/dxmon.pat
```

(el constructor lo hace solo si le indicas la carpeta del DX) y se copia a `sdmc:/3ds/mr2/dxmon.pat` (en PC, a la carpeta de datos). Sin él
esos siete aparecen como "Falta dxmon.pat" y el resto funciona igual. El juego
americano conserva su numeración (su especial sigue siendo el 38 de la raza) y
los japoneses toman el número siguiente al último.

Para añadir discos propios, crea `sdmc:/3ds/mr2/discs.txt` con una línea por
disco: el nombre, un tabulador y los seis bytes en hexadecimal (BCD, como los
da la unidad). Por ejemplo, un CD de 45:30 cuya segunda pista empieza en 03:20
y la última en 41:10:

```
Mi disco favorito	453003204110
```

Esas líneas aparecen al principio de la lista.

## Traducción al español

El juego puede mostrarse en español latinoamericano sin modificar el disco: el
texto traducido va en un archivo aparte, `lang.pat`, que el programa aplica al
leer el disco. Se genera a partir de la imagen propia del juego:

```
python tools/mr2patch.py build "disc/Monster Rancher 2.bin" lang/es build/lang.pat
```

y se copia a `sdmc:/3ds/mr2/lang.pat` (en PC, a la carpeta de datos). Para
volver al inglés sin borrarlo basta crear un archivo vacío `lang_off.txt` en la
misma carpeta. Sin `lang.pat` el juego se comporta exactamente como antes.

Qué está traducido:

- Los diálogos del rancho, los menús, los nombres y descripciones de objetos.
- Las escenas del pueblo, los eventos, las expediciones y los torneos.
- Las explicaciones de los minijuegos y los avisos de la tarjeta de memoria.
- Las etiquetas de las páginas de datos del monstruo y de los ejercicios.

Qué sigue en inglés: los nombres de monstruos, técnicas y copas; las
abreviaturas de estadísticas (Lif., Pow., Def., Ski., Spd., Int.); los textos
que son imágenes (títulos de pantalla, "Now Loading", Ready/Fight/K.O., los
subtítulos de la introducción); y las descripciones de cada especie.

El texto de trabajo está en `lang/es/` (una línea por frase, numerada como en
`lang/en/`), y `tools/mr2patch.py` explica el formato. La fuente del juego
solo tiene sitio para `á é í ó ú ñ ü ¿ ¡ Ñ`: las mayúsculas acentuadas se
escriben sin tilde.

## Rendimiento

Medido en una 3DS original, con el dibujo por GPU:

| Escena | Imágenes por segundo |
| --- | --- |
| Menús y rancho | 30 estables |
| Combate | 30 estables |

El juego corre en un núcleo; el dibujo (preparar las primitivas para la GPU) y
la mezcla de audio, en el otro. Con el rasterizador por software el combate
queda en 25–30.

La lógica del juego corre siempre a velocidad completa: cuando no alcanza el
tiempo se dejan de dibujar cuadros enteros, nunca se ralentiza el juego ni el
sonido.

Lo que hace la versión de 3DS para llegar ahí:

- Dibujo con la PICA200: la VRAM de la PlayStation es una textura de destino,
  las texturas del juego se convierten por bloques a tres atlas y casi todo se
  dibuja con un único estado de GPU (unas 20 tandas por imagen en combate).
- Rutas rápidas de 32 bits en el GTE (transformación, iluminación, producto de
  matrices) cuando los valores no pueden desbordar; resultado y banderas
  idénticos a la referencia.
- Registros del juego en variables locales: en las funciones del código
  recompilado que tienen bucles o son largas y llaman poco a otras, los
  registros de la CPU se cargan al entrar y se guardan antes de cada llamada,
  en lugar de leerse y escribirse en memoria en cada instrucción.
- Las escrituras a los registros de sonido van por una cola: el juego no espera
  al mezclador.
- Texturas 3D a media resolución horizontal (un texel por cada dos píxeles).
  SELECT + Y vuelve al modo completo, idéntico al de PC.
- Audio mezclado a 22 050 Hz con interpolación lineal.
- Registros y operaciones frecuentes del GTE en línea en el código recompilado.
- Tablas de color y paletas sombreadas en caché entre triángulos y cuadros.
- Eliminación de sobredibujado: las primitivas de cada lista se guardan, se
  recorren de adelante hacia atrás marcando lo que tapan las opacas, y luego
  se dibujan en el orden del juego solo los tramos que quedan a la vista. La
  imagen es idéntica a la que sale dibujando en orden.

## Compilación

El constructor es `builder/mr2builder.py` (la ventana) y `builder/core.py` (los
pasos); con Python 3 y `pip install zstandard` funciona sin empaquetar.
`python builder/package.py` crea `dist/mr2builder/` con PyInstaller; necesita
`makerom.exe` de [Project_CTR](https://github.com/3DSGuy/Project_CTR) en
`tools/bin/`.

Para trabajar en el runtime se usa make. Requiere devkitARM y libctru, Python 3
y la imagen del disco en `disc/`.

```
tools/gen.sh            # recompila el código del juego a C (build/gen)
make                    # build/3ds/mr2.3dsx
tools/cia.sh            # build/cia/mr2.cia, instalable con FBI
make OBJ=build/3dsrel EXTRA=-DRT_RELEASE   # versión para jugar: sin las mediciones periódicas del log
tools/mr2.sh 3000       # versión de pruebas para PC (MSYS2 mingw64 + SDL2)
```

## Estructura

- `builder/`: el constructor. Descarga el compilador, llama a las herramientas
  de `tools/` y compila `runtime/` junto con el código recompilado.
- `tools/recomp.py`: recompilador MIPS → C. `tools/mr2_overlays.py` y
  `tools/mr2_modules.txt` describen los módulos que el juego carga desde
  `MF2_DATA.IMG`; `tools/mr2_seeds.txt` y `tools/mr2_extra_seeds.txt`, los
  puntos de entrada.
- `runtime/src`: núcleo, BIOS, GPU (`gpu_core.inc` es la referencia exacta,
  `gpu_fast.inc` las rutas rápidas), SPU, GTE, CD-ROM, MDEC, intérprete de
  respaldo.
- `runtime/src/ui.c`: el panel táctil y la lista de discos; `cdrom.c` simula
  el disco ajeno. El panel escribe con la letra del propio juego, que copia de
  la VRAM cuando el juego la carga; hasta entonces usa `ui_font.inc`
  (`tools/mkfont.py`, DejaVu Sans).
- `runtime/host`: `host_3ds.c` y `host_pc.c`.

## Pruebas

- `tools/load.sh` y `tools/battle.sh` cargan una partida en la versión de PC y
  siguen un guion (`RT_SCRIPT`) hasta la ciudad o hasta un combate de torneo.
- `tools/pcbench.sh` repite cuadros capturados (`test/gpucap_*.bin`) con las
  rutas de 3DS y los compara con una referencia; `tools/gbench.sh` mide esos
  mismos cuadros en Azahar.
- `RT_NO_DEFER=1` en la versión de PC dibuja en orden, sin eliminación de
  sobredibujado, para comparar cuadros.
- `tools/cmp_pcm.py` compara el audio de media frecuencia con el exacto.
- `tools/azahar.sh [segundos]` compila, instala en Azahar y muestra el registro.
- En la versión de PC, `RT_TOUCH=cuadro:x:y:cuadros,...` simula toques en el
  panel, `RT_DUMP_UI=1` guarda sus imágenes en `run/ui` y `RT_GUEST=<12 hex>`
  pone ese disco en el Templo sin pasar por el panel.

## Licencia

El código de este proyecto está bajo la [licencia MIT](LICENSE). No cubre
Monster Rancher 2, que pertenece a sus dueños (Tecmo, hoy Koei Tecmo): nada del
juego está en este repositorio ni en las versiones publicadas, y este proyecto
no tiene relación con ellos. Créditos de terceros en el [README en inglés](README.md).
