# LoopHost

Looper de hasta 16 pistas para Windows que carga plugins **VST3**: guitarra por la placa (con efectos VST en cada pista) e instrumentos VST tocados por MIDI. Se controla con pedales MIDI (M-Vave Chocolate u otro) y con el teclado de la PC.

## Qué hace

- **De 1 a 16 pistas sincronizadas** (abre con 4). El primer loop que grabás define el largo (loop maestro). Las demás pistas se alinean solas y pueden durar 1, 2, 3... veces ese largo.
- **Rig global de guitarra**: una cadena de efectos compartida (hasta 32 plugins) que va antes de todas las pistas de guitarra. Se agregan, reordenan, bypassean y cambian desde la barra "Rig global".
- Por pista: **una fuente** (entrada 1, entrada 2, entradas 1+2 estéreo, o un instrumento VST por MIDI), la opción **"Usar rig global"** y **4 ranuras de efectos propias** después del rig (por ejemplo, un reverb distinto para la pista del solo).
- **MIDI a efectos**: el MIDI que no está asignado al looper llega a los efectos (rig global y efectos de la pista seleccionada), para cambiar presets o prender un overdrive desde la Chocolate con el MIDI learn del propio plugin.
- **Metrónomo y tempo**: BPM, tap tempo, compás, **cuenta previa** de 0 a 8 tiempos, largo fijo opcional y click que no se graba. Con el tempo activo, todas las pistas quedan alineadas a compases. El tempo también se les pasa a los plugins, para que los delays sincronizados sigan al loop.
- **Proyectos** (`.loophost`): guardan el rig global, las pistas, los plugins con su configuración, volúmenes y mutes. Uno por tema: abrís "Simple Man" y está todo listo.
- Grabar → cerrar loop → overdub → reproducir, parar/reanudar, **deshacer/rehacer** (un nivel), borrar, volumen y mute por pista.
- **Compensación de latencia automática**: lo que tocás en un overdub queda alineado con lo que escuchabas (usa la latencia que informa el driver más la de los plugins; hay un ajuste manual en ms).
- Cerrar una pista se ajusta al ciclo del loop: si cerrás un poco antes del final, sigue grabando hasta el final del ciclo ("CERRANDO..."). Si cerrás un poco después (menos de un cuarto de ciclo), recorta lo que sobra.
- **MIDI learn** para los pedales: cualquier acción se asigna a un CC, nota o Program Change.
- Además guarda sola la última sesión: al abrir LoopHost queda como lo dejaste. El dispositivo de audio, los plugins escaneados y el mapeo de pedales son de la app (no del proyecto), así que valen para todos los temas. Los loops grabados no se guardan en disco.

Lo que se graba en el loop es la señal **ya procesada** por los efectos de esa pista.

## Cómo obtener el .exe

**La forma normal**: en GitHub, sección **Releases** (columna derecha del repo) → última versión → bajar `LoopHost-vX.Y.Z-Windows.zip`. Para versiones de prueba entre releases: pestaña **Actions** → última ejecución en verde → *Artifacts* → **LoopHost-Windows**. En los dos casos hay que tener la sesión de GitHub iniciada.

### Opción A: GitHub Actions (no hace falta instalar nada)
1. Creá un repositorio en GitHub (puede ser privado) y subí esta carpeta completa, incluida `.github`.
2. En la pestaña **Actions** se ejecuta "Compilar para Windows" (tarda unos 15 a 20 min la primera vez).
3. Al terminar, bajá el artefacto **LoopHost-Windows**: adentro está `LoopHost.exe`.

El workflow intenta bajar el ASIO SDK de Steinberg. Si en el log ves "ASIO SDK en ...", el .exe tiene ASIO; si no, funciona igual con WASAPI.

### Opción B: compilar en tu PC
1. Instalá **Visual Studio 2022 Community** con la carga "Desarrollo para el escritorio con C++" (trae CMake).
2. (Recomendado) Bajá el **ASIO SDK** de steinberg.net/developers y descomprimilo, por ejemplo en `C:\asiosdk`.
3. Abrí "Developer Command Prompt for VS 2022" en esta carpeta y ejecutá:
   ```
   compilar-windows.bat C:\asiosdk
   ```
   (sin argumento compila sin ASIO). El resultado queda en `build\LoopHost_artefacts\Release\LoopHost.exe`.

La primera vez CMake descarga JUCE 8 desde GitHub automáticamente.

## Primeros pasos

1. **Audio / MIDI**: elegí el tipo **ASIO** y el driver de la M-Track Duo (o "Windows Audio (Exclusive Mode)" si compilaste sin ASIO). Activá las entradas 1 y 2 y bajá el buffer lo más que aguante sin cortes (128 o 256). En la misma ventana tildá tus entradas MIDI (la Chocolate y el teclado MIDI, si tenés).
2. **Escanear plugins** → botón *Options...* → *Scan for new or updated VST3 plug-ins*. Por defecto busca en `C:\Program Files\Common Files\VST3`. Si un plugin cuelga el escaneo, queda anotado y se saltea la próxima vez.
3. En cada pista elegí la fuente:
   - Guitarra: "Entrada 1 (guitarra)" y cargá efectos (por ejemplo el NAM como primer efecto y un IR/cab después).
   - Instrumento: "Instrumento VST (MIDI)" → *+ Instrumento VST*. Las notas MIDI van **solo a la pista seleccionada**.
4. **Pedales MIDI**: tocá *Aprender* al lado de cada acción y pisá el pedal. Sugerencia para los 4 pedales de la Chocolate:
   - A: Grabar / Overdub / Reproducir
   - B: Parar / Reanudar pista
   - C: Deshacer / Rehacer
   - D: Pista siguiente

   También se pueden asignar *Metrónomo on/off* y *Tap tempo*.

   Si tus pedales están en modo **toggle** (mandan 127 y 0 alternado), tildá la opción de modo alternado; si son **momentáneos** (127 al pisar, 0 al soltar), dejala sin tildar.

## Cadena de señal

```
Guitarra -> [Rig global: efecto 1 -> efecto 2 -> ... ] -> [Efectos de la pista 1..4] -> Loop
Teclado MIDI -> [Instrumento VST de la pista] -> [Efectos de la pista 1..4] -> Loop
```

Ejemplo de rig: overdrive -> TONE3000 (NAM + IR) -> chorus -> delay -> reverb. Si una pista no lleva "Usar rig global", la guitarra entra directa a sus efectos propios.

El rig global procesa una sola vez (no una copia por pista), así que un rig pesado no se multiplica por la cantidad de pistas.

## Agregar y quitar pistas

A la derecha de las pistas están los botones **+** y **-**, con la cantidad actual en el medio (por ejemplo, 6/16).

- **+** agrega una pista vacía al final, hasta 16. Se puede hacer con los loops sonando.
- **-** quita la **última** pista. Si tiene un loop o plugins, pregunta antes, porque se pierden.
- Cuando las pistas no entran en la ventana, aparece una barra para moverse de costado. Al elegir una pista con el pedal o el teclado, se trae sola a la vista.
- La cantidad se guarda en el proyecto. Los proyectos hechos con versiones anteriores abren con sus 4 pistas.
- Cada pista ocupa unos 46 MB de memoria a 48 kHz: 4 pistas son unos 184 MB y 16 unos 740 MB (el doble a 96 kHz).

## Metrónomo y cuenta previa

Barra **Metrónomo** (o tecla **C** para prenderlo):

- **BPM** y **Tap** (o tecla **T**, tocando 3 o 4 veces al ritmo).
- **Compás**: 2/4, 3/4, 4/4, 5/4, 6/8, 7/8, 12/8 (en 6/8 suenan las 6 corcheas).
- **Cuenta**: cuántos tiempos de click suenan antes de grabar el primer loop (sin cuenta, 1, 2, 3, 4 u 8).
- **Largo**: *Manual* (cerrás con el pedal) o 1, 2, 4, 8, 16 compases (se cierra solo, para tocar sin pisar nada).
- **Click**: *Solo la cuenta*, *Cuenta y grabando* (también en los overdubs) o *Siempre*. El click va a la salida pero **no se graba** en los loops.

Cómo funciona con el tempo prendido:

1. **Primera pista**: das Grabar, la pista muestra "CUENTA 4, 3, 2, 1" y la grabación arranca exactamente en el 1. Al cerrar, el loop se ajusta a **compases enteros**: si cerrás un poco antes, sigue hasta el final del compás; si cerrás apenas después, recorta.
2. **Las demás pistas** usan el mismo tempo: al dar Grabar arrancan en el **próximo compás**, y la pista muestra los tiempos que faltan. Para que una pista arranque en el compás 1 del loop, tocá Grabar durante el último compás. Así quedan siempre en tiempo con la primera y no se cruzan.
3. Mientras haya loops grabados, el BPM y el compás quedan **fijos**. Si borrás todo, los podés cambiar.
4. Un segundo toque durante la cuenta (o Parar) la cancela.

El tempo se guarda en el proyecto: "Simple Man" abre con su BPM, su cuenta y su largo.

Sin el metrónomo prendido funciona como antes: el primer loop dura lo que toques y las demás pistas se alinean a ese largo.

## Proyectos

Botón **Proyecto** (o atajos):
- **Nuevo** (Ctrl+N): sin plugins, todo en valores por defecto.
- **Abrir...** (Ctrl+O) y **Recientes**.
- **Guardar** (Ctrl+S) / **Guardar como...** (Ctrl+Shift+S).

Se guardan por defecto en `Documentos\LoopHost\Proyectos`. Si hay cambios sin guardar, te pregunta antes de abrir otro. **Abrir un proyecto borra los loops grabados** (empezás el tema de cero). Si un plugin del proyecto no está instalado, te avisa cuál y carga el resto.

Arrastrar un `.loophost` sobre `LoopHost.exe` (o asociar la extensión en Windows) lo abre directamente.

## Cómo se usa

La **pista seleccionada** (borde azul) es la que recibe la guitarra y el MIDI, y la que controlan los pedales. Al cambiar de pista, si la anterior estaba grabando u overdubeando, se cierra sola.

| Tecla | Acción |
|---|---|
| Espacio | Grabar → cerrar loop → overdub → fin overdub |
| S | Parar / reanudar pista |
| Z | Deshacer / rehacer |
| Supr o Retroceso | Borrar pista |
| 1 a 9 | Elegir pista (de la 10 a la 16: flechas, mouse o pedal) |
| ← → | Pista anterior / siguiente |
| A | Parar / reanudar todo |
| M | Mute de la pista seleccionada |
| C | Metrónomo on / off |
| T | Tap tempo |
| Ctrl+N / Ctrl+O / Ctrl+S | Proyecto nuevo / abrir / guardar |

Colores: gris = vacía, amarillo = cuenta previa, rojo = grabando, verde = reproduciendo, naranja = overdub, azul = parada. "x2" indica que el loop dura 2 ciclos del maestro.

Si borrás todas las pistas, el loop maestro se reinicia y el próximo que grabes define el nuevo largo.

## Si algo no anda

- **La Chocolate por Bluetooth no aparece**: emparejala en la configuración de Bluetooth de Windows y reiniciá LoopHost. Si sigue sin aparecer, conectala por cable USB, si tu modelo lo permite.
- **Los overdubs quedan corridos**: ajustá "Ajuste manual de latencia" en *Audio / MIDI* (positivo si lo grabado queda tarde, negativo si queda adelantado).
- **Cortes o clicks**: subí el buffer en *Audio / MIDI* o sacá algún plugin pesado.
- **No suena un instrumento**: revisá que la pista esté en "Instrumento VST (MIDI)", que esté seleccionada y que el teclado MIDI esté tildado en *Audio / MIDI*.
- La configuración se guarda en `%APPDATA%\LoopHost\LoopHost.settings`. Si algo queda trabado, cerrá la app y borrá ese archivo.

## Límites de esta versión

- Solo VST3 (JUCE 8 ya no carga VST2).
- Máximo 16 pistas y 60 s por pista; un nivel de deshacer.
- 4 efectos propios por pista (el rig global no tiene ese límite).
- Los plugins corren dentro del mismo proceso: si un plugin se cuelga, se cierra LoopHost.

## Código

Detalle técnico en [docs/ARQUITECTURA.md](docs/ARQUITECTURA.md), pendientes en [docs/ROADMAP.md](docs/ROADMAP.md) y versiones en [CHANGELOG.md](CHANGELOG.md).

- `Source/LoopTrack.h`: lógica del looper (sincronía, overdub, deshacer, latencia). Sin dependencias de interfaz.
- `Source/LooperEngine.*`: audio, rig global, host de plugins, MIDI y pedales, proyectos.
- `Source/MainComponent.*`, `Source/Main.cpp`: interfaz.
- `Tests/LoopCoreTest.cpp`: tests del looper.
- `Tests/EngineTest.cpp` y `Tests/TestPlugins/`: test de integración del motor con dos VST3 de prueba.
- Los dos tests se ejecutan en cada compilación de GitHub Actions.

Hecho con [JUCE 8](https://juce.com) (licencia GPLv3 para uso personal / código abierto). El ASIO SDK de Steinberg también está disponible bajo GPLv3.
