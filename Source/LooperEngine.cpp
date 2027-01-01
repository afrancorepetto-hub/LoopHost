#include "LooperEngine.h"

using namespace juce;

String getActionName (Action a)
{
    switch (a)
    {
        case Action::RecPlay:      return "Grabar / Overdub / Reproducir";
        case Action::StopPlay:     return "Parar / Reanudar pista";
        case Action::Undo:         return "Deshacer / Rehacer";
        case Action::Clear:        return "Borrar pista";
        case Action::NextTrack:    return "Pista siguiente";
        case Action::PrevTrack:    return "Pista anterior";
        case Action::StopAll:      return "Parar / Reanudar todo";
        case Action::MuteSelected: return "Mute pista seleccionada";
        case Action::ToggleMetronome: return "Metronomo on / off";
        case Action::TapTempo:     return "Tap tempo";
        case Action::Track1:  case Action::Track2:  case Action::Track3:  case Action::Track4:
        case Action::Track5:  case Action::Track6:  case Action::Track7:  case Action::Track8:
        case Action::Track9:  case Action::Track10: case Action::Track11: case Action::Track12:
        case Action::Track13: case Action::Track14: case Action::Track15: case Action::Track16:
            return "Seleccionar pista " + String (trackForAction (a) + 1);
        case Action::NumActions:   break;
    }
    return {};
}

int trackForAction (Action a)
{
    if (a >= Action::Track1 && a <= Action::Track4)
        return (int) a - (int) Action::Track1;
    if (a >= Action::Track5 && a <= Action::Track16)
        return 4 + (int) a - (int) Action::Track5;
    return -1;
}

Action actionForTrack (int track)
{
    return (Action) (track < 4 ? (int) Action::Track1 + track : (int) Action::Track5 + track - 4);
}

String MidiBinding::describe() const
{
    switch (type)
    {
        case CC:            return "CC " + String (number) + " (canal " + String (channel) + ")";
        case Note:          return "Nota " + MidiMessage::getMidiNoteName (number, true, true, 4) + " (canal " + String (channel) + ")";
        case ProgramChange: return "PC " + String (number) + " (canal " + String (channel) + ")";
        default: break;
    }
    return "-";
}

//==============================================================================
LooperEngine::LooperEngine()
{
    formatManager.addDefaultFormats();
    for (auto& b : bindings) b.store (0);
    globalChain.reserve (maxGlobalSlots);
    for (int i = 0; i < maxTracks; ++i)
    {
        armedStart[(size_t) i] = finishAt[(size_t) i] = autoFinishAt[(size_t) i] = -1;
        armedBeatsLeft[(size_t) i].store (-1);
        closing[(size_t) i].store (false);
    }
}

LooperEngine::~LooperEngine()
{
    shutdown();
}

void LooperEngine::initialise (PropertiesFile& props)
{
    properties = &props;

    if (auto xml = props.getXmlValue ("knownPlugins"))
        knownPlugins.recreateFromXml (*xml);

    loadBindings();
    extraLatencyMs.store ((float) props.getDoubleValue ("extraLatencyMs", 0.0));
    masterVolume.store ((float) props.getDoubleValue ("masterVolume", 0.8));
    midiToEffects.store (props.getBoolValue ("midiToEffects", true));

    auto deviceXml = props.getXmlValue ("audioDevice");
    deviceManager.initialise (2, 2, deviceXml.get(), true);

    // Sin configuración previa: habilitar todas las entradas MIDI (teclado, Chocolate...).
    if (deviceXml == nullptr)
        for (auto& d : MidiInput::getAvailableDevices())
            deviceManager.setMidiInputDeviceEnabled (d.identifier, true);

    deviceManager.addMidiInputDeviceCallback ({}, this);

    // Restaurar la última sesión antes de arrancar el audio.
    if (auto st = props.getXmlValue ("tracks"))
        restoreStateXml (*st);

    deviceManager.addAudioCallback (this);
}

void LooperEngine::shutdown()
{
    if (properties == nullptr)
        return;

    saveSettings();
    stopTimer();
    deviceManager.removeAudioCallback (this);
    deviceManager.removeMidiInputDeviceCallback ({}, this);
    deviceManager.closeAudioDevice();
    resetSetup();
    properties = nullptr;
}

void LooperEngine::saveSettings()
{
    if (properties == nullptr)
        return;

    if (auto xml = deviceManager.createStateXml())
        properties->setValue ("audioDevice", xml.get());
    if (auto xml = knownPlugins.createXml())
        properties->setValue ("knownPlugins", xml.get());
    if (auto xml = createStateXml())
        properties->setValue ("tracks", xml.get());

    properties->setValue ("extraLatencyMs", (double) extraLatencyMs.load());
    properties->setValue ("masterVolume", (double) masterVolume.load());
    properties->setValue ("midiToEffects", midiToEffects.load());
    saveBindings();
    properties->saveIfNeeded();
}

void LooperEngine::loadBindings()
{
    for (int i = 0; i < (int) Action::NumActions; ++i)
        bindings[(size_t) i].store (properties->getIntValue ("midi_" + String (i), 0));
    ccToggleMode.store (properties->getBoolValue ("ccToggleMode", false));
}

void LooperEngine::saveBindings()
{
    for (int i = 0; i < (int) Action::NumActions; ++i)
        properties->setValue ("midi_" + String (i), bindings[(size_t) i].load());
    properties->setValue ("ccToggleMode", ccToggleMode.load());
}

//==============================================================================
// Plugins
LooperEngine::PluginSlot* LooperEngine::findSlot (int track, int slot)
{
    if (track == globalRig)
        return isPositiveAndBelow (slot, (int) globalChain.size()) ? globalChain[(size_t) slot].get() : nullptr;

    if (! isPositiveAndBelow (track, getNumTracks()))
        return nullptr;

    auto& t = tracks[(size_t) track];
    if (slot == instrumentSlot) return &t.instrument;
    return isPositiveAndBelow (slot, numFxSlots) ? &t.fx[(size_t) slot] : nullptr;
}

const LooperEngine::PluginSlot* LooperEngine::findSlot (int track, int slot) const
{
    return const_cast<LooperEngine*> (this)->findSlot (track, slot);
}

void LooperEngine::prepareSlotPlugin (AudioPluginInstance& p)
{
    p.setPlayHead (&playHead);   // tempo y compás del loop para delays sincronizados
    p.enableAllBuses();
    p.setNonRealtime (false);
    p.prepareToPlay (sampleRate, jmax (blockSize, maxBlock));
}

bool LooperEngine::loadPlugin (int track, int slot, const PluginDescription& desc, String& error)
{
    const bool appendGlobal = track == globalRig && slot >= (int) globalChain.size();
    if (appendGlobal && (int) globalChain.size() >= maxGlobalSlots)
    {
        error = "El rig global admite hasta " + String (maxGlobalSlots) + " efectos.";
        return false;
    }
    if (! appendGlobal && findSlot (track, slot) == nullptr)
    {
        error = "Ranura invalida";
        return false;
    }

    auto inst = formatManager.createPluginInstance (desc, sampleRate, blockSize, error);
    if (inst == nullptr)
        return false;

    prepareSlotPlugin (*inst);

    std::unique_ptr<AudioPluginInstance> old;
    std::unique_ptr<PluginSlot> newSlot;
    if (appendGlobal)
        newSlot = std::make_unique<PluginSlot>();

    {
        const SpinLock::ScopedLockType l (lockFor (track));
        PluginSlot* s = nullptr;
        if (appendGlobal)
        {
            globalChain.push_back (std::move (newSlot));
            s = globalChain.back().get();
        }
        else
            s = findSlot (track, slot);

        old = std::move (s->plugin);
        s->plugin = std::move (inst);
        s->description = desc;
        s->bypass.store (false);
    }

    if (old != nullptr)
        old->releaseResources();

    sendChangeMessage();
    return true;
}

void LooperEngine::removePlugin (int track, int slot)
{
    std::unique_ptr<AudioPluginInstance> old;
    std::unique_ptr<PluginSlot> oldSlot;
    {
        const SpinLock::ScopedLockType l (lockFor (track));
        auto* s = findSlot (track, slot);
        if (s == nullptr)
            return;
        old = std::move (s->plugin);
        if (track == globalRig)
        {
            oldSlot = std::move (globalChain[(size_t) slot]);
            globalChain.erase (globalChain.begin() + slot);
        }
    }
    if (old != nullptr)
        old->releaseResources();
    sendChangeMessage();
}

void LooperEngine::moveGlobalPlugin (int from, int to)
{
    const int n = (int) globalChain.size();
    if (! isPositiveAndBelow (from, n) || ! isPositiveAndBelow (to, n) || from == to)
        return;
    {
        const SpinLock::ScopedLockType l (globalLock);
        auto item = std::move (globalChain[(size_t) from]);
        globalChain.erase (globalChain.begin() + from);
        globalChain.insert (globalChain.begin() + to, std::move (item));
    }
    sendChangeMessage();
}

AudioPluginInstance* LooperEngine::getPlugin (int track, int slot)
{
    auto* s = findSlot (track, slot);
    return s != nullptr ? s->plugin.get() : nullptr;
}

String LooperEngine::getPluginName (int track, int slot)
{
    if (auto* p = getPlugin (track, slot))
        return p->getName();
    return {};
}

bool LooperEngine::isBypassed (int track, int slot) const
{
    auto* s = findSlot (track, slot);
    return s != nullptr && s->bypass.load();
}

void LooperEngine::setBypassed (int track, int slot, bool b)
{
    if (auto* s = findSlot (track, slot))
        s->bypass.store (b);
    sendChangeMessage();
}

void LooperEngine::setInputMode (int track, int mode)
{
    tracks[(size_t) track].inputMode.store (mode);
    tracks[(size_t) track].needsNotesOff.store (true);
}

//==============================================================================
// Comandos y acciones (hilo de mensajes)
bool LooperEngine::anyPending() const
{
    for (auto& t : tracks)
        if (t.loop.pending.load() != LoopCmd::None)
            return true;
    return false;
}

bool LooperEngine::anyLoopRecorded() const
{
    for (auto& t : tracks)
        if (t.loop.state.load() != LoopState::Empty)
            return true;
    return false;
}

bool LooperEngine::anyArmed() const
{
    for (auto& a : armedBeatsLeft)
        if (a.load() >= 0)
            return true;
    return false;
}

bool LooperEngine::anyArmedAudio() const
{
    for (auto a : armedStart)
        if (a >= 0)
            return true;
    return false;
}

void LooperEngine::tapTempo()
{
    if (isTempoLocked())
        return;

    const double now = Time::getMillisecondCounterHiRes() * 0.001;
    if (! taps.empty() && now - taps.back() > 2.0)
        taps.clear();
    taps.push_back (now);
    while (taps.size() > 5)
        taps.pop_front();

    if (taps.size() >= 2)
    {
        const double avg = (taps.back() - taps.front()) / (double) (taps.size() - 1);
        bpm.store (jlimit (40.0, 240.0, std::round (60.0 / avg)));
        sendChangeMessage();
    }
}

void LooperEngine::clearAllLoops()
{
    for (int i = 0; i < maxTracks; ++i)
        if (tracks[(size_t) i].loop.state.load() != LoopState::Empty || getArmedBeatsLeft (i) >= 0)
            sendCommand (i, LoopCmd::Clear);
}

bool LooperEngine::sendCommand (int track, int cmd)
{
    auto& loop = tracks[(size_t) track].loop;
    if (loop.pending.load() != LoopCmd::None)
        return false;

    if (cmd == LoopCmd::StartRecord || cmd == LoopCmd::Clear)
        loop.prepareCleared();
    else if (cmd == LoopCmd::StartOverdub)
        loop.prepareCopy();

    loop.pending.store (cmd);
    return true;
}

void LooperEngine::triggerAction (Action a)
{
    // Si el hilo de audio todavía no tomó un comando anterior, se encola.
    if (anyPending() || ! deferred.empty())
    {
        deferred.emplace_back (a, Time::getMillisecondCounter());
        startTimer (3);
        return;
    }
    doAction (a);
}

void LooperEngine::timerCallback()
{
    const auto now = Time::getMillisecondCounter();

    while (! deferred.empty())
    {
        if (now - deferred.front().second > 1000)   // el audio no está corriendo
        {
            deferred.pop_front();
            continue;
        }
        if (anyPending())
            return;

        auto a = deferred.front().first;
        deferred.pop_front();
        doAction (a);
    }
    stopTimer();
}

void LooperEngine::doAction (Action a)
{
    const int sel = selected.load();
    auto& loop = tracks[(size_t) sel].loop;
    const auto st = loop.state.load();

    switch (a)
    {
        case Action::RecPlay:
            switch (st)
            {
                case LoopState::Empty:
                    // En cuenta previa: un segundo toque la cancela.
                    if (getArmedBeatsLeft (sel) >= 0)
                    {
                        sendCommand (sel, LoopCmd::CancelArm);
                        break;
                    }
                    // Si otra pista está grabando, se cierra primero.
                    for (int i = 0; i < maxTracks; ++i)
                        if (i != sel && tracks[(size_t) i].loop.state.load() == LoopState::Recording)
                            sendCommand (i, LoopCmd::FinishRecord);
                    sendCommand (sel, LoopCmd::StartRecord);
                    break;
                case LoopState::Recording:   sendCommand (sel, LoopCmd::FinishRecord); break;
                case LoopState::Playing:     sendCommand (sel, LoopCmd::StartOverdub); break;
                case LoopState::Overdubbing: sendCommand (sel, LoopCmd::FinishOverdub); break;
                case LoopState::Stopped:     sendCommand (sel, LoopCmd::Play); break;
            }
            break;

        case Action::StopPlay:
            switch (st)
            {
                case LoopState::Recording:   sendCommand (sel, LoopCmd::FinishRecordAndStop); break;
                case LoopState::Overdubbing: sendCommand (sel, LoopCmd::FinishOverdubAndStop); break;
                case LoopState::Playing:     sendCommand (sel, LoopCmd::Stop); break;
                case LoopState::Stopped:     sendCommand (sel, LoopCmd::Play); break;
                case LoopState::Empty:
                    if (getArmedBeatsLeft (sel) >= 0) sendCommand (sel, LoopCmd::CancelArm);
                    break;
            }
            break;

        case Action::Undo:
            if (loop.canToggle.load())
                sendCommand (sel, LoopCmd::Undo);
            break;

        case Action::Clear:
            sendCommand (sel, LoopCmd::Clear);
            break;

        case Action::NextTrack: selectTrack ((sel + 1) % getNumTracks()); break;
        case Action::PrevTrack: selectTrack ((sel + getNumTracks() - 1) % getNumTracks()); break;

        case Action::StopAll:
        {
            bool anyRunning = false;
            for (auto& t : tracks)
            {
                auto s = t.loop.state.load();
                anyRunning = anyRunning || s == LoopState::Playing || s == LoopState::Overdubbing || s == LoopState::Recording;
            }
            for (int i = 0; i < maxTracks; ++i)
            {
                auto s = tracks[(size_t) i].loop.state.load();
                if (anyRunning)
                {
                    if (s == LoopState::Playing)          sendCommand (i, LoopCmd::Stop);
                    else if (s == LoopState::Overdubbing) sendCommand (i, LoopCmd::FinishOverdubAndStop);
                    else if (s == LoopState::Recording)   sendCommand (i, LoopCmd::FinishRecordAndStop);
                }
                else if (s == LoopState::Stopped)
                {
                    sendCommand (i, LoopCmd::Play);
                }
            }
            break;
        }

        case Action::MuteSelected:
            setMuted (sel, ! isMuted (sel));
            break;

        case Action::ToggleMetronome:
            if (! isTempoLocked())
                tempoEnabled.store (! tempoEnabled.load());
            break;

        case Action::TapTempo:
            tapTempo();
            break;

        case Action::Track1:  case Action::Track2:  case Action::Track3:  case Action::Track4:
        case Action::Track5:  case Action::Track6:  case Action::Track7:  case Action::Track8:
        case Action::Track9:  case Action::Track10: case Action::Track11: case Action::Track12:
        case Action::Track13: case Action::Track14: case Action::Track15: case Action::Track16:
            // Elegir una pista que no existe no hace nada.
            if (const int t = trackForAction (a); isPositiveAndBelow (t, getNumTracks()))
                selectTrack (t);
            break;

        case Action::NumActions: break;
    }

    sendChangeMessage();
}

void LooperEngine::selectTrack (int t)
{
    t = jlimit (0, getNumTracks() - 1, t);
    const int prev = selected.load();
    if (t == prev)
        return;

    // Al cambiar de pista se cierra la grabación/overdub de la anterior.
    const auto st = tracks[(size_t) prev].loop.state.load();
    if (st == LoopState::Recording)   sendCommand (prev, LoopCmd::FinishRecord);
    if (st == LoopState::Overdubbing) sendCommand (prev, LoopCmd::FinishOverdub);

    tracks[(size_t) prev].needsNotesOff.store (true);
    selected.store (t);
    sendChangeMessage();
}

//==============================================================================
// Cantidad de pistas (hilo de mensajes)
bool LooperEngine::isTrackInUse (int i) const
{
    if (! isPositiveAndBelow (i, getNumTracks()))
        return false;

    auto& t = tracks[(size_t) i];
    bool used = t.loop.state.load() != LoopState::Empty || getArmedBeatsLeft (i) >= 0 || t.instrument.plugin != nullptr;
    for (auto& f : t.fx)
        used = used || f.plugin != nullptr;
    return used;
}

void LooperEngine::allocateLoop (int i)
{
    auto& loop = tracks[(size_t) i].loop;
    const int capacity = i < getNumTracks() ? (int) (maxLoopSeconds * allocatedRate) : 0;
    if (loop.getCapacity() != capacity)
        loop.allocate (capacity);
}

// Deja la pista vacía y sin nada agendado. Con layoutLock tomado: no reserva
// ni libera memoria, así el audio espera lo menos posible.
void LooperEngine::dropTrack (int i)
{
    auto& loop = tracks[(size_t) i].loop;
    cancelArm (i);
    finishAt[(size_t) i] = autoFinishAt[(size_t) i] = -1;
    closing[(size_t) i].store (false);
    loop.handleCommand (LoopCmd::Clear, clock, 0, 0);   // si era la maestra en grabación, libera el reloj
    loop.pending.store (LoopCmd::None);
}

bool LooperEngine::setNumTracks (int n)
{
    n = jlimit (1, maxTracks, n);
    const int old = getNumTracks();

    if (n > old)
    {
        // El audio todavía no mira estas pistas: se reserva la memoria con
        // tranquilidad y recién después se habilitan.
        const int capacity = (int) (maxLoopSeconds * allocatedRate);   // 0 si el audio no arrancó
        try
        {
            for (int i = old; i < n; ++i)
                tracks[(size_t) i].loop.allocate (capacity);
        }
        catch (const std::bad_alloc&)
        {
            for (int i = old; i < n; ++i)
                tracks[(size_t) i].loop.allocate (0);
            return false;
        }
        const SpinLock::ScopedLockType l (layoutLock);
        trackCount.store (n);
    }
    else if (n < old)
    {
        {
            const SpinLock::ScopedLockType l (layoutLock);
            for (int i = n; i < old; ++i)
                dropTrack (i);
            selected.store (jmin (selected.load(), n - 1));
            trackCount.store (n);
        }

        // Ya nadie las usa: se sacan los plugins y se devuelve la memoria.
        for (int i = n; i < old; ++i)
        {
            resetTrack (tracks[(size_t) i]);
            tracks[(size_t) i].loop.allocate (0);
        }
    }

    sendChangeMessage();
    return true;
}

//==============================================================================
// MIDI (hilo MIDI)
void LooperEngine::handleIncomingMidiMessage (MidiInput*, const MidiMessage& m)
{
    MidiBinding b;
    bool pressed = false;

    if (m.isController())
    {
        b = { MidiBinding::CC, m.getChannel(), m.getControllerNumber() };
        pressed = ccToggleMode.load() || m.getControllerValue() > 0;
    }
    else if (m.isNoteOn())          { b = { MidiBinding::Note, m.getChannel(), m.getNoteNumber() }; pressed = true; }
    else if (m.isNoteOff())         { b = { MidiBinding::Note, m.getChannel(), m.getNoteNumber() }; }
    else if (m.isProgramChange())   { b = { MidiBinding::ProgramChange, m.getChannel(), m.getProgramChangeNumber() }; pressed = true; }

    if (b.type != MidiBinding::None)
    {
        if (onMidiActivity)
        {
            auto text = b.describe() + (m.isController() ? " valor " + String (m.getControllerValue()) : String());
            MessageManager::callAsync ([this, text] { if (onMidiActivity) onMidiActivity (text); });
        }

        // Modo aprendizaje: el primer mensaje "presionado" queda asignado.
        const int learn = learning.load();
        if (learn >= 0 && pressed)
        {
            for (auto& x : bindings)
                if (x.load() == b.pack()) x.store (0);
            bindings[(size_t) learn].store (b.pack());
            learning.store (-1);
            MessageManager::callAsync ([this] { if (onLearned) onLearned(); });
            return;
        }

        // Los mensajes asignados al looper no siguen a los plugins.
        bool consumed = false;
        for (int i = 0; i < (int) Action::NumActions; ++i)
        {
            if (bindings[(size_t) i].load() == b.pack())
            {
                consumed = true;
                if (pressed)
                {
                    auto a = (Action) i;
                    MessageManager::callAsync ([this, a] { triggerAction (a); });
                }
            }
        }
        if (consumed)
            return;
    }

    if (midiReady.load())
        midiCollector.addMessageToQueue (m);
}

//==============================================================================
// Audio
void LooperEngine::audioDeviceAboutToStart (AudioIODevice* device)
{
    prepareInternal (device->getCurrentSampleRate(), device->getCurrentBufferSizeSamples(),
                     device->getInputLatencyInSamples(), device->getOutputLatencyInSamples());
}

void LooperEngine::prepareInternal (double sr, int block, int inLat, int outLat)
{
    sampleRate = sr;
    blockSize = block;
    maxBlock = jmax (blockSize, 2048);
    deviceInLatency = inLat;
    deviceOutLatency = outLat;

    liveIn.setSize (2, maxBlock);
    rigBuf.setSize (2, maxBlock);
    mix.setSize (2, maxBlock);
    scratch.setSize (64, maxBlock);
    incomingMidi.ensureSize (4096);
    instMidi.ensureSize (4096);
    fxMidi.ensureSize (4096);
    incomingChunk.ensureSize (4096);
    midiCollector.reset (sampleRate);
    midiReady.store (true);

    globalSamples = 0;
    gridValid = false;
    masterBars = 0;
    lastBeatValid = false;
    clickRemaining = 0;
    for (int i = 0; i < maxTracks; ++i)
    {
        armedStart[(size_t) i] = finishAt[(size_t) i] = autoFinishAt[(size_t) i] = -1;
        armedBeatsLeft[(size_t) i].store (-1);
        closing[(size_t) i].store (false);
    }

    // Los loops se reservan de nuevo solo si cambia la frecuencia de muestreo.
    clock.reset();
    allocatedRate = (int) sampleRate;

    for (int i = 0; i < maxTracks; ++i)
    {
        auto& t = tracks[(size_t) i];
        t.live.setSize (2, maxBlock);
        if (! t.loop.isEmptyAndIdle())
            t.loop.allocate (t.loop.getCapacity());  // el reloj se reinició: se vacían
        allocateLoop (i);

        const SpinLock::ScopedLockType l (t.chainLock);
        if (t.instrument.plugin) t.instrument.plugin->prepareToPlay (sampleRate, maxBlock);
        for (auto& f : t.fx)
            if (f.plugin) f.plugin->prepareToPlay (sampleRate, maxBlock);
    }

    {
        const SpinLock::ScopedLockType l (globalLock);
        for (auto& s : globalChain)
            if (s->plugin) s->plugin->prepareToPlay (sampleRate, maxBlock);
    }

    MessageManager::callAsync ([this] { sendChangeMessage(); });
}

void LooperEngine::audioDeviceStopped()
{
    for (auto& t : tracks)
    {
        const SpinLock::ScopedLockType l (t.chainLock);
        if (t.instrument.plugin) t.instrument.plugin->releaseResources();
        for (auto& f : t.fx)
            if (f.plugin) f.plugin->releaseResources();
    }
    const SpinLock::ScopedLockType l (globalLock);
    for (auto& s : globalChain)
        if (s->plugin) s->plugin->releaseResources();
}

void LooperEngine::runPlugin (AudioPluginInstance& p, AudioBuffer<float>& io, MidiBuffer& midi, int n)
{
    const int ins = p.getTotalNumInputChannels();
    const int outs = p.getTotalNumOutputChannels();
    const int nch = jmax (ins, outs, 2);
    if (nch > scratch.getNumChannels())
        return;

    AudioBuffer<float> buf (scratch.getArrayOfWritePointers(), nch, n);

    for (int ch = 0; ch < nch; ++ch)
    {
        if (ins == 1 && ch == 0)
        {
            buf.copyFrom (0, 0, io.getReadPointer (0), n, 0.5f);
            buf.addFrom (0, 0, io, 1, 0, n, 0.5f);
        }
        else if (ch < 2 && ch < ins)
            buf.copyFrom (ch, 0, io, ch, 0, n);
        else
            buf.clear (ch, 0, n);
    }

    p.processBlock (buf, midi);

    if (outs >= 2)
    {
        io.copyFrom (0, 0, buf, 0, 0, n);
        io.copyFrom (1, 0, buf, 1, 0, n);
    }
    else if (outs == 1)
    {
        io.copyFrom (0, 0, buf, 0, 0, n);
        io.copyFrom (1, 0, buf, 0, 0, n);
    }
}

// Efecto: recibe una copia del MIDI entrante (para cambiar presets, prender un
// overdrive, etc.), porque el plugin puede modificar el buffer.
void LooperEngine::runEffect (AudioPluginInstance& p, AudioBuffer<float>& io, const MidiBuffer* midi, int n)
{
    fxMidi.clear();
    if (midi != nullptr)
        fxMidi.addEvents (*midi, 0, n, 0);
    runPlugin (p, io, fxMidi, n);
}

void LooperEngine::audioDeviceIOCallbackWithContext (const float* const* in, int numIn,
                                                     float* const* out, int numOut, int numSamples,
                                                     const AudioIODeviceCallbackContext&)
{
    ScopedNoDenormals noDenormals;

    // Solo está ocupado en el instante en que se agrega o quita una pista.
    const SpinLock::ScopedTryLockType layout (layoutLock);
    if (! layout.isLocked())
    {
        for (int ch = 0; ch < numOut; ++ch)
            if (out[ch] != nullptr)
                FloatVectorOperations::clear (out[ch], numSamples);
        return;
    }

    incomingMidi.clear();
    midiCollector.removeNextBlockOfMessages (incomingMidi, numSamples);

    // Medidor de entrada
    float inPeak = 0.0f;
    for (int ch = 0; ch < numIn; ++ch)
        if (in[ch] != nullptr)
            inPeak = jmax (inPeak, FloatVectorOperations::findMaximum (in[ch], numSamples),
                           -FloatVectorOperations::findMinimum (in[ch], numSamples));
    inputLevel.store (jmax (inPeak, inputLevel.load() * 0.9f));

    float outPeak = 0.0f;
    int start = 0;

    while (start < numSamples)
    {
        // Se corta el bloque justo donde arranca/cierra una grabación agendada,
        // para que la cuenta previa y los cierres caigan en la muestra exacta.
        int n = jmin (maxBlock, numSamples - start);
        const auto ev = nextEventIn (n);
        if (ev > 0 && ev < n)
            n = (int) ev;

        processChunk (in, numIn, start, n, incomingMidi);

        const float mv = masterVolume.load();
        for (int ch = 0; ch < numOut; ++ch)
        {
            if (out[ch] == nullptr) continue;
            if (ch < 2)
            {
                FloatVectorOperations::copyWithMultiply (out[ch] + start, mix.getReadPointer (ch), mv, n);
                outPeak = jmax (outPeak, FloatVectorOperations::findMaximum (out[ch] + start, n),
                                -FloatVectorOperations::findMinimum (out[ch] + start, n));
            }
            else
                FloatVectorOperations::clear (out[ch] + start, n);
        }
        start += n;
    }

    outputLevel.store (jmax (outPeak, outputLevel.load() * 0.9f));
}

//==============================================================================
// Tempo, cuenta previa y cierres cuantizados (hilo de audio)
double LooperEngine::beatLength() const
{
    // Con un loop maestro hecho a tempo, el pulso sale exacto del largo del loop
    // (así el click nunca se corre respecto del loop).
    if (clock.masterLength > 0 && masterBars > 0)
        return (double) clock.masterLength / (double) (masterBars * masterBeatsPerBar);
    return 60.0 * sampleRate / jlimit (30.0, 300.0, bpm.load());
}

int64_t LooperEngine::nextEventIn (int n) const
{
    int64_t best = -1;
    auto consider = [&] (int64_t at)
    {
        if (at < 0) return;
        const auto d = at - globalSamples;
        if (d > 0 && d < n && (best < 0 || d < best)) best = d;
    };
    for (int i = 0; i < maxTracks; ++i)
    {
        consider (armedStart[(size_t) i]);
        consider (finishAt[(size_t) i]);
        consider (autoFinishAt[(size_t) i]);
    }
    return best;
}

void LooperEngine::computeComps (int i, int& compMaster, int& compFull)
{
    const float extra = (float) (extraLatencyMs.load() * 0.001 * sampleRate);
    auto& t = tracks[(size_t) i];
    const bool midiTrack = t.inputMode.load() == Midi;
    int chainLat = (! midiTrack && t.useGlobal.load()) ? lastRigLatency : 0;
    {
        const SpinLock::ScopedTryLockType l (t.chainLock);
        if (l.isLocked())
        {
            if (t.instrument.plugin && midiTrack) chainLat += t.instrument.plugin->getLatencySamples();
            for (auto& f : t.fx)
                if (f.plugin && ! f.bypass.load()) chainLat += f.plugin->getLatencySamples();
        }
    }
    // Para pistas MIDI no hay latencia de entrada de audio, solo la de salida.
    const int inLat = midiTrack ? 0 : deviceInLatency;
    compMaster = jmax (0, inLat + chainLat + (midiTrack ? 0 : roundToInt (extra)));
    compFull = jmax (0, inLat + deviceOutLatency + chainLat + roundToInt (extra));
}

void LooperEngine::cancelArm (int i)
{
    const bool wasArmed = armedStart[(size_t) i] >= 0;
    armedStart[(size_t) i] = -1;
    armedBeatsLeft[(size_t) i].store (-1);

    // Si era la cuenta del primer loop, la grilla se descarta.
    if (wasArmed && clock.masterLength == 0 && ! clock.masterRecording && ! anyArmedAudio())
        gridValid = false;
}

void LooperEngine::startRecordingNow (int i)
{
    int cm = 0, cf = 0;
    computeComps (i, cm, cf);
    auto& loop = tracks[(size_t) i].loop;
    const bool becomesMaster = clock.masterLength == 0 && ! clock.masterRecording;

    loop.handleCommand (LoopCmd::StartRecord, clock, cm, cf);
    armedStart[(size_t) i] = -1;
    armedBeatsLeft[(size_t) i].store (-1);

    if (becomesMaster)
    {
        gridOrigin = globalSamples;   // clock.position = 0 en esta muestra
        if (tempoEnabled.load())
        {
            gridValid = true;
            masterBeatsPerBar = jlimit (1, 16, beatsPerBar.load());
        }
        else
            gridValid = false;
    }

    // Largo fijo: se cierra solo después de N compases.
    const int fb = fixedBars.load();
    if (tempoEnabled.load() && gridValid && fb > 0)
        autoFinishAt[(size_t) i] = globalSamples + llround (fb * beatLength() * masterBeatsPerBar);
    else
        autoFinishAt[(size_t) i] = -1;
}

void LooperEngine::armOrStart (int i)
{
    // Solo una pista en cuenta a la vez.
    for (int k = 0; k < maxTracks; ++k)
        if (k != i && armedStart[(size_t) k] >= 0)
            cancelArm (k);

    const int countIn = jmax (0, countInBeats.load());

    if (! tempoEnabled.load())
    {
        startRecordingNow (i);
        return;
    }

    if (clock.masterLength == 0 && ! clock.masterRecording)
    {
        // Primer loop: suena la cuenta y la grabación arranca en el 1.
        const double beat = 60.0 * sampleRate / jlimit (30.0, 300.0, bpm.load());
        masterBeatsPerBar = jlimit (1, 16, beatsPerBar.load());
        if (countIn == 0)
        {
            startRecordingNow (i);
            return;
        }
        gridOrigin = globalSamples + llround (countIn * beat);
        gridValid = true;
        lastBeatValid = false;
        armedStart[(size_t) i] = gridOrigin;
        return;
    }

    if (! gridValid)
    {
        // El loop maestro se grabó sin tempo: no hay compases para alinear.
        startRecordingNow (i);
        return;
    }

    // Pistas siguientes: arrancan en el próximo compás (la cuenta muestra los
    // tiempos que faltan). Tocar Grabar en el último compás del loop hace que
    // la pista arranque justo en el compás 1.
    const double beat = beatLength();
    const double bar = beat * masterBeatsPerBar;
    const double rel = (double) (globalSamples - gridOrigin);
    const double k = std::ceil (rel / bar - 1e-9);
    int64_t target = gridOrigin + llround (k * bar);

    // Si el maestro todavía se está cerrando, no arrancar antes del cierre.
    for (int m = 0; m < maxTracks; ++m)
        if (finishAt[(size_t) m] >= 0 && finishIsMaster[(size_t) m])
            target = jmax (target, finishAt[(size_t) m]);

    if (target <= globalSamples)
        startRecordingNow (i);
    else
        armedStart[(size_t) i] = target;
}

void LooperEngine::finishNow (int i, bool thenStop, int64_t forced, int bars)
{
    int cm = 0, cf = 0;
    computeComps (i, cm, cf);
    auto& loop = tracks[(size_t) i].loop;
    const bool wasMaster = loop.isRecordingMaster();

    loop.forcedLength = forced;
    loop.handleCommand (thenStop ? LoopCmd::FinishRecordAndStop : LoopCmd::FinishRecord, clock, cm, cf);

    if (wasMaster && gridValid && clock.masterLength > 0)
        masterBars = jmax (1, bars);
    if (wasMaster && clock.masterLength == 0)   // descartado por corto
        gridValid = false;

    finishAt[(size_t) i] = -1;
    autoFinishAt[(size_t) i] = -1;
    closing[(size_t) i].store (false);
}

void LooperEngine::requestFinish (int i, bool thenStop)
{
    auto& loop = tracks[(size_t) i].loop;
    if (loop.state.load() != LoopState::Recording)
        return;

    if (finishAt[(size_t) i] >= 0)            // ya se está cerrando
    {
        finishThenStop[(size_t) i] = finishThenStop[(size_t) i] || thenStop;
        return;
    }

    // Menos de este pedazo de compás/ciclo pasado: se recorta. Más: se espera al final.
    constexpr double lateTolerance = 0.25;
    const int64_t pos = clock.position;

    if (loop.isRecordingMaster())
    {
        if (! (tempoEnabled.load() && gridValid))
        {
            finishNow (i, thenStop, 0, 0);
            return;
        }
        const double bar = 60.0 * sampleRate / jlimit (30.0, 300.0, bpm.load()) * masterBeatsPerBar;
        const double exact = (double) pos / bar;
        int bars = (int) std::floor (exact);
        if (bars == 0 || exact - bars > lateTolerance)
            ++bars;
        const int64_t len = llround (bars * bar);

        if (len > pos)
        {
            finishAt[(size_t) i] = globalSamples + (len - pos);
            pendingForced[(size_t) i] = len;
            pendingMasterBars[(size_t) i] = bars;
            finishThenStop[(size_t) i] = thenStop;
            finishIsMaster[(size_t) i] = true;
            closing[(size_t) i].store (true);
        }
        else
            finishNow (i, thenStop, len, bars);
        return;
    }

    // Pista que se alinea al maestro: a ciclos enteros.
    const int64_t M = jmax<int64_t> (1, clock.masterLength);
    const int64_t off = loop.getActiveOffset();
    const double exact = (double) (pos - off) / (double) M;
    int64_t n = (int64_t) std::floor (exact);
    if (n == 0 || exact - (double) n > lateTolerance)
        ++n;
    const int64_t targetPos = off + n * M;

    if (targetPos > pos)
    {
        finishAt[(size_t) i] = globalSamples + (targetPos - pos);
        pendingForced[(size_t) i] = n * M;
        pendingMasterBars[(size_t) i] = 0;
        finishThenStop[(size_t) i] = thenStop;
        finishIsMaster[(size_t) i] = false;
        closing[(size_t) i].store (true);
    }
    else
        finishNow (i, thenStop, n * M, 0);
}

void LooperEngine::processScheduled()
{
    for (int i = 0; i < maxTracks; ++i)
    {
        if (armedStart[(size_t) i] >= 0 && armedStart[(size_t) i] <= globalSamples)
            startRecordingNow (i);

        if (finishAt[(size_t) i] >= 0 && finishAt[(size_t) i] <= globalSamples)
            finishNow (i, finishThenStop[(size_t) i], pendingForced[(size_t) i], pendingMasterBars[(size_t) i]);

        if (autoFinishAt[(size_t) i] >= 0 && autoFinishAt[(size_t) i] <= globalSamples)
        {
            autoFinishAt[(size_t) i] = -1;
            requestFinish (i, false);
        }
    }
}

void LooperEngine::handleTrackCommand (int i, int cmd)
{
    auto& loop = tracks[(size_t) i].loop;

    switch (cmd)
    {
        case LoopCmd::StartRecord:
            armOrStart (i);
            return;

        case LoopCmd::CancelArm:
            cancelArm (i);
            return;

        case LoopCmd::FinishRecord:
        case LoopCmd::FinishRecordAndStop:
            if (armedStart[(size_t) i] >= 0) { cancelArm (i); return; }
            requestFinish (i, cmd == LoopCmd::FinishRecordAndStop);
            return;

        case LoopCmd::Clear:
        case LoopCmd::Undo:
            cancelArm (i);
            finishAt[(size_t) i] = -1;
            autoFinishAt[(size_t) i] = -1;
            closing[(size_t) i].store (false);
            break;

        default: break;
    }

    int cm = 0, cf = 0;
    computeComps (i, cm, cf);
    loop.handleCommand (cmd, clock, cm, cf);
}

void LooperEngine::renderMetronome (int n)
{
    const bool on = tempoEnabled.load() && gridValid;
    const int mode = clickMode.load();
    bool anyRec = false;
    for (auto& t : tracks)
    {
        const auto s = t.loop.state.load();
        anyRec = anyRec || s == LoopState::Recording || s == LoopState::Overdubbing;
    }
    const bool counting = anyArmedAudio();
    const bool sound = on && (counting
                              || (mode == ClickAlways && clock.isRunning())
                              || (mode == ClickWhileRecording && anyRec));
    const float vol = clickVolume.load();
    const double beat = beatLength();
    const int bpb = gridValid ? masterBeatsPerBar : jlimit (1, 16, beatsPerBar.load());

    float* L = mix.getWritePointer (0);
    float* R = mix.getWritePointer (1);

    for (int s = 0; s < n; ++s)
    {
        if (on)
        {
            const double rel = (double) (globalSamples + s - gridOrigin);
            const auto b = (int64_t) std::floor ((rel + 1e-6) / beat);
            if (! lastBeatValid)
            {
                // El primer pulso suena si caemos justo sobre él (inicio de la cuenta).
                lastBeatIndex = b - (std::abs (rel - (double) b * beat) < 1.0 ? 1 : 0);
                lastBeatValid = true;
            }
            if (b != lastBeatIndex)
            {
                lastBeatIndex = b;
                const bool accent = ((b % bpb) + bpb) % bpb == 0;
                uiBeat.store ((int) (((b % bpb) + bpb) % bpb));
                uiBar.store ((int) std::floor ((double) b / bpb));
                if (sound)
                {
                    clickFreq = accent ? 1600.0 : 1000.0;
                    clickGain = (accent ? 1.0f : 0.6f) * vol;
                    clickRemaining = (int) (0.035 * sampleRate);
                    clickPhase = 0.0;
                }
            }
        }

        if (clickRemaining > 0)
        {
            const float env = clickGain * (float) clickRemaining / (float) (0.035 * sampleRate);
            const float v = env * (float) std::sin (clickPhase);
            clickPhase += MathConstants<double>::twoPi * clickFreq / sampleRate;
            L[s] += v;
            R[s] += v;
            --clickRemaining;
        }
    }

    uiLoopBars.store (clock.masterLength > 0 ? masterBars : 0);

    if (! on)
    {
        uiBeat.store (-1);
        uiBar.store (-1);
        lastBeatValid = false;
    }

    for (int i = 0; i < maxTracks; ++i)
    {
        const auto a = armedStart[(size_t) i];
        // Tiempos que faltan, contando el actual: 4, 3, 2, 1
        armedBeatsLeft[(size_t) i].store (a >= 0 ? jmax (1, (int) std::ceil ((double) (a - globalSamples - n) / beat - 1e-6)) : -1);
    }
}

void LooperEngine::updatePlayHead()
{
    AudioPlayHead::PositionInfo info;
    const double beat = beatLength();
    const int bpb = gridValid ? masterBeatsPerBar : jlimit (1, 16, beatsPerBar.load());
    info.setBpm (60.0 * sampleRate / beat);
    info.setTimeSignature (AudioPlayHead::TimeSignature { bpb, 4 });
    info.setIsPlaying (gridValid || clock.isRunning());
    info.setIsRecording (false);
    info.setTimeInSamples (clock.position);
    info.setTimeInSeconds ((double) clock.position / sampleRate);

    const double ppq = gridValid ? (double) (globalSamples - gridOrigin) / beat
                                 : (double) clock.position / beat;
    info.setPpqPosition (ppq);
    info.setPpqPositionOfLastBarStart (std::floor (ppq / bpb) * bpb);
    playHead.info = info;
}

void LooperEngine::processChunk (const float* const* in, int numIn, int start, int n, MidiBuffer& midi)
{
    const int sel = selected.load();
    const bool midiFx = midiToEffects.load();

    // MIDI de este pedazo del bloque, con posiciones relativas a él.
    MidiBuffer& chunkMidi = incomingChunk;
    chunkMidi.clear();
    chunkMidi.addEvents (midi, start, n, -start);

    // Latencia del rig global (si no se puede leer ahora, se usa la última)
    {
        const SpinLock::ScopedTryLockType l (globalLock);
        if (l.isLocked())
        {
            int lat = 0;
            for (auto& s : globalChain)
                if (s->plugin && ! s->bypass.load()) lat += s->plugin->getLatencySamples();
            lastRigLatency = lat;
        }
    }

    // 1) Eventos agendados (cuenta previa terminada, cierres a compás)
    processScheduled();

    // 2) Comandos: primero los que cierran, después los que arrancan.
    std::array<int, maxTracks> cmds {};
    for (int i = 0; i < maxTracks; ++i)
        cmds[(size_t) i] = tracks[(size_t) i].loop.pending.load();

    for (int pass = 0; pass < 2; ++pass)
    {
        for (int i = 0; i < maxTracks; ++i)
        {
            const int c = cmds[(size_t) i];
            if (c == LoopCmd::None || LoopCmd::isStart (c) != (pass == 1))
                continue;
            handleTrackCommand (i, c);
            tracks[(size_t) i].loop.pending.store (LoopCmd::None);
        }
    }

    updatePlayHead();

    // 3) Entrada en vivo para la pista seleccionada
    auto inPtr = [&] (int ch) -> const float* { return (ch < numIn && in[ch] != nullptr) ? in[ch] + start : nullptr; };
    const int selMode = tracks[(size_t) sel].inputMode.load();
    const bool selUsesRig = selMode != Midi && tracks[(size_t) sel].useGlobal.load();
    liveIn.clear (0, n);
    {
        const float* a = inPtr (0);
        const float* b = inPtr (1);
        if (selMode == In1 && a)          { liveIn.copyFrom (0, 0, a, n); liveIn.copyFrom (1, 0, a, n); }
        else if (selMode == In2 && b)     { liveIn.copyFrom (0, 0, b, n); liveIn.copyFrom (1, 0, b, n); }
        else if (selMode == InStereo && a){ liveIn.copyFrom (0, 0, a, n); liveIn.copyFrom (1, 0, b ? b : a, n); }
    }

    // 4) Rig global: siempre se procesa (para que las colas de delay/reverb
    //    terminen naturalmente); recibe la guitarra solo si la pista la usa.
    AudioBuffer<float> rig (rigBuf.getArrayOfWritePointers(), 2, n);
    if (selUsesRig)
    {
        rig.copyFrom (0, 0, liveIn, 0, 0, n);
        rig.copyFrom (1, 0, liveIn, 1, 0, n);
    }
    else
        rig.clear();

    {
        const SpinLock::ScopedTryLockType l (globalLock);
        if (l.isLocked())
            for (auto& s : globalChain)
                if (s->plugin && ! s->bypass.load())
                    runEffect (*s->plugin, rig, midiFx ? &chunkMidi : nullptr, n);
    }

    mix.clear (0, n);

    // 5) Cada pista: (rig o entrada directa | instrumento) -> efectos -> loop
    const int numTracks = trackCount.load();
    for (int i = 0; i < numTracks; ++i)
    {
        auto& t = tracks[(size_t) i];
        const bool isSel = i == sel;
        const int mode = t.inputMode.load();
        AudioBuffer<float> live (t.live.getArrayOfWritePointers(), 2, n);
        live.clear();

        if (mode != Midi && isSel)
        {
            const auto& src = selUsesRig ? rig : liveIn;
            live.copyFrom (0, 0, src, 0, 0, n);
            live.copyFrom (1, 0, src, 1, 0, n);
        }

        {
            const SpinLock::ScopedTryLockType l (t.chainLock);
            if (l.isLocked())
            {
                if (mode == Midi && t.instrument.plugin && ! t.instrument.bypass.load())
                {
                    instMidi.clear();
                    if (t.needsNotesOff.exchange (false))
                        for (int ch = 1; ch <= 16; ++ch)
                        {
                            instMidi.addEvent (MidiMessage::allNotesOff (ch), 0);
                            instMidi.addEvent (MidiMessage::controllerEvent (ch, 64, 0), 0);
                        }

                    if (isSel)
                        instMidi.addEvents (chunkMidi, 0, n, 0);
                    runPlugin (*t.instrument.plugin, live, instMidi, n);
                }

                for (auto& f : t.fx)
                    if (f.plugin && ! f.bypass.load())
                        runEffect (*f.plugin, live, (midiFx && isSel) ? &chunkMidi : nullptr, n);
            }
        }

        const float vol = t.volume.load();
        t.loop.process (live, mix, n, clock, t.muted.load() ? 0.0f : vol);

        // Monitoreo de la señal en vivo
        mix.addFrom (0, 0, live, 0, 0, n, vol);
        mix.addFrom (1, 0, live, 1, 0, n, vol);
    }

    // 6) Metrónomo (va directo a la salida, no se graba)
    renderMetronome (n);

    // 7) Avanzar el reloj
    if (clock.isRunning())
        clock.position += n;
    globalSamples += n;

    bool allEmpty = true;
    for (auto& t : tracks)
        allEmpty = allEmpty && t.loop.isEmptyAndIdle();
    if (allEmpty && ! clock.masterRecording)
    {
        clock.reset();
        if (! anyArmedAudio())
        {
            gridValid = false;
            masterBars = 0;
        }
    }

    if (clock.masterLength > 0)
    {
        masterProgress.store ((double) (clock.position % clock.masterLength) / (double) clock.masterLength);
        masterSeconds.store ((double) clock.masterLength / sampleRate);
    }
    else
    {
        masterProgress.store (0.0);
        masterSeconds.store (clock.masterRecording ? (double) clock.position / sampleRate : 0.0);
    }
}

//==============================================================================
// Estado y proyectos
void LooperEngine::writeSlot (XmlElement& parent, PluginSlot& slot, int index)
{
    if (slot.plugin == nullptr)
        return;

    auto* sx = parent.createNewChildElement ("SLOT");
    sx->setAttribute ("index", index);
    sx->setAttribute ("bypass", slot.bypass.load());
    sx->addChildElement (slot.description.createXml().release());

    MemoryBlock mb;
    slot.plugin->getStateInformation (mb);
    sx->createNewChildElement ("STATE")->addTextElement (mb.toBase64Encoding());
}

std::unique_ptr<XmlElement> LooperEngine::createStateXml()
{
    auto xml = std::make_unique<XmlElement> ("LoopHostProject");
    xml->setAttribute ("version", 2);
    xml->setAttribute ("selected", selected.load());
    xml->setAttribute ("master", (double) masterVolume.load());

    auto* tx0 = xml->createNewChildElement ("TEMPO");
    tx0->setAttribute ("enabled", tempoEnabled.load());
    tx0->setAttribute ("bpm", bpm.load());
    tx0->setAttribute ("beatsPerBar", beatsPerBar.load());
    tx0->setAttribute ("countIn", countInBeats.load());
    tx0->setAttribute ("fixedBars", fixedBars.load());
    tx0->setAttribute ("clickMode", clickMode.load());
    tx0->setAttribute ("clickVolume", (double) clickVolume.load());

    auto* gx = xml->createNewChildElement ("GLOBAL");
    for (int s = 0; s < (int) globalChain.size(); ++s)
        writeSlot (*gx, *globalChain[(size_t) s], s);

    // La cantidad de pistas del proyecto es la cantidad de TRACK.
    for (int i = 0; i < getNumTracks(); ++i)
    {
        auto& t = tracks[(size_t) i];
        auto* tx = xml->createNewChildElement ("TRACK");
        tx->setAttribute ("input", t.inputMode.load());
        tx->setAttribute ("useGlobal", t.useGlobal.load());
        tx->setAttribute ("volume", (double) t.volume.load());
        tx->setAttribute ("mute", t.muted.load());

        writeSlot (*tx, t.instrument, instrumentSlot);
        for (int s = 0; s < numFxSlots; ++s)
            writeSlot (*tx, t.fx[(size_t) s], s);
    }
    return xml;
}

// Saca los plugins de una pista y la vuelve a los valores por defecto.
void LooperEngine::resetTrack (Track& t)
{
    std::vector<std::unique_ptr<AudioPluginInstance>> old;   // se destruyen fuera del lock
    old.reserve (1 + numFxSlots);
    {
        const SpinLock::ScopedLockType l (t.chainLock);
        old.push_back (std::move (t.instrument.plugin));
        for (auto& f : t.fx) old.push_back (std::move (f.plugin));
    }
    t.inputMode.store (In1);
    t.useGlobal.store (true);
    t.volume.store (0.8f);
    t.muted.store (false);
    t.needsNotesOff.store (true);
    t.instrument.bypass.store (false);
    for (auto& f : t.fx) f.bypass.store (false);
}

void LooperEngine::resetSetup()
{
    std::vector<std::unique_ptr<PluginSlot>> oldGlobal;

    {
        const SpinLock::ScopedLockType l (globalLock);
        oldGlobal.swap (globalChain);
        globalChain.reserve (maxGlobalSlots);
    }

    for (auto& t : tracks)
        resetTrack (t);
    setNumTracks (defaultTracks);

    tempoEnabled.store (false);
    bpm.store (120.0);
    beatsPerBar.store (4);
    countInBeats.store (4);
    fixedBars.store (0);
    clickMode.store (ClickWhileRecording);
    clickVolume.store (0.5f);

    oldGlobal.clear();   // se destruyen fuera del lock
    sendChangeMessage();
}

void LooperEngine::restoreSlot (int track, int slot, const XmlElement& sx, StringArray* failed)
{
    PluginDescription desc;
    if (auto* dx = sx.getChildByName ("PLUGIN"); dx == nullptr || ! desc.loadFromXml (*dx))
        return;

    String err;
    bool ok = loadPlugin (track, slot, desc, err);
    if (! ok)
    {
        // Respaldo: buscarlo en la lista escaneada (por si cambió de carpeta).
        for (auto& k : knownPlugins.getTypes())
            if (k.uniqueId == desc.uniqueId && k.name == desc.name && k.pluginFormatName == desc.pluginFormatName)
                if ((ok = loadPlugin (track, slot, k, err))) break;
    }
    if (! ok)
    {
        Logger::writeToLog ("No se pudo cargar " + desc.name + ": " + err);
        if (failed != nullptr) failed->add (desc.name);
        return;
    }

    const int realSlot = track == globalRig ? getGlobalSize() - 1 : slot;
    setBypassed (track, realSlot, sx.getBoolAttribute ("bypass", false));
    if (auto* stx = sx.getChildByName ("STATE"))
    {
        MemoryBlock mb;
        if (mb.fromBase64Encoding (stx->getAllSubText()))
            if (auto* p = getPlugin (track, realSlot))
                p->setStateInformation (mb.getData(), (int) mb.getSize());
    }
}

void LooperEngine::restoreStateXml (const XmlElement& xml, StringArray* failed)
{
    int wanted = 0;
    for (auto* tx : xml.getChildWithTagNameIterator ("TRACK"))
    {
        ignoreUnused (tx);
        ++wanted;
    }
    if (! setNumTracks (wanted > 0 ? wanted : defaultTracks) && failed != nullptr)
        failed->add ("Pistas " + String (getNumTracks() + 1) + " a " + String (jmin (wanted, maxTracks)) + " (no alcanza la memoria)");

    selected.store (jlimit (0, getNumTracks() - 1, xml.getIntAttribute ("selected", 0)));
    if (xml.hasAttribute ("master"))
        masterVolume.store ((float) xml.getDoubleAttribute ("master", 0.8));

    if (auto* tx0 = xml.getChildByName ("TEMPO"))
    {
        tempoEnabled.store (tx0->getBoolAttribute ("enabled", false));
        bpm.store (jlimit (40.0, 240.0, tx0->getDoubleAttribute ("bpm", 120.0)));
        beatsPerBar.store (jlimit (1, 16, tx0->getIntAttribute ("beatsPerBar", 4)));
        countInBeats.store (jlimit (0, 16, tx0->getIntAttribute ("countIn", 4)));
        fixedBars.store (jlimit (0, 64, tx0->getIntAttribute ("fixedBars", 0)));
        clickMode.store (jlimit (0, 2, tx0->getIntAttribute ("clickMode", ClickWhileRecording)));
        clickVolume.store ((float) tx0->getDoubleAttribute ("clickVolume", 0.5));
    }

    if (auto* gx = xml.getChildByName ("GLOBAL"))
        for (auto* sx : gx->getChildWithTagNameIterator ("SLOT"))
            restoreSlot (globalRig, getGlobalSize(), *sx, failed);

    int i = 0;
    for (auto* tx : xml.getChildWithTagNameIterator ("TRACK"))
    {
        if (i >= getNumTracks()) break;
        auto& t = tracks[(size_t) i];
        t.inputMode.store (tx->getIntAttribute ("input", In1));
        t.useGlobal.store (tx->getBoolAttribute ("useGlobal", true));
        t.volume.store ((float) tx->getDoubleAttribute ("volume", 0.8));
        t.muted.store (tx->getBoolAttribute ("mute", false));

        for (auto* sx : tx->getChildWithTagNameIterator ("SLOT"))
        {
            const int s = sx->getIntAttribute ("index", 0);
            if (s >= instrumentSlot && s < numFxSlots)
                restoreSlot (i, s, *sx, failed);
        }
        ++i;
    }
    sendChangeMessage();
}

bool LooperEngine::saveProject (const File& f, String& error)
{
    auto xml = createStateXml();
    if (! xml->writeTo (f))
    {
        error = "No se pudo escribir " + f.getFullPathName();
        return false;
    }
    return true;
}

bool LooperEngine::loadProject (const File& f, String& error, StringArray& failedPlugins)
{
    auto xml = XmlDocument::parse (f);
    if (xml == nullptr || ! (xml->hasTagName ("LoopHostProject") || xml->hasTagName ("LoopHostTracks")))
    {
        error = "El archivo no es un proyecto de LoopHost valido.";
        return false;
    }

    clearAllLoops();
    resetSetup();
    restoreStateXml (*xml, &failedPlugins);
    return true;
}
