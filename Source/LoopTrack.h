#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>
#include <cstdint>

//==============================================================================
// Reloj compartido entre todas las pistas. Lo define el primer loop grabado.
// Solo lo toca el hilo de audio.
struct LoopClock
{
    int64_t masterLength = 0;      // largo del loop maestro en muestras (0 = no hay)
    int64_t position = 0;          // muestras desde que arrancó el loop maestro
    bool masterRecording = false;  // se está grabando el loop maestro

    void reset() { masterLength = 0; position = 0; masterRecording = false; }
    bool isRunning() const { return masterLength > 0 || masterRecording; }
};

enum class LoopState : int { Empty = 0, Recording, Playing, Overdubbing, Stopped };

// Comandos que el hilo de mensajes le manda al hilo de audio.
namespace LoopCmd
{
    enum : int
    {
        None = 0,
        StartRecord,          // requiere prepareCleared() antes
        FinishRecord,
        FinishRecordAndStop,
        StartOverdub,         // requiere prepareCopy() antes
        FinishOverdub,
        FinishOverdubAndStop,
        Stop,
        Play,
        Clear,                // requiere prepareCleared() antes
        Undo,
        CancelArm = 50        // lo maneja el motor (cuenta previa), no la pista
    };

    inline bool isStart (int c) { return c == StartRecord || c == StartOverdub; }
}

//==============================================================================
// Una pista de loop con dos "versiones" (slots) para deshacer/rehacer.
// Cada operación destructiva (grabar, overdub, borrar) escribe en el slot
// inactivo y luego lo activa; deshacer simplemente vuelve al otro slot.
class LoopTrack
{
public:
    // Hilo de mensajes, con el audio detenido o antes de arrancar.
    void allocate (int capacitySamples)
    {
        capacity = capacitySamples;
        for (auto& s : slots)
        {
            s.buffer.setSize (2, capacitySamples, false, true, false);
            s.buffer.clear();
            s.length = 0;
            s.offset = 0;
            s.highWater = 0;
        }
        active.store (0);
        canToggle.store (false);
        state.store (LoopState::Empty);
        pending.store (LoopCmd::None);
        tailRemaining = 0;
        isMasterRecording = false;
    }

    int getCapacity() const { return capacity; }

    //==========================================================================
    // Hilo de mensajes: preparar el slot inactivo antes de mandar el comando.
    // Es seguro porque el hilo de audio solo lee/escribe el slot activo y solo
    // cambia de slot al ejecutar un comando que este hilo mandó.
    void prepareCleared()
    {
        auto& s = slots[1 - active.load()];
        auto hw = (int) juce::jmin<int64_t> (s.highWater.load(), capacity);
        if (hw > 0)
            s.buffer.clear (0, hw);
        s.highWater.store (0);
        s.length = 0;
        s.offset = 0;
    }

    void prepareCopy()
    {
        const int a = active.load();
        auto& src = slots[a];
        auto& dst = slots[1 - a];
        const int n = (int) src.length;

        // Limpiar lo que sobre del destino y copiar el loop actual.
        auto hw = (int) juce::jmin<int64_t> (dst.highWater.load(), capacity);
        if (hw > n)
            dst.buffer.clear (n, hw - n);
        for (int ch = 0; ch < 2; ++ch)
            dst.buffer.copyFrom (ch, 0, src.buffer, ch, 0, n);
        dst.length = src.length;
        dst.offset = src.offset;
        dst.highWater.store (n);
    }

    //==========================================================================
    // Hilo de audio: ejecutar un comando al principio del bloque.
    // compMaster: latencia a compensar si esta grabación es la maestra (entrada).
    // compFull:   latencia ida y vuelta (salida + entrada) para el resto.
    void handleCommand (int cmd, LoopClock& clock, int compMaster, int compFull)
    {
        const auto st = state.load();

        switch (cmd)
        {
            case LoopCmd::StartRecord:
            {
                flip();
                auto& s = cur();
                tailRemaining = 0;
                if (clock.masterLength == 0 && ! clock.masterRecording)
                {
                    isMasterRecording = true;
                    clock.masterRecording = true;
                    clock.position = 0;
                    s.offset = 0;
                    currentComp = compMaster;
                }
                else
                {
                    isMasterRecording = false;
                    const auto M = juce::jmax<int64_t> (1, clock.masterLength);
                    s.offset = (clock.position / M) * M;
                    currentComp = compFull;
                }
                s.length = 0;
                canToggle.store (true);
                state.store (LoopState::Recording);
                break;
            }

            case LoopCmd::FinishRecord:
            case LoopCmd::FinishRecordAndStop:
                if (st == LoopState::Recording)
                    finishRecording (clock, cmd == LoopCmd::FinishRecordAndStop);
                break;

            case LoopCmd::StartOverdub:
                if (cur().length > 0)
                {
                    flip();
                    tailRemaining = 0;
                    currentComp = compFull;
                    canToggle.store (true);
                    state.store (LoopState::Overdubbing);
                }
                break;

            case LoopCmd::FinishOverdub:
            case LoopCmd::FinishOverdubAndStop:
                if (st == LoopState::Overdubbing)
                {
                    tailRemaining = currentComp;
                    tailWraps = true;
                    state.store (cmd == LoopCmd::FinishOverdubAndStop ? LoopState::Stopped : LoopState::Playing);
                }
                break;

            case LoopCmd::Stop:
                if (st == LoopState::Playing)
                    state.store (LoopState::Stopped);
                break;

            case LoopCmd::Play:
                if (st == LoopState::Stopped)
                    state.store (LoopState::Playing);
                break;

            case LoopCmd::Clear:
                abortMasterIfNeeded (clock);
                flip();
                cur().length = 0;
                tailRemaining = 0;
                canToggle.store (true);
                state.store (LoopState::Empty);
                break;

            case LoopCmd::Undo:
                if (canToggle.load())
                {
                    abortMasterIfNeeded (clock);
                    flip();
                    tailRemaining = 0;
                    state.store (cur().length > 0 ? LoopState::Playing : LoopState::Empty);
                }
                break;

            default: break;
        }
    }

    // Hilo de audio. live = señal en vivo de la pista (ya con efectos, 2 canales).
    // Suma la reproducción del loop en out (2 canales). No suma la señal en vivo.
    void process (const juce::AudioBuffer<float>& live, juce::AudioBuffer<float>& out,
                  int numSamples, LoopClock& clock, float gain)
    {
        auto& s = cur();
        const float* inL = live.getReadPointer (0);
        const float* inR = live.getReadPointer (1);
        float* outL = out.getWritePointer (0);
        float* outR = out.getWritePointer (1);
        float* bufL = s.buffer.getWritePointer (0);
        float* bufR = s.buffer.getWritePointer (1);

        auto st = state.load();
        const bool playing = (st == LoopState::Playing || st == LoopState::Overdubbing) && s.length > 0;
        const bool recording = st == LoopState::Recording;
        const bool overdubbing = st == LoopState::Overdubbing;
        int64_t hw = s.highWater.load();
        bool hitCapacity = false;

        for (int i = 0; i < numSamples; ++i)
        {
            const int64_t p = clock.position + i;

            if (playing)
            {
                const auto idx = wrap (p - s.offset, s.length);
                outL[i] += bufL[idx] * gain;
                outR[i] += bufR[idx] * gain;
            }

            if (recording || overdubbing || tailRemaining > 0)
            {
                int64_t w = p - s.offset - currentComp;
                bool ok = false;

                if (recording)
                {
                    if (w >= capacity) { hitCapacity = true; }
                    else ok = w >= 0;
                }
                else if (s.length > 0)
                {
                    if (overdubbing || tailWraps) { w = wrap (w, s.length); ok = true; }
                    else ok = (w >= 0 && w < s.length);
                }

                if (ok)
                {
                    bufL[w] += inL[i];
                    bufR[w] += inR[i];
                    if (w + 1 > hw) hw = w + 1;
                }

                if (! recording && ! overdubbing && tailRemaining > 0)
                    --tailRemaining;
            }
        }

        s.highWater.store (hw);

        if (hitCapacity && state.load() == LoopState::Recording)
            finishRecording (clock, false);

        // Info para la interfaz
        st = state.load();
        if (s.length > 0 && st != LoopState::Recording)
            progress.store ((float) wrap (clock.position + numSamples - s.offset, s.length) / (float) s.length);
        else
            progress.store (0.0f);

        if (clock.masterLength > 0 && s.length > 0)
            cycles.store ((int) (s.length / clock.masterLength));
        else
            cycles.store (0);
    }

    bool isEmptyAndIdle() const
    {
        return state.load() == LoopState::Empty;
    }

    int64_t getLength() const { return slots[active.load()].length; }
    bool isRecordingMaster() const { return isMasterRecording && state.load() == LoopState::Recording; }

    // Largo exacto para el próximo FinishRecord (0 = automático). Solo hilo de audio.
    int64_t forcedLength = 0;

    // Para la interfaz / comandos
    std::atomic<LoopState> state { LoopState::Empty };
    std::atomic<int> pending { LoopCmd::None };
    std::atomic<bool> canToggle { false };
    std::atomic<float> progress { 0.0f };
    std::atomic<int> cycles { 0 };

    // Para tests
    const juce::AudioBuffer<float>& getActiveBuffer() const { return slots[active.load()].buffer; }
    int64_t getActiveOffset() const { return slots[active.load()].offset; }

private:
    struct Slot
    {
        juce::AudioBuffer<float> buffer;
        int64_t length = 0;
        int64_t offset = 0;
        std::atomic<int64_t> highWater { 0 };
    };

    static int64_t wrap (int64_t x, int64_t len)
    {
        auto r = x % len;
        return r < 0 ? r + len : r;
    }

    Slot& cur() { return slots[active.load()]; }
    void flip() { active.store (1 - active.load()); }

    void abortMasterIfNeeded (LoopClock& clock)
    {
        if (isMasterRecording && state.load() == LoopState::Recording)
            clock.masterRecording = false;
        isMasterRecording = false;
    }

    void finishRecording (LoopClock& clock, bool thenStop)
    {
        auto& s = cur();

        if (isMasterRecording)
        {
            isMasterRecording = false;
            clock.masterRecording = false;
            const auto L = juce::jmin<int64_t> (forcedLength > 0 ? forcedLength : clock.position, capacity);
            forcedLength = 0;

            if (L < minLoopSamples)
            {
                // Demasiado corto: se descarta.
                flip();
                state.store (cur().length > 0 ? LoopState::Playing : LoopState::Empty);
                return;
            }

            clock.masterLength = L;
            s.length = L;
        }
        else
        {
            const auto M = juce::jmax<int64_t> (1, clock.masterLength);
            const auto elapsed = juce::jmax<int64_t> (0, clock.position - s.offset - currentComp);
            int64_t n = elapsed / M;
            const double frac = (double) (elapsed - n * M) / (double) M;

            // Si se soltó apenas pasado el final de un ciclo, se redondea para abajo.
            if (n == 0 || frac > lateStopTolerance)
                ++n;

            const int64_t maxCycles = juce::jmax<int64_t> (1, capacity / M);
            if (forcedLength > 0)
                n = juce::jmax<int64_t> (1, forcedLength / M);
            forcedLength = 0;
            s.length = juce::jmin (n, maxCycles) * M;
        }

        tailRemaining = currentComp;
        tailWraps = false;
        state.store (thenStop ? LoopState::Stopped : LoopState::Playing);
    }

    Slot slots[2];
    std::atomic<int> active { 0 };
    int capacity = 0;

    // Solo hilo de audio
    bool isMasterRecording = false;
    int currentComp = 0;
    int64_t tailRemaining = 0;
    bool tailWraps = false;

public:
    int64_t minLoopSamples = 2000;
    double lateStopTolerance = 0.15;
};
