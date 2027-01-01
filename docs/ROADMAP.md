# Pendientes e ideas

Lista viva: se marca lo que se hace y se suma lo que aparezca al tocar.

## Propuestas en la conversación (sin empezar)

- [ ] **Instrumento sin cambiar el modo a mano**: que *+ Instrumento VST* pase la pista a modo MIDI sola (hoy el botón está gris hasta elegir "Instrumento VST (MIDI)").
- [ ] **Cambiar de proyecto desde el pedal**: asignar un Program Change de la Chocolate a cada proyecto.

## Ideas

- [ ] Guardar los loops grabados en el proyecto (WAV por pista) y exportar la mezcla.
- [ ] Varios niveles de deshacer.
- [x] Más de 4 pistas, configurables de 1 a 16 (0.4.0).
- [ ] Quitar una pista del medio (hoy se quita siempre la última).
- [ ] Más de 4 efectos por pista.
- [ ] Reordenar arrastrando en el rig global (hoy: menú "mover izquierda/derecha").
- [ ] Sonido de click configurable (otra frecuencia, o un sample).
- [ ] Medidor de nivel por pista.
- [ ] Cambiar presets del rig con escenas (snapshot de bypass/parámetros) desde el pedal.
- [ ] Pulsación larga en pedales (ej.: mantener = borrar).
- [ ] Revisar en la práctica la compensación automática de latencia con la M-Track Duo por ASIO.

## Problemas conocidos

- Si un plugin se cuelga, se cierra toda la app (corren en el mismo proceso).
- El `.exe` no está firmado: Windows muestra el aviso de SmartScreen.
- Las acciones de GitHub `actions/checkout@v4` y `upload-artifact@v4` avisan que usan Node 20 (funciona igual; actualizar cuando haya versiones nuevas).
