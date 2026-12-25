// Test del núcleo del looper (sin audio real, sin GUI).
#include "../Source/LoopTrack.h"
#include <cstdio>
#include <cmath>
#include <vector>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf ("FALLA linea %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

struct Sim
{
    static constexpr int block = 64;
    LoopClock clock;
    std::vector<LoopTrack> tracks;
    juce::AudioBuffer<float> live { 2, block }, out { 2, block };
    int compMaster = 0, compFull = 0;

    explicit Sim (int n, int capacity) : tracks ((size_t) n)
    {
        for (auto& t : tracks) t.allocate (capacity);
    }

    void send (int t, int cmd)
    {
        if (cmd == LoopCmd::StartRecord || cmd == LoopCmd::Clear) tracks[(size_t) t].prepareCleared();
        if (cmd == LoopCmd::StartOverdub) tracks[(size_t) t].prepareCopy();
        tracks[(size_t) t].pending.store (cmd);
    }

    // liveValue(t, globalPos) da la señal en vivo de la pista t
    template <typename F>
    void run (int blocks, F liveValue, std::vector<float>* capture = nullptr)
    {
        for (int b = 0; b < blocks; ++b)
        {
            std::vector<int> cmds;
            for (auto& t : tracks) cmds.push_back (t.pending.exchange (LoopCmd::None));
            for (size_t i = 0; i < tracks.size(); ++i)
                if (cmds[i] != LoopCmd::None && ! LoopCmd::isStart (cmds[i]))
                    tracks[i].handleCommand (cmds[i], clock, compMaster, compFull);
            for (size_t i = 0; i < tracks.size(); ++i)
                if (LoopCmd::isStart (cmds[i]))
                    tracks[i].handleCommand (cmds[i], clock, compMaster, compFull);

            out.clear();
            for (size_t i = 0; i < tracks.size(); ++i)
            {
                for (int s = 0; s < block; ++s)
                {
                    float v = liveValue ((int) i, clock.position + s);
                    live.setSample (0, s, v);
                    live.setSample (1, s, v);
                }
                tracks[i].process (live, out, block, clock, 1.0f);
            }
            if (capture)
                for (int s = 0; s < block; ++s) capture->push_back (out.getSample (0, s));

            if (clock.isRunning()) clock.position += block;

            bool allEmpty = true;
            for (auto& t : tracks) allEmpty = allEmpty && t.isEmptyAndIdle();
            if (allEmpty) clock.reset();
        }
    }
};

int main()
{
    // 1) Loop maestro de 100 bloques (6400 muestras)
    {
        Sim sim (2, 100000);
        sim.send (0, LoopCmd::StartRecord);
        sim.run (100, [] (int t, int64_t p) { return t == 0 ? (float) (p % 1000) : 0.0f; });
        sim.send (0, LoopCmd::FinishRecord);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (sim.clock.masterLength == 6400);
        CHECK (sim.tracks[0].state.load() == LoopState::Playing);
        CHECK (sim.tracks[0].getLength() == 6400);

        // Reproduce lo grabado, sincronizado
        std::vector<float> cap;
        const auto startPos = sim.clock.position;
        sim.run (100, [] (int, int64_t) { return 0.0f; }, &cap);
        bool okPlay = true;
        for (size_t i = 0; i < cap.size(); ++i)
        {
            auto idx = (startPos + (int64_t) i) % 6400;
            if (std::abs (cap[i] - (float) (idx % 1000)) > 1e-3f) { okPlay = false; break; }
        }
        CHECK (okPlay);

        // 2) Overdub de un ciclo con valor constante 1 -> suma 1
        sim.send (0, LoopCmd::StartOverdub);
        sim.run (100, [] (int t, int64_t) { return t == 0 ? 1.0f : 0.0f; });
        sim.send (0, LoopCmd::FinishOverdub);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        auto& buf = sim.tracks[0].getActiveBuffer();
        bool okOd = true;
        for (int i = 0; i < 6400; ++i)
            if (std::abs (buf.getSample (0, i) - (float) (i % 1000) - 1.0f) > 1e-3f) { okOd = false; break; }
        CHECK (okOd);

        // 3) Deshacer vuelve a la versión sin overdub; rehacer la recupera
        sim.send (0, LoopCmd::Undo);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (std::abs (sim.tracks[0].getActiveBuffer().getSample (0, 5) - 5.0f) < 1e-3f);
        sim.send (0, LoopCmd::Undo);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (std::abs (sim.tracks[0].getActiveBuffer().getSample (0, 5) - 6.0f) < 1e-3f);

        // 4) Pista 2 grabando ~1.5 ciclos -> largo de 2 ciclos, alineada
        sim.send (1, LoopCmd::StartRecord);
        sim.run (150, [] (int t, int64_t) { return t == 1 ? 2.0f : 0.0f; });
        sim.send (1, LoopCmd::FinishRecord);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (sim.tracks[1].getLength() == 12800);
        CHECK (sim.tracks[1].getActiveOffset() % 6400 == 0);
        CHECK (sim.tracks[1].cycles.load() == 2);

        // 5) Pista 2: soltar apenas pasado el ciclo -> redondea para abajo
        sim.send (1, LoopCmd::Clear);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        // esperar al inicio exacto de un ciclo
        while (sim.clock.position % 6400 != 0) sim.run (1, [] (int, int64_t) { return 0.0f; });
        sim.send (1, LoopCmd::StartRecord);
        sim.run (105, [] (int t, int64_t) { return t == 1 ? 3.0f : 0.0f; }); // 1 ciclo + 5 bloques
        sim.send (1, LoopCmd::FinishRecord);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (sim.tracks[1].getLength() == 6400);

        // 6) Borrar todo resetea el reloj
        sim.send (0, LoopCmd::Clear);
        sim.send (1, LoopCmd::Clear);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (sim.clock.masterLength == 0);
        CHECK (sim.clock.position == 0);
    }

    // 7) Compensación de latencia en overdub: un impulso tocado "a tiempo" con lo
    //    que se escucha llega comp muestras tarde y debe quedar en su lugar.
    {
        Sim sim (1, 100000);
        sim.compMaster = 0;
        sim.compFull = 300;
        sim.send (0, LoopCmd::StartRecord);
        sim.run (100, [] (int, int64_t) { return 0.0f; });
        sim.send (0, LoopCmd::FinishRecord);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        while (sim.clock.position % 6400 != 0) sim.run (1, [] (int, int64_t) { return 0.0f; });
        sim.send (0, LoopCmd::StartOverdub);
        // El músico toca en el índice 1000 del loop; llega 300 muestras después.
        sim.run (100, [] (int, int64_t p) { return (p % 6400) == 1300 ? 1.0f : 0.0f; });
        sim.send (0, LoopCmd::FinishOverdub);
        sim.run (10, [] (int, int64_t) { return 0.0f; });
        CHECK (std::abs (sim.tracks[0].getActiveBuffer().getSample (0, 1000) - 1.0f) < 1e-3f);
        CHECK (std::abs (sim.tracks[0].getActiveBuffer().getSample (0, 1300)) < 1e-3f);
    }

    // 8) Maestro con latencia de entrada: la cola después de soltar completa el final
    {
        Sim sim (1, 100000);
        sim.compMaster = 128;
        sim.send (0, LoopCmd::StartRecord);
        // la señal llega 128 muestras tarde: el valor "real" del instante k es k
        sim.run (100, [] (int, int64_t p) { return (float) (p - 128); });
        sim.send (0, LoopCmd::FinishRecord);
        sim.run (5, [] (int, int64_t p) { return (float) (p - 128); });
        auto& b = sim.tracks[0].getActiveBuffer();
        CHECK (sim.clock.masterLength == 6400);
        CHECK (std::abs (b.getSample (0, 0) - 0.0f) < 1e-3f);
        CHECK (std::abs (b.getSample (0, 6399) - 6399.0f) < 1e-3f);
    }

    // 9) Grabación demasiado corta se descarta
    {
        Sim sim (1, 100000);
        sim.send (0, LoopCmd::StartRecord);
        sim.run (2, [] (int, int64_t) { return 1.0f; });
        sim.send (0, LoopCmd::FinishRecord);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (sim.tracks[0].state.load() == LoopState::Empty);
        CHECK (sim.clock.masterLength == 0);
    }

    // 10) Largo forzado: maestro cerrado antes de tiempo queda con el largo pedido
    {
        Sim sim (2, 100000);
        sim.send (0, LoopCmd::StartRecord);
        sim.run (90, [] (int, int64_t) { return 1.0f; });
        sim.tracks[0].forcedLength = 6400;
        sim.send (0, LoopCmd::FinishRecord);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (sim.clock.masterLength == 6400);
        // pista 2 forzada a 3 ciclos
        sim.send (1, LoopCmd::StartRecord);
        sim.run (20, [] (int, int64_t) { return 1.0f; });
        sim.tracks[1].forcedLength = 3 * 6400;
        sim.send (1, LoopCmd::FinishRecord);
        sim.run (1, [] (int, int64_t) { return 0.0f; });
        CHECK (sim.tracks[1].getLength() == 3 * 6400);
    }

    if (failures == 0) std::printf ("OK: todos los tests del looper pasaron\n");
    return failures == 0 ? 0 : 1;
}
