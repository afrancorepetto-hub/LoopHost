# LoopHost: cómo funciona por dentro

Documento técnico para entender el código y cambiarlo sin romper nada. El manual de uso está en el [README](../README.md).

## 1. Qué es

Aplicación de escritorio en C++17 con [JUCE 8.0.10](https://juce.com): un looper de hasta 16 pistas sincronizadas que carga plugins VST3 (instrumentos y efectos), con un rig de guitarra compartido, metrónomo con cuenta previa, control por pedal MIDI y proyectos guardables. Se usa en Windows (ASIO o WASAPI); también compila en Linux, que es donde se desarrolla y se corren los tests.

## 2. Archivos

| Archivo | Qué contiene |
|---|---|
| `Source/LoopTrack.h` | El looper puro: una pista con dos versiones (deshacer/rehacer), grabar, overdub, reproducir, compensación de latencia. **No** sabe nada de plugins, MIDI ni interfaz. |
| `Source/LooperEngine.h/.cpp` | El motor: callback de audio, pistas (1 a 16), rig global, host de plugins, MIDI (pedales y teclado), tempo/metrónomo, cuenta previa, proyectos y configuración. |
| `Source/MainComponent.h/.cpp` | Interfaz: barra superior, rig global, barra de tempo, pistas, ventanas de plugins, diálogos (audio, pedales, escaneo) y manejo de proyectos. |
| `Source/Main.cpp` | Arranque de la app, ventana principal, archivo de configuración, abrir un `.loophost` pasado por línea de comandos. |
| `Tests/LoopCoreTest.cpp` | Tests de `LoopTrack` (sin audio real). |
| `Tests/EngineTest.cpp` | Test de integración: el motor real con dos VST3 de prueba. |
| `Tests/TestPlugins/` | `TestSine` (sinte: seno mientras hay una nota) y `TestGain` (ganancia 0.5, responde a CC7). |
| `.github/workflows/build-windows.yml` | Compilación en Windows, tests, artefacto `.exe` y release al crear un tag. |

## 3. Hilos: la regla más importante

Hay tres hilos y **el de audio nunca puede esperar**:

| Hilo | Qué hace | Qué no puede hacer |
|---|---|---|
| **Audio** (`audioDeviceIOCallbackWithContext`) | Procesa cada bloque (64 a 1024 muestras) | Reservar memoria, bloquear locks, tocar la interfaz, leer archivos |
| **Mensajes** (interfaz) | Botones, menús, cargar plugins, guardar/abrir proyectos | Escribir en los buffers que el audio está usando |
| **MIDI** (`handleIncomingMidiMessage`) | Recibe pedales y teclado | Cualquier cosa lenta: solo reenvía |

Cómo se comunican:

- **Comandos de pista**: el hilo de mensajes escribe un comando en `LoopTrack::pending` (atómico). El audio lo toma al principio del siguiente bloque. Si ya hay uno pendiente, la acción se encola en `deferred` y un `Timer` la reintenta cada 3 ms.
- **Preparar antes de mandar**: operaciones caras (limpiar o copiar un buffer de 60 s) se hacen en el hilo de mensajes **sobre el slot inactivo** de la pista, que el audio no toca. Recién después se manda el comando que lo activa.
- **Plugins**: se crean y preparan en el hilo de mensajes y se enchufan bajo un `SpinLock`. El audio usa `ScopedTryLock`: si el lock está ocupado ese bloque, se saltea el plugin (un bloque en silencio o sin efecto, inaudible) en vez de esperar.
- **Cantidad de pistas** (`setNumTracks`): las 16 pistas existen siempre como objetos, pero solo las primeras `trackCount` se procesan y tienen buffers reservados. Al agregar, la memoria se reserva **antes** de habilitar la pista; al quitar, primero se apaga y **después** se liberan plugins y memoria. El cambio se hace con `layoutLock`, que el audio toma con `ScopedTryLock` durante todo el bloque. Con ese lock tomado no se reserva ni se libera nada.
- **Parámetros simples** (volumen, mute, BPM, modo de entrada): `std::atomic`.
- **Pedales**: el hilo MIDI no ejecuta la acción; la manda al hilo de mensajes con `MessageManager::callAsync`.
- **Interfaz**: un `Timer` a 30 Hz lee atómicos (estado, progreso, cuenta, pulso) y redibuja.

## 4. Camino de la señal (cada bloque)

```
Entrada de la placa ─┐
                     ├─> (pista seleccionada, modo audio) ─> Rig global ─> Efectos de la pista ─┐
Teclado MIDI ────────┴─> (pista seleccionada, modo MIDI) ─> Instrumento ─> Efectos de la pista ─┤
                                                                                                 v
                                             LoopTrack: graba / overdub de la señal procesada
                                                                                                 v
                          Mezcla = reproducción de los loops    + monitoreo en vivo + click ─> Master ─> Salida
```

`LooperEngine::processChunk` hace, en orden:

1. Extrae el MIDI del pedazo de bloque.
2. `processScheduled()`: ejecuta arranques y cierres agendados (cuenta previa, cierre a compás, largo fijo).
3. Comandos pendientes de las pistas: **primero los que cierran, después los que arrancan**, para que una pista nueva nunca se crea "maestra" mientras otra está cerrando el maestro.
4. Actualiza el `AudioPlayHead` (tempo y posición para los plugins).
5. Arma la entrada en vivo según el modo de la pista seleccionada.
6. Procesa el rig global. Siempre se procesa, aunque la pista no lo use, para que las colas de delay/reverb se apaguen naturalmente.
7. Para cada pista habilitada: instrumento o entrada → efectos de la pista → `LoopTrack::process` → mezcla.
8. Metrónomo (directo a la salida, no se graba).
9. Avanza el reloj.

El bloque del dispositivo se parte en pedazos (`processChunk`) cuando un evento agendado cae en el medio, para que la cuenta previa y los cierres caigan en la **muestra exacta**.

Solo la pista seleccionada recibe la guitarra y las notas MIDI. Al cambiar de pista se cierran su grabación/overdub y se manda *all notes off* a su instrumento.

## 5. LoopTrack: el looper

### Reloj compartido (`LoopClock`)
- `masterLength`: largo del primer loop (0 = no hay). Todo se alinea a esto.
- `position`: muestras desde que arrancó el loop maestro. Nunca se reinicia mientras haya loops; la posición dentro de un loop es `position mod largo`.
- Cuando todas las pistas quedan vacías, el reloj se reinicia y el próximo loop define un largo nuevo.

### Estados de una pista
`Empty → Recording → Playing ⇄ Overdubbing`, y `Playing ⇄ Stopped`.

### Dos slots para deshacer
Cada pista tiene dos buffers. Grabar, overdub y borrar escriben en el **slot inactivo** y después lo activan; **deshacer** es volver al otro slot (y **rehacer**, volver otra vez). Así deshacer es instantáneo y no copia nada en el hilo de audio. Costo: un solo nivel de deshacer.

### Pistas que no son la maestra
Su `offset` es el inicio del ciclo del maestro en el que empezaron a grabar, y su largo es siempre un múltiplo del maestro. La reproducción lee `(position − offset) mod largo`, así que quedan siempre en fase.

### Compensación de latencia
Lo que llega por la entrada está atrasado respecto de lo que escuchaste. Al escribir se resta:
- Loop maestro: latencia de **entrada** + latencia de los plugins.
- Overdubs y demás pistas: **entrada + salida** + plugins (tocás sobre lo que escuchás, que salió con retraso).
- Pistas MIDI: sin latencia de entrada de audio.
- Más el ajuste manual en ms (*Audio / MIDI*).

Al cerrar, la pista sigue escribiendo una "cola" de esa misma cantidad de muestras para completar el final.

### Capacidad
60 s por pista (`maxLoopSeconds`), reservados al arrancar el audio o al agregar la pista. Memoria: 60 s × 48 kHz × 2 canales × 4 bytes × 2 slots ≈ 46 MB por pista (4 pistas ≈ 184 MB, 16 ≈ 740 MB). Las pistas que no están en uso no reservan nada.

## 6. Tempo, cuenta previa y cierres

Todo en el hilo de audio, dentro de `LooperEngine` (el `LoopTrack` solo recibe `forcedLength`).

- **Grilla**: `gridOrigin` es la muestra global donde empieza el compás 1. Con loop maestro a tempo, el largo del pulso sale del loop (`masterLength / (compases × tiempos)`), así el click nunca se corre respecto del loop.
- **Primer loop**: `armOrStart` agenda el arranque en `ahora + cuenta × pulso` y fija `gridOrigin` ahí. Durante la cuenta la pista está en `Empty` pero `armedStart ≥ 0` (la interfaz muestra "CUENTA 4, 3, 2, 1").
- **Pistas siguientes**: arrancan en el próximo compás (`ceil(posición / compás)`). Tocar Grabar en el último compás → arrancan en el compás 1.
- **Cerrar** (`requestFinish`): se redondea a compases (maestro) o a ciclos del maestro (demás). Si pasó menos de un 25 % del compás/ciclo, se recorta; si no, sigue grabando hasta el final ("CERRANDO...").
- **Largo fijo**: `autoFinishAt` dispara el mismo cierre después de N compases.
- **Bloqueo**: con loops grabados o una cuenta en curso, BPM y compás no se pueden cambiar (`isTempoLocked`).
- **Plugins**: `LoopPlayHead` les informa BPM, compás, si está sonando y la posición en negras (PPQ), para delays y efectos sincronizados.
- Sin tempo, todo funciona como un looper libre: el maestro dura lo que tocaste y las demás pistas se alinean a ciclos.

## 7. Plugins

- Solo **VST3** (JUCE 8 ya no carga VST2). LV2/AU desactivados.
- Escaneo con `PluginListComponent` de JUCE; la lista queda en la configuración. Un plugin que cuelga el escaneo se anota en `PluginsQueFallaron.txt` y se saltea.
- Cada ranura (`PluginSlot`) guarda la instancia, la **descripción con la que se cargó** (no la que devuelve la instancia, que en Linux apunta a un `.so` interno) y el bypass.
- `runPlugin` adapta canales: efectos mono reciben L+R/2; salida mono se duplica a los dos canales. Plugins con más de 64 canales se saltean.
- Los efectos reciben una **copia** del MIDI (si "MIDI a efectos" está activo): el rig global siempre, los de la pista solo si está seleccionada.
- Los mensajes MIDI asignados a acciones del looper **no** llegan a los plugins.
- Todos los plugins corren en el proceso de la app: si uno se cuelga, se cierra LoopHost.

## 8. MIDI y pedales

- Todas las entradas MIDI habilitadas llegan a `handleIncomingMidiMessage`.
- Una asignación (`MidiBinding`) es CC, nota o Program Change + canal + número, empaquetada en un `int` atómico (sin locks).
- CC en modo normal: dispara con valor > 0 (pisar) e ignora el 0 (soltar). En modo *toggle*: dispara con cualquier valor.
- MIDI learn: el próximo mensaje "pisado" queda asignado a la acción y se libera de cualquier otra.
- Windows: `JUCE_USE_WINRT_MIDI=1` para MIDI por Bluetooth LE.

## 9. Persistencia

**Configuración de la app**: `%APPDATA%\LoopHost\LoopHost.settings` en Windows (`~/.config/LoopHost/` en Linux). Guarda dispositivo de audio, plugins escaneados, pedales, ajuste de latencia, la última sesión y el proyecto actual/recientes.

**Proyecto** `.loophost` (XML, carpeta por defecto `Documentos\LoopHost\Proyectos`):

```xml
<LoopHostProject version="2" selected="0" master="0.8">
  <TEMPO enabled="1" bpm="120" beatsPerBar="4" countIn="4" fixedBars="0" clickMode="1" clickVolume="0.5"/>
  <GLOBAL>
    <SLOT index="0" bypass="0"><PLUGIN .../><STATE>base64</STATE></SLOT>
  </GLOBAL>
  <TRACK input="0" useGlobal="1" volume="0.8" mute="0">
    <SLOT index="-1">...instrumento...</SLOT>
    <SLOT index="0">...efecto 1...</SLOT>
  </TRACK>
  ... un TRACK por pista (1 a 16)
</LoopHostProject>
```

- `STATE` es el estado completo del plugin (`getStateInformation`) en base64.
- Si un plugin no está donde dice el proyecto, se busca en la lista escaneada por id + nombre + formato.
- La cantidad de pistas es la cantidad de `TRACK`; no hay un atributo aparte. Por eso los proyectos viejos abren con 4, y una versión vieja abre uno nuevo con sus primeras 4.
- Abrir un proyecto borra los loops grabados.
- "Cambios sin guardar" se detecta comparando el XML actual con el último guardado (sin el atributo `selected`).
- Formato versión 1 (`LoopHostTracks`, sin rig global ni tempo) se sigue abriendo.
- Los **loops grabados no se guardan**.

## 10. Compilación y tests

| Dónde | Cómo |
|---|---|
| GitHub Actions | Cada push compila en Windows, corre los dos tests y deja el artefacto `LoopHost-Windows`. Al crear una release con tag `vX.Y.Z` en GitHub, el workflow le agrega el `.zip` con el `.exe`. |
| Windows local | `compilar-windows.bat [carpeta ASIO SDK]` con Visual Studio 2022+. |
| Linux | `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLOOPHOST_NO_LTO=ON && cmake --build build` |

Tests:
- `LoopCoreTest`: sincronía, overdub, deshacer/rehacer, redondeo de ciclos, compensación de latencia, largo forzado.
- `EngineTest <carpeta de build>`: sinte por MIDI, efectos, grabación, pedales y MIDI learn, rig global (orden, bypass), MIDI a efectos, proyectos, metrónomo (cuenta 4-3-2-1, arranque exacto, cierre a compás, pista que arranca en el compás 1, largo fijo), hasta 16 pistas (grabarlas todas, agregar y quitar con loops sonando y con el audio en otro hilo, proyectos viejos).

Opciones de CMake: `JUCE_DIR` (JUCE local en vez de descargarlo), `ASIO_SDK_DIR`, `LOOPHOST_NO_LTO`, `LOOPHOST_TESTS`, `LOOPHOST_ENGINE_TESTS`.

**ASIO**: el SDK nuevo de Steinberg define `ASIOInt32` como `int32_t` y JUCE usa `long`. En Windows son del mismo tamaño; el workflow reescribe ese `typedef` a `long` en el SDK descargado. Si la compilación con ASIO falla igual, reintenta sin ASIO.

## 11. Detalles que ya causaron bugs

- **Texto en la interfaz**: los literales de C++ se interpretan como ASCII; un "·" o una tilde aparecen como "Â·". Se escribe sin tildes o con `CharPointer_UTF8`.
- **Cambios de parámetros VST3** desde el host llegan al plugin recién en el próximo bloque de audio: un test que guarda el estado sin procesar un bloque guarda el valor viejo.
- **Cuenta previa**: el número de la pista es "tiempos que faltan contando el actual" (4, 3, 2, 1); no sumarle 1.
- **Pistas siguientes con tempo**: arrancan en el próximo compás; exigirles la cuenta completa hacía saltar un compás.
- **`Viewport` y las flechas**: un `Viewport` de JUCE toma el foco y se queda con las flechas del teclado; `tracksView` lo tiene desactivado para que sigan cambiando de pista.
- **Ruta de configuración en Linux**: JUCE usa `~/<carpeta>` por defecto; se fuerza `~/.config/LoopHost`.

## 12. Cómo agregar cosas

**Una acción nueva (tecla/pedal)**
1. Agregarla al final de `enum class Action` (antes de `NumActions`). Al final, porque las asignaciones de pedales se guardan por número.
2. Nombre en `getActionName`.
3. Qué hace, en `LooperEngine::doAction`.
4. Tecla, en `MainComponent::keyPressed`, y actualizar `helpLabel` y el README.

**Un ajuste que se guarde en el proyecto**
1. `std::atomic` en `LooperEngine`.
2. Escribirlo en `createStateXml`, leerlo en `restoreStateXml` (con valor por defecto) y resetearlo en `resetSetup`.
3. Control en la interfaz y sincronizarlo en el `refresh()` de su componente.

**Algo que pase en el audio**
- Sin `new`, `malloc`, vectores que crezcan ni locks bloqueantes. Reservar en `prepareInternal`.
- Si necesita una operación cara, prepararla en el hilo de mensajes sobre datos que el audio no esté usando y mandar un comando.
- Agregar un caso en `EngineTest`.
