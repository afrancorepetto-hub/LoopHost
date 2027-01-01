#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include "LoopTrack.h"
#include <array>
#include <deque>
#include <functional>
#include <vector>

//==============================================================================
// Acciones que se pueden disparar desde teclado, pedal MIDI o botones.
enum class Action : int
{
    RecPlay = 0,   // grabar -> reproducir -> overdub -> reproducir...
    StopPlay,      // parar / reanudar la pista seleccionada
    Undo,          // deshacer / rehacer
    Clear,         // borrar la pista seleccionada
    NextTrack,
    PrevTrack,
    Track1, Track2, Track3, Track4,
    StopAll,       // parar todo / reanudar todo
    MuteSelected,
    ToggleMetronome,
    TapTempo,
    // Van al final y no junto a Track4: los pedales se guardan por número.
    Track5, Track6, Track7, Track8, Track9, Track10,
    Track11, Track12, Track13, Track14, Track15, Track16,
    NumActions
};

juce::String getActionName (Action a);

// "Seleccionar pista N" <-> número de pista (0..15). -1 si la acción es otra.
int trackForAction (Action a);
Action actionForTrack (int track);

// Asignación MIDI de un pedal, empaquetada en un int para leerla sin locks.
struct MidiBinding
{
    enum Type { None = 0, CC = 1, Note = 2, ProgramChange = 3 };
    int type = None, channel = 0, number = 0;

    int pack() const { return (type << 16) | (channel << 8) | number; }
    static MidiBinding unpack (int v) { return { (v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff }; }
    juce::String describe() const;
};

//==============================================================================
// Ubicación de un plugin:
//   track = 0..15, slot = -1 (instrumento) o 0..3 (efectos de la pista)
//   track = globalRig, slot = 0..N-1 (rig de guitarra compartido)
class LooperEngine : public juce::AudioIODeviceCallback,
                     public juce::MidiInputCallback,
                     public juce::ChangeBroadcaster,
                     private juce::Timer
{
public:
    static constexpr int maxTracks = 16;
    static constexpr int defaultTracks = 4;
    static constexpr int numFxSlots = 4;
    static constexpr int instrumentSlot = -1;
    static constexpr int globalRig = -1;
    static constexpr int maxGlobalSlots = 32;
    static constexpr double maxLoopSeconds = 60.0;

    enum InputMode { In1 = 0, In2, InStereo, Midi };
    enum ClickMode { ClickCountInOnly = 0, ClickWhileRecording, ClickAlways };

    LooperEngine();
    ~LooperEngine() override;

    void initialise (juce::PropertiesFile& props);
    void shutdown();

    juce::AudioDeviceManager deviceManager;
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownPlugins;

    //==========================================================================
    // Hilo de mensajes
    void triggerAction (Action a);
    void selectTrack (int t);
    int getSelectedTrack() const { return selected.load(); }

    // Cantidad de pistas (1..maxTracks). Se agregan y se quitan al final.
    int getNumTracks() const { return trackCount.load(); }
    bool setNumTracks (int n);             // false si no alcanza la memoria
    bool isTrackInUse (int track) const;   // tiene un loop, una cuenta en curso o plugins

    // Plugins. En el rig global, slot == getGlobalSize() agrega al final.
    bool loadPlugin (int track, int slot, const juce::PluginDescription& desc, juce::String& error);
    void removePlugin (int track, int slot);
    juce::AudioPluginInstance* getPlugin (int track, int slot);
    juce::String getPluginName (int track, int slot);
    bool isBypassed (int track, int slot) const;
    void setBypassed (int track, int slot, bool b);
    int getGlobalSize() const { return (int) globalChain.size(); }
    void moveGlobalPlugin (int from, int to);

    void setInputMode (int track, int mode);
    int getInputMode (int track) const { return tracks[(size_t) track].inputMode.load(); }
    void setUseGlobal (int track, bool b) { tracks[(size_t) track].useGlobal.store (b); }
    bool getUseGlobal (int track) const { return tracks[(size_t) track].useGlobal.load(); }
    void setVolume (int track, float v) { tracks[(size_t) track].volume.store (v); }
    float getVolume (int track) const { return tracks[(size_t) track].volume.load(); }
    void setMuted (int track, bool m) { tracks[(size_t) track].muted.store (m); }
    bool isMuted (int track) const { return tracks[(size_t) track].muted.load(); }

    LoopTrack& getLoop (int track) { return tracks[(size_t) track].loop; }
    bool anyLoopRecorded() const;
    void clearAllLoops();
    double getMasterProgress() const { return masterProgress.load(); }
    double getMasterSeconds() const { return masterSeconds.load(); }

    std::atomic<float> masterVolume { 0.8f };
    std::atomic<float> extraLatencyMs { 0.0f };
    std::atomic<float> inputLevel { 0.0f }, outputLevel { 0.0f };
    std::atomic<bool> midiToEffects { true };

    // Tempo y metrónomo (se guardan en el proyecto)
    std::atomic<bool> tempoEnabled { false };
    std::atomic<double> bpm { 120.0 };
    std::atomic<int> beatsPerBar { 4 };
    std::atomic<int> countInBeats { 4 };
    std::atomic<int> fixedBars { 0 };          // 0 = cerrar a mano
    std::atomic<int> clickMode { ClickWhileRecording };
    std::atomic<float> clickVolume { 0.5f };
    void tapTempo();                           // hilo de mensajes
    bool isTempoLocked() const { return anyLoopRecorded() || anyArmed(); }

    // Estado para la interfaz
    int getArmedBeatsLeft (int track) const { return armedBeatsLeft[(size_t) track].load(); }   // -1 = no está en cuenta
    bool isClosing (int track) const { return closing[(size_t) track].load(); }
    bool anyArmed() const;
    int getCurrentBeat() const { return uiBeat.load(); }      // 0.. beatsPerBar-1, -1 sin grilla
    int getCurrentBar() const { return uiBar.load(); }
    int getLoopBars() const { return uiLoopBars.load(); }     // compases del loop maestro (0 = sin tempo)
    int getAutoLatencySamples() const { return deviceInLatency + deviceOutLatency; }
    double getSampleRate() const { return sampleRate; }

    // MIDI learn
    void startLearning (Action a) { learning.store ((int) a); }
    void cancelLearning() { learning.store (-1); }
    int getLearningAction() const { return learning.load(); }
    MidiBinding getBinding (Action a) const { return MidiBinding::unpack (bindings[(size_t) a].load()); }
    void setBinding (Action a, MidiBinding b) { bindings[(size_t) a].store (b.pack()); }
    std::atomic<bool> ccToggleMode { false };
    std::function<void()> onLearned;     // hilo de mensajes
    std::function<void (juce::String)> onMidiActivity;

    // Proyectos y persistencia
    std::unique_ptr<juce::XmlElement> createStateXml();
    void restoreStateXml (const juce::XmlElement& xml, juce::StringArray* failedPlugins = nullptr);
    void resetSetup();                    // quita todos los plugins y vuelve a valores por defecto
    bool saveProject (const juce::File& f, juce::String& error);
    bool loadProject (const juce::File& f, juce::String& error, juce::StringArray& failedPlugins);
    void saveSettings();

    //==========================================================================
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn,
                                           float* const* out, int numOut, int numSamples,
                                           const juce::AudioIODeviceCallbackContext&) override;
    void audioDeviceAboutToStart (juce::AudioIODevice*) override;
    void audioDeviceStopped() override;
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;

    // Para tests sin placa de audio
    void prepareOffline (double sr, int block) { prepareInternal (sr, block, 0, 0); }

private:
    struct PluginSlot
    {
        std::unique_ptr<juce::AudioPluginInstance> plugin;
        juce::PluginDescription description;   // con la que se cargó
        std::atomic<bool> bypass { false };
    };

    struct Track
    {
        LoopTrack loop;
        juce::SpinLock chainLock;
        PluginSlot instrument;
        std::array<PluginSlot, numFxSlots> fx;
        std::atomic<int> inputMode { In1 };
        std::atomic<bool> useGlobal { true };
        std::atomic<float> volume { 0.8f };
        std::atomic<bool> muted { false };
        std::atomic<bool> needsNotesOff { false };
        juce::AudioBuffer<float> live;
    };

    struct LoopPlayHead : juce::AudioPlayHead
    {
        PositionInfo info;
        juce::Optional<PositionInfo> getPosition() const override { return info; }
    };

    void allocateLoop (int i);
    void dropTrack (int i);
    static void resetTrack (Track& t);
    void prepareInternal (double sr, int block, int inLat, int outLat);
    void handleTrackCommand (int i, int cmd);
    void armOrStart (int i);
    void startRecordingNow (int i);
    void requestFinish (int i, bool thenStop);
    void finishNow (int i, bool thenStop, int64_t forced, int bars);
    void processScheduled();
    void cancelArm (int i);
    bool anyArmedAudio() const;
    double beatLength() const;           // en muestras (audio)
    int64_t nextEventIn (int n) const;   // muestras hasta el próximo evento agendado
    void renderMetronome (int n);
    void updatePlayHead();
    void computeComps (int i, int& compMaster, int& compFull);
    PluginSlot* findSlot (int track, int slot);
    const PluginSlot* findSlot (int track, int slot) const;
    juce::SpinLock& lockFor (int track) { return track == globalRig ? globalLock : tracks[(size_t) track].chainLock; }
    void prepareSlotPlugin (juce::AudioPluginInstance& p);
    void processChunk (const float* const* in, int numIn, int startSample, int n, juce::MidiBuffer& midi);
    void runPlugin (juce::AudioPluginInstance& p, juce::AudioBuffer<float>& io, juce::MidiBuffer& midi, int n);
    void runEffect (juce::AudioPluginInstance& p, juce::AudioBuffer<float>& io, const juce::MidiBuffer* midi, int n);
    bool sendCommand (int track, int cmd);
    bool anyPending() const;
    void doAction (Action a);
    void timerCallback() override;
    void loadBindings();
    void saveBindings();
    void restoreSlot (int track, int slot, const juce::XmlElement& sx, juce::StringArray* failed);
    void writeSlot (juce::XmlElement& parent, PluginSlot& s, int index);

    // Las pistas de trackCount en adelante están apagadas: vacías, sin plugins
    // y sin buffers de loop reservados. El audio no las procesa.
    std::array<Track, maxTracks> tracks;
    std::atomic<int> trackCount { defaultTracks };
    juce::SpinLock layoutLock;   // cambia trackCount; el audio lo toma durante todo el bloque
    std::vector<std::unique_ptr<PluginSlot>> globalChain;
    juce::SpinLock globalLock;
    LoopClock clock;
    std::atomic<int> selected { 0 };
    std::atomic<double> masterProgress { 0.0 }, masterSeconds { 0.0 };

    double sampleRate = 48000.0;
    int blockSize = 512;
    int maxBlock = 0;
    int allocatedRate = 0;
    int deviceInLatency = 0, deviceOutLatency = 0;
    int lastRigLatency = 0;   // solo hilo de audio

    // Grilla de tempo y eventos agendados (solo hilo de audio)
    int64_t globalSamples = 0;
    int64_t gridOrigin = 0;          // muestra global donde empieza el compás 1 del loop
    bool gridValid = false;
    int masterBars = 0, masterBeatsPerBar = 4;
    std::array<int64_t, maxTracks> armedStart {}, finishAt {}, autoFinishAt {};
    std::array<int64_t, maxTracks> pendingForced {};
    std::array<bool, maxTracks> finishThenStop {}, finishIsMaster {};
    std::array<int, maxTracks> pendingMasterBars {};
    int64_t lastBeatIndex = 0;
    bool lastBeatValid = false;
    int clickRemaining = 0;
    double clickPhase = 0.0, clickFreq = 1000.0;
    float clickGain = 0.0f;
    LoopPlayHead playHead;

    std::array<std::atomic<int>, maxTracks> armedBeatsLeft {};
    std::array<std::atomic<bool>, maxTracks> closing {};
    std::atomic<int> uiBeat { -1 }, uiBar { -1 }, uiLoopBars { 0 };
    std::deque<double> taps;

    juce::AudioBuffer<float> liveIn, rigBuf, mix, scratch;
    juce::MidiBuffer incomingMidi, incomingChunk, instMidi, fxMidi;
    juce::MidiMessageCollector midiCollector;
    std::atomic<bool> midiReady { false };

    std::array<std::atomic<int>, (size_t) Action::NumActions> bindings {};
    std::atomic<int> learning { -1 };

    std::deque<std::pair<Action, juce::uint32>> deferred;
    juce::PropertiesFile* properties = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LooperEngine)
};
