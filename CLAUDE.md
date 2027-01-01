# LoopHost: guía para trabajar en este repo

Looper de hasta 16 pistas (abre con 4) con host VST3, en C++17 / JUCE 8.0.10, para Windows. El dueño es Antonio (guitarrista, IT de infraestructura, no programador C++): explicarle en español rioplatense, sin jerga innecesaria, y darle el `.exe` listo para probar.

Leer antes de cambiar código: `docs/ARQUITECTURA.md`. Pendientes e ideas: `docs/ROADMAP.md`.

## Compilar y probar (Linux)

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DLOOPHOST_NO_LTO=ON
cmake --build build -j2            # la primera vez tarda ~10 min (descarga y compila JUCE)
./build/LoopCoreTest_artefacts/Release/LoopCoreTest
./build/EngineTest_artefacts/Release/EngineTest build
```

Dependencias en Debian/Ubuntu: `libasound2-dev libxrandr-dev libxinerama-dev libxcursor-dev libxcomposite-dev libgl1-mesa-dev libfreetype-dev libfontconfig-dev`.

No se puede compilar para Windows desde Linux (JUCE 8 rechaza MinGW). El `.exe` lo genera GitHub Actions en cada push: esperar a que termine con `gh run list` / `gh run view`, y pasarle a Antonio el link de la ejecución (Artifacts → LoopHost-Windows) o del Release.

## Publicar una versión

1. Subir `VERSION` en `project(LoopHost VERSION ...)` de `CMakeLists.txt` y agregar la entrada en `CHANGELOG.md`; hacer push.
2. La release la crea Antonio en GitHub: *Releases → Draft a new release → Choose a tag → escribir `vX.Y.Z` → Create new tag → Publish release*.
3. Ese tag dispara el workflow, que compila y agrega `LoopHost-vX.Y.Z-Windows.zip` a la release.

Desde la sesión de Claude no se pueden subir tags: no intentar otras vías para publicar.

## Reglas

- **Hilo de audio**: nada de memoria nueva, locks bloqueantes, archivos ni interfaz. Ver la sección 3 de ARQUITECTURA.
- **Comandos a las pistas**: siempre con `LooperEngine::sendCommand`, que prepara el slot inactivo antes.
- **Acciones nuevas**: al final del `enum Action` (los pedales se guardan por número).
- **Ajustes del proyecto**: en `createStateXml`, `restoreStateXml` (con valor por defecto) y `resetSetup`.
- **Textos de la interfaz sin tildes ni símbolos no ASCII** (los literales se leen como ASCII). En comentarios y docs sí se pueden usar.
- Todo cambio de comportamiento del looper o del motor lleva un caso en `Tests/LoopCoreTest.cpp` o `Tests/EngineTest.cpp`, y los dos tests tienen que pasar antes de subir.
- Actualizar el README (manual de uso) si cambia algo que Antonio ve o toca.
- No cambiar el formato de `.loophost` sin mantener la lectura de los archivos viejos.
