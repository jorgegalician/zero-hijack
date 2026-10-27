# Zero Hijack

Zero Hijack hace pasar **todo lo que suena en tu Mac** por una cadena de plugins AU y VST3 (corrección de sala, EQ,
limitador…) antes de que llegue a la salida por la que escuchas. Vive en la barra de menús y añade unos 1,5 ms de latencia
con un buffer de 64 muestras.

English: [README.md](README.md)

## Requisitos

- Un Mac con **Apple Silicon** (M1 o posterior) y **macOS 15** o posterior.
- Una salida de audio: altavoces del Mac, interfaz USB o Thunderbolt, auriculares, AirPods…

## Instalación

1. Descarga `ZeroHijack-<versión>.pkg` y comprueba su SHA-256 con el archivo `.sha256` que lo acompaña.
2. El instalador no está notarizado por Apple, así que macOS te pide aprobarlo una vez. Sigue
   [docs/FIRST-INSTALL.md](docs/FIRST-INSTALL.md) (Ajustes del Sistema › Privacidad y seguridad › *Abrir igualmente*).
3. La instalación termina reiniciando el servicio de audio de macOS: el sonido se corta unos segundos.
4. Abre **Zero Hijack**. La primera vez pregunta qué salida usar y solo toma el sonido del sistema cuando lo confirmas.

## Cómo funciona

```
apps ──► salida virtual «Zero Hijack» ──► memoria compartida ──► cadena de plugins ──► tu salida
                                                   └─ copia sin procesar (opcional) ──► otro par de canales
```

Zero Hijack instala un pequeño dispositivo de audio virtual. Mientras la app está abierta es la salida de sonido del Mac;
la app lee lo que tocan las apps, lo pasa por tus plugins y lo escribe en la salida elegida, con el reloj de esa salida,
así que no hay remuestreo.

- **Nunca te quedas sin sonido.** Si la app se cierra, falla o la matan, el dispositivo virtual se oculta en unos dos
  segundos y macOS devuelve el sonido a un dispositivo real. Una salida normal lo restaura al momento.
- **Respeta lo que eliges.** Si eliges otra salida en el Centro de control, Zero Hijack suena por ella y sigue siendo la
  salida del sistema (Ajustes › General).
- **Volumen por app**, cadenas guardadas, escucha aislada (mono, L, R, side, bandas), medidores de nivel y sonoridad.
- Acciones de Atajos (cargar una cadena, bypass). Atajos es el único control remoto; la app no abre ningún puerto de red.

## Día a día

- Cerrar la ventana la oculta; la app sigue funcionando desde la barra de menús. **Salir** (⌘Q o el menú) cierra de verdad
  y devuelve la salida de sonido.
- *Arrancar con el sistema* (Ajustes › General) también reabre Zero Hijack si se cierra de forma inesperada.
- Ajustes › Avanzado: reinstalar el driver, copiar el diagnóstico para soporte, desinstalar todo.

## Desinstalar

Usa **Ajustes › Avanzado › Desinstalar Zero Hijack**. Arrastrar la app a la Papelera deja el driver instalado (y oculto).
A mano: `sudo rm -rf /Library/Audio/Plug-Ins/HAL/ZeroHijack.driver && sudo killall coreaudiod`.

## Privacidad

Zero Hijack no recoge ni envía nada. Mira [Resources/Legal/PRIVACY.txt](Resources/Legal/PRIVACY.txt). El contrato de
licencia está en [Resources/Legal/EULA.txt](Resources/Legal/EULA.txt).
