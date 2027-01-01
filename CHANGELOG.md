# Cambios

## 0.4.0 (2027-01-01)

- **Hasta 16 pistas**: la app abre con 4 y se agregan o quitan con los botones **+** y **-** (de 1 a 16). Cuando no entran en la ventana se desplazan de costado, y la pista elegida se trae sola a la vista.
- El proyecto guarda la cantidad de pistas. Los proyectos anteriores abren igual que antes, con sus 4 pistas.
- Teclas 1 a 9 para elegir pista, y acciones de pedal "Seleccionar pista 5" a "16". Los pedales ya asignados no cambian.
- La ventana de pedales ahora es una lista desplazable.

## 0.3.0 (2027-01-01)

Primera versión publicada como Release.

- **Metrónomo y tempo**: BPM, tap tempo, compás, cuenta previa (0 a 8 tiempos), largo fijo en compases, click que no se graba y tres modos de click. El primer loop queda en compases enteros; las demás pistas arrancan en el próximo compás.
- Los plugins reciben el tempo y la posición del loop (delays sincronizados).
- Cerrar una pista se ajusta al final del ciclo (espera en vez de dejar silencio).
- Corregido: la cuenta mostraba 5-4-3-2 en 4/4; ahora 4-3-2-1.
- Corregido: una pista con Grabar tocado en el último compás arrancaba en el compás 2; ahora arranca en el 1.
- **Rig global** de hasta 32 efectos, compartido por las pistas de guitarra, con bypass y reordenamiento.
- **MIDI a efectos**: cambiar presets o prender pedales de los plugins desde la Chocolate.
- **Proyectos** `.loophost` con rig, pistas, plugins y su configuración, tempo y volúmenes; recientes y aviso de cambios sin guardar.
- Compilación en GitHub Actions con ASIO; tests del looper y de integración con plugins VST3 de prueba.

## 0.1.0

- Looper de 4 pistas sincronizadas, instrumento o entrada de audio por pista, 4 efectos VST3 por pista.
- Grabar, overdub, parar, deshacer/rehacer, borrar; compensación de latencia.
- Pedales MIDI con MIDI learn; atajos de teclado.
