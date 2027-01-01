#include "LooperEngine.h"
// Test de integracion: el motor real con dos plugins VST3 de prueba
// (TestSine: sinte; TestGain: ganancia que responde a CC7).
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>
using namespace juce;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf ("FALLA %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static PluginDescription findPlugin (const String& path)
{
    VST3PluginFormat fmt; OwnedArray<PluginDescription> d;
    fmt.findAllTypesForFile (d, path);
    if (d.isEmpty()) { std::printf ("no encuentro %s\n", path.toRawUTF8()); std::exit (2); }
    return *d[0];
}

struct Runner {
    LooperEngine& e; static constexpr int B = 256;
    AudioBuffer<float> in { 2, B }, out { 2, B }; float lastPeak = 0;
    float run (int blocks, float inputValue = 0.0f) {
        float peak = 0;
        for (int b = 0; b < blocks; ++b) {
            for (int c = 0; c < 2; ++c) for (int i = 0; i < B; ++i) in.setSample (c, i, inputValue);
            e.audioDeviceIOCallbackWithContext (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, B, {});
            peak = jmax (peak, out.getMagnitude (0, B));
        }
        MessageManager::getInstance()->runDispatchLoopUntil (5);
        return lastPeak = peak;
    }
};

int main (int argc, char** argv)
{
    ScopedJuceInitialiser_GUI init;
    // Uso: EngineTest <carpeta de build>  (donde estan TestSine_artefacts y TestGain_artefacts)
    if (argc < 2) { std::printf ("Uso: EngineTest <carpeta de build>\n"); return 2; }
    const String dir = File::getCurrentWorkingDirectory().getChildFile (argv[1]).getFullPathName();
    auto sine = findPlugin (dir + "/TestSine_artefacts/Release/VST3/TestSine.vst3");
    auto gain = findPlugin (dir + "/TestGain_artefacts/Release/VST3/TestGain.vst3");
    CHECK (sine.isInstrument); CHECK (! gain.isInstrument);

    std::unique_ptr<XmlElement> saved;
    {
        LooperEngine e;
        e.prepareOffline (48000, 256);
        String err;
        CHECK (e.loadPlugin (0, LooperEngine::instrumentSlot, sine, err));
        CHECK (e.loadPlugin (0, 0, gain, err));
        CHECK (e.loadPlugin (1, 0, gain, err));
        e.setInputMode (0, LooperEngine::Midi);
        e.setVolume (0, 1.0f); e.setVolume (1, 1.0f); e.masterVolume = 1.0f;
        Runner r { e };
        r.run (2);

        // Nota en vivo: sinte 0.25 * ganancia 0.5 = 0.125
        auto ts = Time::getMillisecondCounterHiRes() * 0.001;
        e.handleIncomingMidiMessage (nullptr, MidiMessage::noteOn (1, 60, (uint8) 100).withTimeStamp (ts));
        float p = r.run (20);
        std::printf ("pico en vivo: %.3f\n", p);
        CHECK (std::abs (p - 0.125f) < 0.01f);
        e.handleIncomingMidiMessage (nullptr, MidiMessage::noteOff (1, 60).withTimeStamp (Time::getMillisecondCounterHiRes() * 0.001));
        CHECK (r.run (5) >= 0.0f);
        CHECK (r.run (5) < 0.001f);

        // Grabar loop maestro: rec, nota 40 bloques, silencio 60 bloques, cerrar
        e.triggerAction (Action::RecPlay); r.run (1);
        CHECK (e.getLoop (0).state.load() == LoopState::Recording);
        e.handleIncomingMidiMessage (nullptr, MidiMessage::noteOn (1, 64, (uint8) 100).withTimeStamp (Time::getMillisecondCounterHiRes() * 0.001));
        r.run (40);
        e.handleIncomingMidiMessage (nullptr, MidiMessage::noteOff (1, 64).withTimeStamp (Time::getMillisecondCounterHiRes() * 0.001));
        r.run (60);
        e.triggerAction (Action::RecPlay); r.run (1);
        CHECK (e.getLoop (0).state.load() == LoopState::Playing);
        std::printf ("loop maestro: %.3f s\n", e.getMasterSeconds());
        CHECK (e.getMasterSeconds() > 0.5 && e.getMasterSeconds() < 0.56);
        // Sin tocar nada, el loop reproduce la nota grabada
        p = r.run (101);
        std::printf ("pico reproduciendo loop: %.3f\n", p);
        CHECK (std::abs (p - 0.125f) < 0.01f);

        // Pista 2 con guitarra (entrada 1) por la ganancia: grabar dos ciclos aprox
        e.triggerAction (Action::Track2); r.run (1);
        CHECK (e.getSelectedTrack() == 1);
        e.triggerAction (Action::RecPlay); r.run (1);
        r.run (150, 0.2f);
        e.triggerAction (Action::RecPlay); r.run (1);
        CHECK (e.isClosing (1));                      // espera al final del ciclo 2
        r.run (60, 0.2f);
        CHECK (e.getLoop (1).state.load() == LoopState::Playing);
        CHECK (e.getLoop (1).cycles.load() == 2);

        // Pedal MIDI: CC 20 -> Parar/Reanudar
        e.setBinding (Action::StopPlay, { MidiBinding::CC, 1, 20 });
        e.handleIncomingMidiMessage (nullptr, MidiMessage::controllerEvent (1, 20, 127));
        r.run (1); r.run (1);
        CHECK (e.getLoop (1).state.load() == LoopState::Stopped);
        e.handleIncomingMidiMessage (nullptr, MidiMessage::controllerEvent (1, 20, 0));  // soltar: no hace nada
        r.run (1); r.run (1);
        CHECK (e.getLoop (1).state.load() == LoopState::Stopped);
        e.handleIncomingMidiMessage (nullptr, MidiMessage::controllerEvent (1, 20, 127));
        r.run (1); r.run (1);
        CHECK (e.getLoop (1).state.load() == LoopState::Playing);

        // MIDI learn
        e.startLearning (Action::Undo);
        e.handleIncomingMidiMessage (nullptr, MidiMessage::programChange (2, 5));
        r.run (1);
        CHECK (e.getBinding (Action::Undo).type == MidiBinding::ProgramChange);
        CHECK (e.getBinding (Action::Undo).number == 5);
        e.handleIncomingMidiMessage (nullptr, MidiMessage::programChange (2, 5));
        r.run (1); r.run (1);
        CHECK (e.getLoop (1).state.load() == LoopState::Empty);   // deshizo la grabación de la pista 2

        // Estado del plugin
        if (auto* g = e.getPlugin (0, 0)) g->getParameters()[0]->setValueNotifyingHost (0.25f);
        r.run (1);   // VST3: el cambio de parámetro llega al plugin en el próximo bloque
        saved = e.createStateXml();
        e.shutdown();
    }
    {
        LooperEngine e2;
        e2.prepareOffline (48000, 256);
        e2.restoreStateXml (*saved);
        CHECK (e2.getPluginName (0, LooperEngine::instrumentSlot) == "TestSine");
        CHECK (e2.getPluginName (0, 0) == "TestGain");
        CHECK (e2.getInputMode (0) == LooperEngine::Midi);
        auto* g = e2.getPlugin (0, 0);

        CHECK (g != nullptr && std::abs (g->getParameters()[0]->getValue() - 0.25f) < 0.01f);
    }

    // ===== Rig global, MIDI a efectos y proyectos =====
    {
        const int G = LooperEngine::globalRig;
        LooperEngine e;
        e.prepareOffline (48000, 256);
        e.setVolume (0, 1.0f); e.masterVolume = 1.0f;
        String err;
        CHECK (e.loadPlugin (G, 0, gain, err));
        CHECK (e.loadPlugin (G, e.getGlobalSize(), gain, err));
        CHECK (e.getGlobalSize() == 2);
        Runner r { e };
        float p = r.run (10, 0.2f);
        std::printf ("rig 2 ganancias: %.3f\n", p);
        CHECK (std::abs (p - 0.05f) < 0.002f);           // 0.2 * 0.5 * 0.5

        e.setUseGlobal (0, false);
        p = r.run (10, 0.2f);
        CHECK (std::abs (p - 0.2f) < 0.002f);            // sin rig
        e.setUseGlobal (0, true);

        e.setBypassed (G, 1, true);
        p = r.run (10, 0.2f);
        CHECK (std::abs (p - 0.1f) < 0.002f);            // un bypass
        e.setBypassed (G, 1, false);

        auto* first = e.getPlugin (G, 0);
        auto* second = e.getPlugin (G, 1);
        e.moveGlobalPlugin (0, 1);
        CHECK (e.getPlugin (G, 0) == second && e.getPlugin (G, 1) == first);

        // MIDI CC7=127 a los efectos -> ganancias en 1
        e.handleIncomingMidiMessage (nullptr, MidiMessage::controllerEvent (1, 7, 127).withTimeStamp (Time::getMillisecondCounterHiRes() * 0.001));
        r.run (2, 0.2f);
        p = r.run (5, 0.2f);
        std::printf ("rig tras CC7: %.3f\n", p);
        CHECK (std::abs (p - 0.2f) < 0.002f);

        // Con MIDI a efectos apagado no cambia
        e.midiToEffects = false;
        e.handleIncomingMidiMessage (nullptr, MidiMessage::controllerEvent (1, 7, 0).withTimeStamp (Time::getMillisecondCounterHiRes() * 0.001));
        r.run (2, 0.2f);
        CHECK (std::abs (r.run (5, 0.2f) - 0.2f) < 0.002f);
        e.midiToEffects = true;

        // Pista 2 con efecto propio y entrada MIDI; ajustar un parámetro
        CHECK (e.loadPlugin (1, 2, gain, err));
        e.setInputMode (2, LooperEngine::Midi);
        CHECK (e.loadPlugin (2, LooperEngine::instrumentSlot, sine, err));
        e.getPlugin (G, 0)->getParameters()[0]->setValueNotifyingHost (0.3f);
        e.setVolume (3, 0.4f);

        // Grabar algo, guardar proyecto, abrirlo en otro motor
        e.triggerAction (Action::RecPlay); r.run (1);
        r.run (50, 0.2f);
        e.triggerAction (Action::RecPlay); r.run (1);
        CHECK (e.anyLoopRecorded());

        File pf (File::getSpecialLocation (File::tempDirectory).getChildFile ("loophost-test.loophost"));
        CHECK (e.saveProject (pf, err));

        LooperEngine e2;
        e2.prepareOffline (48000, 256);
        StringArray failed;
        CHECK (e2.loadProject (pf, err, failed));
        CHECK (failed.isEmpty());
        CHECK (e2.getGlobalSize() == 2);
        CHECK (std::abs (e2.getPlugin (G, 0)->getParameters()[0]->getValue() - 0.3f) < 0.01f);
        CHECK (e2.getPluginName (1, 2) == "TestGain");
        CHECK (e2.getPluginName (2, LooperEngine::instrumentSlot) == "TestSine");
        CHECK (e2.getInputMode (2) == LooperEngine::Midi);
        CHECK (std::abs (e2.getVolume (3) - 0.4f) < 0.001f);

        // Abrir el proyecto en el motor original reemplaza todo y borra los loops
        CHECK (e.loadProject (pf, err, failed));
        r.run (2);
        CHECK (! e.anyLoopRecorded());
        CHECK (e.getGlobalSize() == 2);

        // Proyecto nuevo: sin plugins
        e.resetSetup();
        CHECK (e.getGlobalSize() == 0);
        CHECK (e.getPlugin (1, 2) == nullptr);
        CHECK (e.getInputMode (2) == LooperEngine::In1);

        // Archivo inválido
        File bad (File::getSpecialLocation (File::tempDirectory).getChildFile ("loophost-malo.loophost")); bad.replaceWithText ("hola");
        CHECK (! e.loadProject (bad, err, failed));
    }

    // ===== Metrónomo, cuenta previa y compases =====
    {
        LooperEngine e;
        e.prepareOffline (48000, 256);   // 120 bpm -> pulso 24000, compás 96000
        e.setVolume (0, 1.0f); e.setVolume (1, 1.0f); e.masterVolume = 1.0f;
        e.tempoEnabled = true; e.bpm = 120.0; e.beatsPerBar = 4; e.countInBeats = 4;
        e.clickMode = LooperEngine::ClickCountInOnly; e.clickVolume = 0.5f;
        constexpr int B = 256;
        AudioBuffer<float> in (2, B), out (2, B);
        std::vector<float> cap;
        auto step = [&] (int blocks, float v, bool capture = false)
        {
            for (int b = 0; b < blocks; ++b)
            {
                for (int c = 0; c < 2; ++c) for (int i = 0; i < B; ++i) in.setSample (c, i, v);
                e.audioDeviceIOCallbackWithContext (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, B, {});
                if (capture) for (int i = 0; i < B; ++i) cap.push_back (out.getSample (0, i));
            }
            MessageManager::getInstance()->runDispatchLoopUntil (2);
        };
        auto onsets = [&]
        {
            int count = 0, silent = 100000;
            for (auto x : cap) { if (std::abs (x) > 0.01f) { if (silent > 2000) ++count; silent = 0; } else ++silent; }
            return count;
        };

        e.triggerAction (Action::RecPlay);
        step (1, 0.0f, true);
        CHECK (e.getLoop (0).state.load() == LoopState::Empty);
        // La cuenta que se muestra: 4, 3, 2, 1 (un número por tiempo)
        std::vector<int> shown { e.getArmedBeatsLeft (0) };
        for (int b = 0; b < 374; ++b)
        {
            step (1, 0.0f, true);
            if (e.getArmedBeatsLeft (0) != shown.back()) shown.push_back (e.getArmedBeatsLeft (0));
        }
        std::printf ("cuenta mostrada:");
        for (auto v : shown) std::printf (" %d", v);
        std::printf ("\n");
        CHECK ((shown == std::vector<int> { 4, 3, 2, 1 }));
        CHECK (e.isTempoLocked());
                                                  // 375 bloques = 96000 muestras: justo la cuenta
        CHECK (onsets() == 4);
        step (1, 0.0f);                           // la grabación arranca en la muestra 96000
        std::printf ("clicks en la cuenta: %d\n", onsets());
        CHECK (e.getLoop (0).state.load() == LoopState::Recording);
        CHECK (e.getArmedBeatsLeft (0) == -1);

        // Tocar 1.9 compases y cerrar: debe esperar al final del compás 2
        step (712, 0.2f);                          // ~182272 muestras
        e.triggerAction (Action::RecPlay);
        step (1, 0.2f);
        CHECK (e.isClosing (0));
        CHECK (e.getLoop (0).state.load() == LoopState::Recording);
        step (60, 0.2f);
        CHECK (e.getLoop (0).state.load() == LoopState::Playing);
        std::printf ("maestro: %.4f s\n", e.getMasterSeconds());
        CHECK (std::abs (e.getMasterSeconds() - 4.0) < 1e-9);   // 2 compases a 120 = 4 s exactos
        CHECK (e.getLoop (0).getLength() == 192000);

        // Pista 2: grabar en un momento cualquiera -> arranca en un compás
        e.triggerAction (Action::Track2); step (1, 0.0f);
        step (37, 0.0f);
        e.triggerAction (Action::RecPlay); step (1, 0.0f);
        CHECK (e.getArmedBeatsLeft (1) >= 0);
        int guard = 0;
        while (e.getLoop (1).state.load() != LoopState::Recording && guard++ < 2000) step (1, 0.3f);
        step (400, 0.3f);
        e.triggerAction (Action::RecPlay);
        guard = 0;
        while (e.getLoop (1).state.load() != LoopState::Playing && guard++ < 3000) step (1, 0.3f);
        auto& buf = e.getLoop (1).getActiveBuffer();
        int64_t firstNz = -1;
        for (int i = 0; i < (int) e.getLoop (1).getLength(); ++i)
            if (buf.getSample (0, i) != 0.0f) { firstNz = i; break; }
        std::printf ("pista 2: largo %lld, empieza en muestra %lld\n", (long long) e.getLoop (1).getLength(), (long long) firstNz);
        CHECK (firstNz >= 0 && firstNz % 96000 == 0);
        CHECK (e.getLoop (1).getLength() % 192000 == 0);

        // Tocar Grabar en el último compás del loop -> arranca en el compás 1
        e.triggerAction (Action::Track3); step (1, 0.0f);
        guard = 0;
        while (! (e.getMasterProgress() > 0.6 && e.getMasterProgress() < 0.9) && guard++ < 3000) step (1, 0.0f);
        e.triggerAction (Action::RecPlay); step (1, 0.5f);
        CHECK (e.getArmedBeatsLeft (2) >= 1 && e.getArmedBeatsLeft (2) <= 4);
        guard = 0;
        while (e.getLoop (2).state.load() != LoopState::Recording && guard++ < 3000) step (1, 0.5f);
        std::printf ("pista 3 arranco con el loop en %.4f\n", e.getMasterProgress());
        CHECK (e.getMasterProgress() < 0.01);      // arrancó al inicio del loop
        step (300, 0.5f);
        e.triggerAction (Action::RecPlay);
        guard = 0;
        while (e.getLoop (2).state.load() != LoopState::Playing && guard++ < 3000) step (1, 0.5f);
        {
            auto& b3 = e.getLoop (2).getActiveBuffer();
            CHECK (b3.getSample (0, 0) != 0.0f);   // el primer compás quedó grabado
            CHECK (e.getLoop (2).getLength() == 192000);
        }
        e.triggerAction (Action::Clear); step (2, 0.0f);

        // Cancelar una cuenta con un segundo toque
        e.triggerAction (Action::Track3); step (1, 0.0f);
        e.triggerAction (Action::RecPlay); step (1, 0.0f);
        CHECK (e.getArmedBeatsLeft (2) >= 0);
        e.triggerAction (Action::RecPlay); step (2, 0.0f);
        CHECK (e.getArmedBeatsLeft (2) == -1);
        CHECK (e.getLoop (2).state.load() == LoopState::Empty);

        // Borrar todo -> la grilla se libera y se puede cambiar el tempo
        e.clearAllLoops(); step (3, 0.0f);
        CHECK (! e.isTempoLocked());

        // Largo fijo: 1 compás, se cierra solo
        e.fixedBars = 1; e.countInBeats = 2; e.bpm = 100.0;   // pulso 28800, compás 115200
        e.triggerAction (Action::Track1); step (1, 0.0f);
        e.triggerAction (Action::RecPlay); step (1, 0.0f);
        guard = 0;
        while (e.getLoop (0).state.load() != LoopState::Playing && guard++ < 3000) step (1, 0.2f);
        std::printf ("largo fijo: %lld muestras\n", (long long) e.getLoop (0).getLength());
        CHECK (e.getLoop (0).getLength() == 115200);

        // El proyecto guarda el tempo
        auto x = e.createStateXml();
        LooperEngine e3; e3.prepareOffline (48000, 256);
        e3.restoreStateXml (*x);
        CHECK (e3.tempoEnabled.load() && std::abs (e3.bpm.load() - 100.0) < 1e-9 && e3.fixedBars.load() == 1 && e3.countInBeats.load() == 2);
    }

    // ===== Hasta 16 pistas =====
    {
        LooperEngine e;
        e.prepareOffline (48000, 256);
        e.masterVolume = 1.0f;
        Runner r { e };
        String err;

        // Arranca con 4 y solo esas ocupan memoria
        CHECK (e.getNumTracks() == 4);
        CHECK (e.getLoop (3).getCapacity() == 60 * 48000);
        CHECK (e.getLoop (4).getCapacity() == 0);
        e.triggerAction (Action::Track5); r.run (1);
        CHECK (e.getSelectedTrack() == 0);            // la 5 no existe: no hace nada
        CHECK (! e.loadPlugin (4, 0, gain, err));

        // Loop maestro en la 1, y se suman pistas mientras suena
        e.triggerAction (Action::RecPlay); r.run (1);
        r.run (40, 0.1f);
        e.triggerAction (Action::RecPlay); r.run (1);
        const auto M = e.getLoop (0).getLength();
        CHECK (M > 0);
        CHECK (e.setNumTracks (16));
        CHECK (e.setNumTracks (99) && e.getNumTracks() == 16);
        r.run (1);
        CHECK (e.getLoop (0).state.load() == LoopState::Playing);
        CHECK (e.getLoop (0).getLength() == M);

        // Los pedales siguen numerados igual y los nuevos van al final
        CHECK ((int) Action::Track4 == 9 && (int) Action::TapTempo == 13 && (int) Action::Track5 == 14);
        for (int t = 0; t < 16; ++t)
        {
            CHECK (trackForAction (actionForTrack (t)) == t);
            CHECK (getActionName (actionForTrack (t)) == "Seleccionar pista " + String (t + 1));
        }
        CHECK (trackForAction (Action::StopAll) == -1);

        // Grabar las 16 a la vez: quedan alineadas y suenan sumadas
        e.setVolume (0, 1.0f);
        for (int t = 1; t < 16; ++t)
        {
            e.setVolume (t, 1.0f);
            e.triggerAction (actionForTrack (t)); r.run (1);
            CHECK (e.getSelectedTrack() == t);
            e.triggerAction (Action::RecPlay); r.run (1, 0.02f);
            r.run (50, 0.02f);
            e.triggerAction (Action::RecPlay); r.run (1, 0.02f);
            int guard = 0;
            while (e.getLoop (t).state.load() != LoopState::Playing && guard++ < 200) r.run (1, 0.02f);
            CHECK (e.getLoop (t).getLength() > 0 && e.getLoop (t).getLength() % M == 0);
        }
        float p = r.run (100);
        std::printf ("16 pistas sonando: %.3f\n", p);
        CHECK (std::abs (p - (0.1f + 15 * 0.02f)) < 0.005f);

        // Siguiente / anterior dan la vuelta en la 16
        e.triggerAction (Action::NextTrack); r.run (1);
        CHECK (e.getSelectedTrack() == 0);
        e.triggerAction (Action::PrevTrack); r.run (1);
        CHECK (e.getSelectedTrack() == 15);

        // El proyecto guarda la cantidad de pistas
        CHECK (e.loadPlugin (11, 1, gain, err));
        e.setVolume (15, 0.3f);
        auto x = e.createStateXml();
        LooperEngine e2;
        e2.restoreStateXml (*x);                      // como al abrir la app: antes del audio
        CHECK (e2.getNumTracks() == 16 && e2.getSelectedTrack() == 15);
        CHECK (e2.getPluginName (11, 1) == "TestGain");
        CHECK (std::abs (e2.getVolume (15) - 0.3f) < 0.001f);
        CHECK (e2.getLoop (15).getCapacity() == 0);
        e2.prepareOffline (44100, 256);
        CHECK (e2.getLoop (15).getCapacity() == 60 * 44100);

        // Quitar pistas: se van con su loop, sus plugins y su memoria
        CHECK (e.isTrackInUse (15));
        CHECK (e.setNumTracks (2)); r.run (1);
        CHECK (e.getSelectedTrack() == 1);
        CHECK (e.getLoop (15).getCapacity() == 0 && e.getLoop (2).getCapacity() == 0);
        CHECK (e.getPlugin (11, 1) == nullptr);
        p = r.run (100);
        CHECK (std::abs (p - 0.12f) < 0.005f);        // las que quedan siguen sonando

        // Si se vuelven a agregar, estan vacias y con los valores por defecto
        CHECK (e.setNumTracks (16)); r.run (1);
        CHECK (! e.isTrackInUse (11) && ! e.isTrackInUse (15));
        CHECK (std::abs (e.getVolume (15) - 0.8f) < 0.001f);

        // Quitar la pista que esta grabando el loop maestro libera el reloj
        e.clearAllLoops(); r.run (2);
        e.triggerAction (Action::Track16); r.run (1);
        e.triggerAction (Action::RecPlay); r.run (3);
        CHECK (e.getLoop (15).isRecordingMaster());
        CHECK (e.setNumTracks (4)); r.run (2);
        CHECK (! e.anyLoopRecorded() && e.getMasterSeconds() == 0.0);
        e.triggerAction (Action::RecPlay); r.run (30);
        CHECK (e.getLoop (3).isRecordingMaster());
        e.triggerAction (Action::RecPlay); r.run (1);
        CHECK (e.getLoop (3).state.load() == LoopState::Playing);
        e.clearAllLoops(); r.run (2);

        // Lo mismo con la que esta en la cuenta previa
        e.tempoEnabled = true;
        e.triggerAction (Action::RecPlay); r.run (1);
        CHECK (e.getArmedBeatsLeft (3) >= 0);
        CHECK (e.setNumTracks (3)); r.run (1);
        CHECK (! e.isTempoLocked());

        // Proyectos de antes: con 4 pistas, y los de version 1
        e.setNumTracks (16);
        auto old = parseXML (R"(<LoopHostProject version="2" selected="3" master="0.8">
            <TRACK volume="0.1"/><TRACK volume="0.2"/><TRACK volume="0.3"/><TRACK input="1" volume="0.4"/></LoopHostProject>)");
        File pf (File::getSpecialLocation (File::tempDirectory).getChildFile ("loophost-viejo.loophost"));
        StringArray failed;
        for (auto* tag : { "LoopHostProject", "LoopHostTracks" })
        {
            old->setTagName (tag);
            CHECK (old->writeTo (pf));
            CHECK (e.loadProject (pf, err, failed) && failed.isEmpty());
            CHECK (e.getNumTracks() == 4 && e.getSelectedTrack() == 3);
            CHECK (std::abs (e.getVolume (3) - 0.4f) < 0.001f && e.getInputMode (3) == LooperEngine::In2);
        }
    }

    // ===== Agregar y quitar pistas con el audio corriendo en otro hilo =====
    {
        LooperEngine e;
        e.prepareOffline (48000, 256);
        std::atomic<bool> stop { false };
        std::atomic<int> blocks { 0 };
        std::thread audio ([&]
        {
            AudioBuffer<float> in (2, 256), out (2, 256);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 256; ++i) in.setSample (c, i, 0.1f);
            while (! stop.load())
            {
                e.audioDeviceIOCallbackWithContext (in.getArrayOfReadPointers(), 2, out.getArrayOfWritePointers(), 2, 256, {});
                ++blocks;
                std::this_thread::sleep_for (std::chrono::microseconds (50));
            }
        });
        String err;
        for (int round = 0; round < 40; ++round)
        {
            e.setNumTracks (4 + round % 4);
            const int last = e.getNumTracks() - 1;
            e.triggerAction (actionForTrack (last));
            if (round % 5 == 0) e.loadPlugin (last, 0, gain, err);
            e.triggerAction (Action::RecPlay);
            MessageManager::getInstance()->runDispatchLoopUntil (10);
            e.setNumTracks (last);
            CHECK (e.getNumTracks() == last && e.getSelectedTrack() < last);
        }
        stop = true;
        audio.join();
        std::printf ("pistas con audio corriendo: %d bloques\n", blocks.load());
        CHECK (blocks.load() > 100);
    }
    std::printf (fails == 0 ? "OK: test del motor con plugins VST3 paso\n" : "HAY FALLAS\n");
    return fails ? 1 : 0;
}
