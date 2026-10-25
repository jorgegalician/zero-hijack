# Zero Hijack

App de barra de menú para macOS que procesa **todo el audio del sistema** con plugins AU y VST3 antes de
sacarlo por una interfaz (RME Babyface Pro FS), añadiendo ~1,5 ms a 64 muestras.

## Cómo funciona

```
apps ──► [Zero Hijack] driver virtual ──► anillo en memoria compartida ──► app ──► plugins ──► interfaz 1/2
                                                     └─ copia sin procesar ──────────────────────► interfaz 5/6
```

- `Source/driver/` — plugin AudioServerPlugIn (dentro de `coreaudiod`). Su reloj sigue al de la interfaz, así que no
  hay remuestreo ni buffers intermedios. Se instala con `Tools/install-driver.sh`.
- `Source/link/` — conexión app↔driver por servicio Mach y memoria compartida.
- `Source/engine/` — un único IOProc en la interfaz: lee el anillo, ejecuta la cadena (fundido de 5 ms al hacer bypass)
  y escribe los destinos configurados.
- `Source/hosting/` — escaneo (en procesos hijo) y carga de AU/VST3 con JUCE.
- `Source/control/` — servidor HTTP en 127.0.0.1 para el Stream Deck (acción *Website*, en segundo plano).
- `Source/ui/` — ventana, grafo y menú de barra.

## Cadenas guardadas

Una cadena guardada es una captura completa: los plugins, su orden, el estado interno de cada uno (el mismo que muestra
su editor), sus alias y si estaban activos. Se guarda en
`~/Library/ZeroHijack/chains/<nombre>-<hash>.json`. Al cargarla, los plugins se instancian en segundo plano con su
estado y el cambio es atómico (el audio sigue por la cadena anterior hasta entonces). Las cadenas ya cargadas y sin
tocar quedan en memoria, así que volver a ellas es instantáneo. Desde el Stream Deck: `/chain/<nombre>`,
`/chain/next`, `/chain/prev`; `/chain/save/<nombre>` guarda la cadena actual.

## Latencia y buffer

El driver entrega el audio en bloques (los que piden las apps) con poca antelación, y la interfaz lee un buffer entero
de golpe. El margen con el que llegan los datos es `bloque_del_driver + safety − 2·buffer − 30` (en muestras), así que
el *safety offset* del driver tiene que crecer con el buffer de la interfaz. La app lo calcula sola al arrancar
(`Engine::safetyFor`) y lo corrige cada segundo según el margen medido: lo sube de inmediato si algo llega tarde y lo
baja de una vez tras unos segundos de holgura. Cada cambio hace que el HAL pare el audio unos 25 ms, por eso son raros.

Latencia añadida ≈ `safety − 24` muestras: con la interfaz a 64 y apps pidiendo bloques de 64 son ~1,9 ms; con bloques
grandes (navegador solo) baja a ~0,5 ms. Buffers de interfaz de 128 o más con apps de bloque pequeño cuestan varios ms.
`GET /buffer/<n>` cambia el buffer de la interfaz; `/status` muestra `driverSafety`, `driverCycleFrames` y
`minMarginFrames`.

## Ciclo de vida

- La app vive en la barra de menú (sin icono en el Dock). El botón rojo y Cmd+Q solo **ocultan la ventana**; el audio
  sigue procesándose.
- Se sale únicamente desde el menú del icono («Salir de Zero Hijack»), que además devuelve la salida de sonido del
  sistema a la interfaz. Un apagado, reinicio o cierre de sesión del sistema también cierra la app.
- Volver a abrir la app (Finder, Spotlight, `open`) con la ventana oculta la trae de vuelta.
- Con «Arrancar con el sistema» activo, justo tras el inicio de sesión arranca sin ventana.
- Si la app muere, la salida por defecto se restaura sola salvo con `kill -9`; al volver a abrir, los plugins quedan
  desactivados y se bloquea el último que se activó.

## Requisitos

macOS 15 o posterior, Xcode (con las herramientas de línea de comandos) y CMake (`brew install cmake`). JUCE 8.0.15 se
descarga solo la primera vez que se configura (o se usa la copia de `ThirdParty/JUCE` si existe). JUCE no forma parte de
este repositorio y se usa bajo su propia licencia (gratuita para uso personal, o AGPLv3).

## Compilar e instalar

```
cmake -S . -B build -G Xcode
cmake --build build --config Release
Tools/install-driver.sh      # una vez; pide contraseña y reinicia coreaudiod (el audio se corta un par de segundos)
Tools/install-app.sh         # copia la app a /Applications y la abre
Tools/measure.sh             # latencia añadida frente a tocar directo en la interfaz
```

El driver se firma localmente (ad hoc), no está notarizado. Si algo va mal, `Tools/uninstall-driver.sh` lo quita.

Las apps deben sacar el audio por «Zero Hijack» (la app lo pone como salida por defecto y de sistema). Las que
elijan otra salida se muestran como «fuera de la cadena».

Stream Deck: acción *Website* con la URL de la pestaña «Stream Deck» y «Access in background». Rutas:
`/plugin/<id>/toggle|on|off`, `/plugin/<id>/alias/<nombre>`, `/chain/<nombre>|next|prev`, `/chain/save/<nombre>`,
`/monitor/<modo>`, `/all/on|off`, `/status` (todas con `?token=`).

`Tools/legacy-tap` y la opción `ZH_BUILD_LEGACY_TAP` conservan el prototipo con tap (≈78 ms), solo como referencia.
