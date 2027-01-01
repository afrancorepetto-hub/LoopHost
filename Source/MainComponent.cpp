#include "MainComponent.h"

using namespace juce;

namespace Colours_
{
    const Colour bg       { 0xff1c1e22 };
    const Colour panel    { 0xff272a30 };
    const Colour panelSel { 0xff323844 };
    const Colour accent   { 0xff4aa3ff };
    const Colour text     { 0xffe6e6e6 };
    const Colour dim      { 0xff8a8f98 };

    Colour forState (LoopState s)
    {
        switch (s)
        {
            case LoopState::Recording:   return Colour (0xffe04848);
            case LoopState::Playing:     return Colour (0xff45b85a);
            case LoopState::Overdubbing: return Colour (0xffeb9a2e);
            case LoopState::Stopped:     return Colour (0xff5a7fa8);
            case LoopState::Empty:       break;
        }
        return Colour (0xff4a4d55);
    }

    String nameForState (LoopState s)
    {
        switch (s)
        {
            case LoopState::Recording:   return "GRABANDO";
            case LoopState::Playing:     return "REPRODUCIENDO";
            case LoopState::Overdubbing: return "OVERDUB";
            case LoopState::Stopped:     return "PARADA";
            case LoopState::Empty:       break;
        }
        return "VACIA";
    }
}

//==============================================================================
PluginWindow::PluginWindow (AudioPluginInstance& p, std::function<void()> onClose)
    : DocumentWindow (p.getName(), Colours_::panel, DocumentWindow::closeButton | DocumentWindow::minimiseButton),
      closeCallback (std::move (onClose))
{
    setUsingNativeTitleBar (true);

    AudioProcessorEditor* ed = p.createEditorIfNeeded();
    if (ed == nullptr)
        ed = new GenericAudioProcessorEditor (p);

    setContentOwned (ed, true);
    setResizable (ed->isResizable(), false);
    setTopLeftPosition (120, 120);
    setVisible (true);
    setAlwaysOnTop (false);
}

void PluginWindow::closeButtonPressed()
{
    if (closeCallback)
        closeCallback();
}

//==============================================================================
// Diálogo de pedales MIDI (MIDI learn)
class PedalMapComponent : public Component
{
public:
    explicit PedalMapComponent (LooperEngine& e) : engine (e)
    {
        addAndMakeVisible (info);
        info.setText ("Toca \"Aprender\" y despues pisa el pedal de la Chocolate que quieras usar.", dontSendNotification);
        info.setColour (Label::textColourId, Colours_::dim);

        addAndMakeVisible (lastMidi);
        lastMidi.setText ("Ultimo MIDI recibido: -", dontSendNotification);

        addAndMakeVisible (toggleMode);
        toggleMode.setButtonText ("Pedales en modo alternado (toggle): disparar con cualquier valor de CC");
        toggleMode.setToggleState (engine.ccToggleMode.load(), dontSendNotification);
        toggleMode.onClick = [this] { engine.ccToggleMode.store (toggleMode.getToggleState()); };

        for (int i = 0; i < (int) Action::NumActions; ++i)
        {
            auto* r = rows.add (new Row());
            r->name.setText (getActionName ((Action) i), dontSendNotification);
            r->learn.onClick = [this, i]
            {
                if (engine.getLearningAction() == i) engine.cancelLearning();
                else engine.startLearning ((Action) i);
                update();
            };
            r->clear.onClick = [this, i] { engine.setBinding ((Action) i, {}); update(); };
            content.addAndMakeVisible (r->name);
            content.addAndMakeVisible (r->binding);
            content.addAndMakeVisible (r->learn);
            content.addAndMakeVisible (r->clear);
        }
        viewport.setViewedComponent (&content, false);
        viewport.setScrollBarsShown (true, false);
        addAndMakeVisible (viewport);

        engine.onLearned = [this] { update(); };
        engine.onMidiActivity = [this] (String s) { lastMidi.setText ("Ultimo MIDI recibido: " + s, dontSendNotification); };
        update();
        setSize (620, 560);
    }

    ~PedalMapComponent() override
    {
        engine.cancelLearning();
        engine.onLearned = nullptr;
        engine.onMidiActivity = nullptr;
    }

    void update()
    {
        const int learning = engine.getLearningAction();
        for (int i = 0; i < rows.size(); ++i)
        {
            auto* r = rows[i];
            r->binding.setText (learning == i ? "esperando pedal..." : engine.getBinding ((Action) i).describe(), dontSendNotification);
            r->learn.setButtonText (learning == i ? "Cancelar" : "Aprender");
        }
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced (12);
        info.setBounds (b.removeFromTop (24));
        lastMidi.setBounds (b.removeFromTop (24));
        toggleMode.setBounds (b.removeFromTop (26));
        b.removeFromTop (8);
        viewport.setBounds (b);
        content.setSize (b.getWidth() - viewport.getScrollBarThickness() - 4, rows.size() * 30);
        auto list = content.getLocalBounds();
        for (auto* r : rows)
        {
            auto row = list.removeFromTop (30).reduced (0, 2);
            r->name.setBounds (row.removeFromLeft (250));
            r->clear.setBounds (row.removeFromRight (34));
            row.removeFromRight (4);
            r->learn.setBounds (row.removeFromRight (90));
            r->binding.setBounds (row);
        }
    }

private:
    struct Row
    {
        Label name, binding;
        TextButton learn { "Aprender" }, clear { "X" };
    };

    LooperEngine& engine;
    Label info, lastMidi;
    ToggleButton toggleMode;
    Viewport viewport;
    Component content;
    OwnedArray<Row> rows;
};

//==============================================================================
// Diálogo de audio: dispositivo + compensación de latencia
class AudioSettingsComponent : public Component, private Timer
{
public:
    explicit AudioSettingsComponent (LooperEngine& e)
        : engine (e), selector (e.deviceManager, 1, 2, 2, 2, true, false, true, false)
    {
        addAndMakeVisible (selector);
        addAndMakeVisible (latencyLabel);
        addAndMakeVisible (extra);
        addAndMakeVisible (extraLabel);
        extraLabel.setText ("Ajuste manual de latencia (ms):", dontSendNotification);
        extra.setRange (-50.0, 50.0, 0.5);
        extra.setValue (engine.extraLatencyMs.load(), dontSendNotification);
        extra.setTextValueSuffix (" ms");
        extra.onValueChange = [this] { engine.extraLatencyMs.store ((float) extra.getValue()); };
        startTimerHz (4);
        timerCallback();
        setSize (620, 600);
    }

    void timerCallback() override
    {
        const double sr = engine.getSampleRate();
        const int lat = engine.getAutoLatencySamples();
        latencyLabel.setText ("Latencia ida y vuelta informada por el driver: " + String (lat) + " muestras ("
                                  + String (sr > 0 ? 1000.0 * lat / sr : 0.0, 1) + " ms). Se compensa automaticamente al grabar.",
                              dontSendNotification);
    }

    void resized() override
    {
        auto b = getLocalBounds().reduced (8);
        auto bottom = b.removeFromBottom (70);
        selector.setBounds (b);
        latencyLabel.setBounds (bottom.removeFromTop (34));
        extraLabel.setBounds (bottom.removeFromLeft (220));
        extra.setBounds (bottom);
    }

private:
    LooperEngine& engine;
    AudioDeviceSelectorComponent selector;
    Label latencyLabel, extraLabel;
    Slider extra { Slider::LinearHorizontal, Slider::TextBoxRight };
};


//==============================================================================
PopupMenu buildPluginMenu (LooperEngine& engine, bool instruments, int firstId, Array<PluginDescription>& out)
{
    out.clear();
    for (auto& t : engine.knownPlugins.getTypes())
        if (t.isInstrument == instruments)
            out.add (t);

    std::sort (out.begin(), out.end(), [] (const PluginDescription& a, const PluginDescription& b)
    {
        auto c = a.manufacturerName.compareIgnoreCase (b.manufacturerName);
        return c != 0 ? c < 0 : a.name.compareIgnoreCase (b.name) < 0;
    });

    std::map<String, PopupMenu> byMaker;
    for (int i = 0; i < out.size(); ++i)
    {
        auto maker = out[i].manufacturerName.isEmpty() ? String ("(sin fabricante)") : out[i].manufacturerName;
        byMaker[maker].addItem (firstId + i, out[i].name);
    }

    PopupMenu list;
    for (auto& [maker, sub] : byMaker)
        list.addSubMenu (maker, sub);
    return list;
}

//==============================================================================
TrackComponent::TrackComponent (MainComponent& o, LooperEngine& e, int i)
    : owner (o), engine (e), index (i)
{
    title.setText ("Pista " + String (i + 1), dontSendNotification);
    title.setFont (FontOptions (20.0f, Font::bold));
    title.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (title);

    stateLabel.setJustificationType (Justification::centred);
    stateLabel.setFont (FontOptions (14.0f, Font::bold));
    stateLabel.setInterceptsMouseClicks (false, false);
    addAndMakeVisible (stateLabel);

    inputBox.addItem ("Entrada 1 (guitarra)", 1 + LooperEngine::In1);
    inputBox.addItem ("Entrada 2", 1 + LooperEngine::In2);
    inputBox.addItem ("Entradas 1+2 (estereo)", 1 + LooperEngine::InStereo);
    inputBox.addItem ("Instrumento VST (MIDI)", 1 + LooperEngine::Midi);
    inputBox.setSelectedId (1 + engine.getInputMode (i), dontSendNotification);
    inputBox.onChange = [this] { engine.setInputMode (index, inputBox.getSelectedId() - 1); refresh(); owner.refocus(); };
    inputBox.setWantsKeyboardFocus (false);
    addAndMakeVisible (inputBox);

    useRigButton.setTooltip ("La guitarra pasa por el rig global antes de los efectos de esta pista");
    useRigButton.onClick = [this] { engine.setUseGlobal (index, useRigButton.getToggleState()); owner.refocus(); };
    useRigButton.setWantsKeyboardFocus (false);
    addAndMakeVisible (useRigButton);

    instrumentButton.onClick = [this] { showSlotMenu (LooperEngine::instrumentSlot); };
    instrumentButton.setWantsKeyboardFocus (false);
    addAndMakeVisible (instrumentButton);

    for (int s = 0; s < LooperEngine::numFxSlots; ++s)
    {
        fxButtons[(size_t) s].onClick = [this, s] { showSlotMenu (s); };
        fxButtons[(size_t) s].setWantsKeyboardFocus (false);
        addAndMakeVisible (fxButtons[(size_t) s]);
    }

    auto withSelect = [this] (Action a) { return [this, a] { engine.selectTrack (index); engine.triggerAction (a); owner.refocus(); }; };
    recButton.onClick = withSelect (Action::RecPlay);
    stopButton.onClick = withSelect (Action::StopPlay);
    undoButton.onClick = withSelect (Action::Undo);
    clearButton.onClick = withSelect (Action::Clear);
    for (auto* b : { &recButton, &stopButton, &undoButton, &clearButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (*b);
    }
    recButton.setColour (TextButton::buttonColourId, Colour (0xff7a2a2a));

    volume.setSliderStyle (Slider::LinearHorizontal);
    volume.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    volume.setRange (0.0, 1.5, 0.01);
    volume.setValue (engine.getVolume (i), dontSendNotification);
    volume.onValueChange = [this] { engine.setVolume (index, (float) volume.getValue()); };
    volume.setWantsKeyboardFocus (false);
    volume.setDoubleClickReturnValue (true, 0.8);
    addAndMakeVisible (volume);

    muteButton.onClick = [this] { engine.setMuted (index, muteButton.getToggleState()); owner.refocus(); };
    muteButton.setWantsKeyboardFocus (false);
    addAndMakeVisible (muteButton);

    refresh();
}

void TrackComponent::refresh()
{
    auto& loop = engine.getLoop (index);
    const auto st = loop.state.load();
    const int cyc = loop.cycles.load();

    const int armed = engine.getArmedBeatsLeft (index);
    if (armed >= 0)
    {
        stateLabel.setText ("CUENTA  " + String (jmax (1, armed)), dontSendNotification);
        stateLabel.setColour (Label::backgroundColourId, Colour (0xffc9a227));
    }
    else
    {
        String txt = Colours_::nameForState (st) + (cyc > 1 ? "  x" + String (cyc) : String());
        if (st == LoopState::Recording && engine.isClosing (index))
            txt = "CERRANDO AL COMPAS...";
        stateLabel.setText (txt, dontSendNotification);
        stateLabel.setColour (Label::backgroundColourId, Colours_::forState (st));
    }
    stateLabel.setColour (Label::textColourId, Colours::white);

    const bool midi = engine.getInputMode (index) == LooperEngine::Midi;
    auto inst = engine.getPluginName (index, LooperEngine::instrumentSlot);
    instrumentButton.setButtonText (inst.isEmpty() ? "+ Instrumento VST" : "Inst: " + inst);
    instrumentButton.setEnabled (midi);
    instrumentButton.setAlpha (midi ? 1.0f : 0.4f);

    useRigButton.setEnabled (! midi);
    useRigButton.setAlpha (midi ? 0.4f : 1.0f);
    if (useRigButton.getToggleState() != engine.getUseGlobal (index))
        useRigButton.setToggleState (engine.getUseGlobal (index), dontSendNotification);

    for (int s = 0; s < LooperEngine::numFxSlots; ++s)
    {
        auto n = engine.getPluginName (index, s);
        const bool byp = engine.isBypassed (index, s);
        fxButtons[(size_t) s].setButtonText (n.isEmpty() ? "+ Efecto " + String (s + 1) : (byp ? "(bypass) " : "") + n);
    }

    switch (st)
    {
        case LoopState::Empty:       recButton.setButtonText (armed >= 0 ? "Cancelar" : "Grabar"); break;
        case LoopState::Recording:   recButton.setButtonText ("Cerrar loop"); break;
        case LoopState::Playing:     recButton.setButtonText ("Overdub"); break;
        case LoopState::Overdubbing: recButton.setButtonText ("Fin overdub"); break;
        case LoopState::Stopped:     recButton.setButtonText ("Reproducir"); break;
    }
    stopButton.setButtonText (st == LoopState::Stopped ? "Reanudar" : "Parar");
    undoButton.setEnabled (loop.canToggle.load());

    if (muteButton.getToggleState() != engine.isMuted (index))
        muteButton.setToggleState (engine.isMuted (index), dontSendNotification);
    if (inputBox.getSelectedId() != 1 + engine.getInputMode (index))
        inputBox.setSelectedId (1 + engine.getInputMode (index), dontSendNotification);
    if (std::abs (volume.getValue() - engine.getVolume (index)) > 0.001)
        volume.setValue (engine.getVolume (index), dontSendNotification);

    progress = loop.progress.load();
    repaint();
}

void TrackComponent::paint (Graphics& g)
{
    const bool sel = engine.getSelectedTrack() == index;
    auto r = getLocalBounds().toFloat().reduced (2.0f);
    g.setColour (sel ? Colours_::panelSel : Colours_::panel);
    g.fillRoundedRectangle (r, 8.0f);
    if (sel)
    {
        g.setColour (Colours_::accent);
        g.drawRoundedRectangle (r, 8.0f, 2.0f);
    }

    // Barra de progreso del loop
    auto pa = progressArea.toFloat();
    g.setColour (Colours::black.withAlpha (0.4f));
    g.fillRoundedRectangle (pa, 3.0f);
    g.setColour (Colours_::forState (engine.getLoop (index).state.load()));
    g.fillRoundedRectangle (pa.withWidth (pa.getWidth() * progress), 3.0f);

    g.setColour (Colours_::dim);
    g.setFont (FontOptions (12.0f));
    g.drawText ("Efectos de la pista", fxButtons[0].getBounds().translated (0, -18).withHeight (16), Justification::left);
    g.drawText ("Volumen", volume.getBounds().translated (0, -16).withHeight (14), Justification::left);
}

void TrackComponent::resized()
{
    auto b = getLocalBounds().reduced (12);
    title.setBounds (b.removeFromTop (28));
    b.removeFromTop (4);
    stateLabel.setBounds (b.removeFromTop (26));
    b.removeFromTop (6);
    progressArea = b.removeFromTop (12);
    b.removeFromTop (6);
    inputBox.setBounds (b.removeFromTop (28));
    b.removeFromTop (2);
    useRigButton.setBounds (b.removeFromTop (26));
    b.removeFromTop (4);
    instrumentButton.setBounds (b.removeFromTop (30));
    b.removeFromTop (20);
    for (auto& f : fxButtons)
    {
        f.setBounds (b.removeFromTop (28));
        b.removeFromTop (4);
    }
    b.removeFromTop (4);
    auto row = b.removeFromTop (40);
    recButton.setBounds (row.removeFromLeft (row.getWidth() / 2).withTrimmedRight (3));
    stopButton.setBounds (row.withTrimmedLeft (3));
    b.removeFromTop (6);
    row = b.removeFromTop (30);
    undoButton.setBounds (row.removeFromLeft (row.getWidth() / 2).withTrimmedRight (3));
    clearButton.setBounds (row.withTrimmedLeft (3));
    b.removeFromTop (18);
    row = b.removeFromTop (26);
    muteButton.setBounds (row.removeFromRight (70));
    volume.setBounds (row);
}

void TrackComponent::mouseDown (const MouseEvent&)
{
    engine.selectTrack (index);
    owner.refocus();
}

void TrackComponent::showSlotMenu (int slot)
{
    engine.selectTrack (index);
    const bool isInst = slot == LooperEngine::instrumentSlot;
    auto* current = engine.getPlugin (index, slot);

    PopupMenu menu;
    if (current != nullptr)
    {
        menu.addSectionHeader (current->getName());
        menu.addItem (1, "Abrir editor");
        if (! isInst)
            menu.addItem (2, "Bypass", true, engine.isBypassed (index, slot));
        menu.addItem (3, "Quitar");
        menu.addSeparator();
    }

    Array<PluginDescription> list;
    auto pluginMenu = buildPluginMenu (engine, isInst, 100, list);

    if (list.isEmpty())
        menu.addItem (4, isInst ? "No hay instrumentos escaneados. Escanear plugins..." : "No hay efectos escaneados. Escanear plugins...");
    else
        menu.addSubMenu (current != nullptr ? (isInst ? "Cambiar instrumento" : "Cambiar efecto")
                                            : (isInst ? "Cargar instrumento" : "Cargar efecto"), pluginMenu);

    auto* button = isInst ? &instrumentButton : &fxButtons[(size_t) slot];
    SafePointer<TrackComponent> safe (this);

    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (button),
                        [safe, slot, list] (int result)
    {
        if (safe == nullptr || result == 0)
            return;
        auto& self = *safe;

        if (result == 1)       self.owner.openPluginEditor (self.index, slot);
        else if (result == 2)  self.engine.setBypassed (self.index, slot, ! self.engine.isBypassed (self.index, slot));
        else if (result == 3)  { self.owner.closePluginEditor (self.index, slot); self.engine.removePlugin (self.index, slot); }
        else if (result == 4)  self.owner.showPluginScanner();
        else if (result >= 100 && result - 100 < list.size())
        {
            self.owner.closePluginEditor (self.index, slot);
            String err;
            MouseCursor::showWaitCursor();
            const bool ok = self.engine.loadPlugin (self.index, slot, list[result - 100], err);
            MouseCursor::hideWaitCursor();
            if (! ok)
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "No se pudo cargar el plugin", err);
            else
                self.owner.openPluginEditor (self.index, slot);
        }
        self.refresh();
        self.owner.refocus();
    });
}

//==============================================================================
GlobalRigComponent::GlobalRigComponent (MainComponent& o, LooperEngine& e) : owner (o), engine (e)
{
    title.setFont (FontOptions (15.0f, Font::bold));
    title.setTooltip ("Efectos compartidos por todas las pistas de guitarra, en orden de izquierda a derecha");
    addAndMakeVisible (title);

    viewport.setViewedComponent (&content, false);
    viewport.setScrollBarsShown (false, true, false, true);
    viewport.setScrollBarThickness (6);
    addAndMakeVisible (viewport);

    addButton.onClick = [this] { showAddMenu(); };
    addButton.setWantsKeyboardFocus (false);
    content.addAndMakeVisible (addButton);

    midiFxButton.setTooltip ("Los efectos reciben el MIDI que no usa el looper (para cambiar presets o prender pedales con la Chocolate)");
    midiFxButton.setToggleState (engine.midiToEffects.load(), dontSendNotification);
    midiFxButton.onClick = [this] { engine.midiToEffects.store (midiFxButton.getToggleState()); owner.refocus(); };
    midiFxButton.setWantsKeyboardFocus (false);
    addAndMakeVisible (midiFxButton);

    refresh();
}

void GlobalRigComponent::refresh()
{
    StringArray names;
    for (int i = 0; i < engine.getGlobalSize(); ++i)
        names.add ((engine.isBypassed (LooperEngine::globalRig, i) ? "(bypass) " : "") + engine.getPluginName (LooperEngine::globalRig, i));

    if (names == lastNames)
        return;
    lastNames = names;

    slotButtons.clear();
    for (int i = 0; i < names.size(); ++i)
    {
        auto* b = slotButtons.add (new TextButton (String (i + 1) + ". " + names[i]));
        b->setWantsKeyboardFocus (false);
        b->setTooltip ("Clic: editor, bypass, mover o quitar");
        b->onClick = [this, i] { showSlotMenu (i); };
        if (names[i].startsWith ("(bypass)"))
            b->setAlpha (0.5f);
        content.addAndMakeVisible (b);
    }
    layoutButtons();
}

void GlobalRigComponent::layoutButtons()
{
    const int h = jmax (24, viewport.getHeight() - 8);
    int x = 0;
    for (auto* b : slotButtons)
    {
        const int w = jlimit (110, 220, GlyphArrangement::getStringWidthInt (FontOptions (14.0f), b->getButtonText()) + 30);
        b->setBounds (x, 0, w, h);
        x += w + 6;
    }
    addButton.setBounds (x, 0, 140, h);
    x += 140;
    content.setSize (jmax (x, viewport.getWidth()), h);
}

void GlobalRigComponent::paint (Graphics& g)
{
    g.setColour (Colours_::panel);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (4.0f, 0.0f), 8.0f);
}

void GlobalRigComponent::resized()
{
    auto b = getLocalBounds().reduced (12, 4);
    title.setBounds (b.removeFromLeft (90));
    midiFxButton.setBounds (b.removeFromRight (130));
    b.removeFromRight (8);
    viewport.setBounds (b.withTrimmedTop (2));
    layoutButtons();
}

void GlobalRigComponent::showAddMenu()
{
    Array<PluginDescription> list;
    auto menu = buildPluginMenu (engine, false, 100, list);
    if (list.isEmpty())
    {
        owner.showPluginScanner();
        return;
    }

    SafePointer<GlobalRigComponent> safe (this);
    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&addButton), [safe, list] (int result)
    {
        if (safe == nullptr || result < 100 || result - 100 >= list.size())
            return;
        auto& self = *safe;
        String err;
        MouseCursor::showWaitCursor();
        const int slot = self.engine.getGlobalSize();
        const bool ok = self.engine.loadPlugin (LooperEngine::globalRig, slot, list[result - 100], err);
        MouseCursor::hideWaitCursor();
        if (! ok)
            AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "No se pudo cargar el plugin", err);
        else
            self.owner.openPluginEditor (LooperEngine::globalRig, slot);
        self.refresh();
        self.owner.refocus();
    });
}

void GlobalRigComponent::showSlotMenu (int slot)
{
    auto* p = engine.getPlugin (LooperEngine::globalRig, slot);
    if (p == nullptr)
        return;

    const int n = engine.getGlobalSize();
    PopupMenu menu;
    menu.addSectionHeader (p->getName());
    menu.addItem (1, "Abrir editor");
    menu.addItem (2, "Bypass", true, engine.isBypassed (LooperEngine::globalRig, slot));
    menu.addItem (3, "Mover a la izquierda (antes)", slot > 0);
    menu.addItem (4, "Mover a la derecha (despues)", slot < n - 1);
    Array<PluginDescription> list;
    auto change = buildPluginMenu (engine, false, 100, list);
    if (! list.isEmpty())
        menu.addSubMenu ("Cambiar efecto", change);
    menu.addSeparator();
    menu.addItem (5, "Quitar");

    SafePointer<GlobalRigComponent> safe (this);
    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (slotButtons[slot]), [safe, slot, list] (int result)
    {
        if (safe == nullptr || result == 0)
            return;
        auto& self = *safe;
        auto& eng = self.engine;
        const int g = LooperEngine::globalRig;

        if (result == 1)      self.owner.openPluginEditor (g, slot);
        else if (result == 2) eng.setBypassed (g, slot, ! eng.isBypassed (g, slot));
        else if (result == 3) eng.moveGlobalPlugin (slot, slot - 1);
        else if (result == 4) eng.moveGlobalPlugin (slot, slot + 1);
        else if (result == 5) { self.owner.closePluginEditor (g, slot); eng.removePlugin (g, slot); }
        else if (result >= 100 && result - 100 < list.size())
        {
            self.owner.closePluginEditor (g, slot);
            String err;
            if (! eng.loadPlugin (g, slot, list[result - 100], err))
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "No se pudo cargar el plugin", err);
            else
                self.owner.openPluginEditor (g, slot);
        }
        self.refresh();
        self.owner.refocus();
    });
}


//==============================================================================
namespace
{
    const int signatures[] = { 2, 3, 4, 5, 6, 7, 12 };
    const char* signatureNames[] = { "2/4", "3/4", "4/4", "5/4", "6/8", "7/8", "12/8" };
    const int countIns[] = { 0, 1, 2, 3, 4, 8 };
    const int lengths[] = { 0, 1, 2, 4, 8, 16 };
}

TempoComponent::TempoComponent (MainComponent& o, LooperEngine& e) : owner (o), engine (e)
{
    enable.setTooltip ("Activa el tempo: cuenta previa, loops a compases enteros y click (tecla C)");
    enable.onClick = [this] { engine.tempoEnabled.store (enable.getToggleState()); owner.refocus(); };

    bpm.setRange (40.0, 240.0, 1.0);
    bpm.setTextBoxStyle (Slider::TextBoxLeft, false, 48, 24);
    bpm.onValueChange = [this] { engine.bpm.store (bpm.getValue()); };

    tap.setTooltip ("Toca al ritmo para fijar el tempo (tecla T)");
    tap.onClick = [this] { engine.tapTempo(); owner.refocus(); };

    for (int i = 0; i < (int) std::size (signatures); ++i)
        signature.addItem (signatureNames[i], i + 1);
    signature.onChange = [this] { engine.beatsPerBar.store (signatures[signature.getSelectedId() - 1]); owner.refocus(); };

    for (int i = 0; i < (int) std::size (countIns); ++i)
        countIn.addItem (countIns[i] == 0 ? String ("Sin cuenta") : String (countIns[i]) + (countIns[i] == 1 ? " tiempo" : " tiempos"), i + 1);
    countIn.setTooltip ("Tiempos de click antes de grabar el primer loop. Las demas pistas arrancan en el proximo compas.");
    countIn.onChange = [this] { engine.countInBeats.store (countIns[countIn.getSelectedId() - 1]); owner.refocus(); };

    for (int i = 0; i < (int) std::size (lengths); ++i)
        length.addItem (lengths[i] == 0 ? String ("Manual") : String (lengths[i]) + (lengths[i] == 1 ? " compas" : " compases"), i + 1);
    length.setTooltip ("Manual: cerras con el pedal (se ajusta al compas mas cercano). Con un numero, el loop se cierra solo.");
    length.onChange = [this] { engine.fixedBars.store (lengths[length.getSelectedId() - 1]); owner.refocus(); };

    clickMode.addItem ("Solo la cuenta", 1 + LooperEngine::ClickCountInOnly);
    clickMode.addItem ("Cuenta y grabando", 1 + LooperEngine::ClickWhileRecording);
    clickMode.addItem ("Siempre", 1 + LooperEngine::ClickAlways);
    clickMode.onChange = [this] { engine.clickMode.store (clickMode.getSelectedId() - 1); owner.refocus(); };

    clickVol.setRange (0.0, 1.0, 0.01);
    clickVol.setTooltip ("Volumen del click (no se graba en los loops)");
    clickVol.onValueChange = [this] { engine.clickVolume.store ((float) clickVol.getValue()); };

    lockLabel.setColour (Label::textColourId, Colours_::dim);
    lockLabel.setFont (FontOptions (11.0f));

    for (Component* c : std::initializer_list<Component*> { &enable, &bpmLabel, &bpm, &tap, &sigLabel, &signature, &countLabel, &countIn,
                                                          &lenLabel, &length, &clickLabel, &clickMode, &clickVol, &lockLabel })
    {
        c->setWantsKeyboardFocus (false);
        addAndMakeVisible (c);
    }
    for (auto* l : { &bpmLabel, &sigLabel, &countLabel, &lenLabel, &clickLabel })
    {
        l->setColour (Label::textColourId, Colours_::dim);
        l->setJustificationType (Justification::centredRight);
    }
    refresh();
}

void TempoComponent::refresh()
{
    auto selectIndex = [] (ComboBox& box, const int* values, int count, int value)
    {
        for (int i = 0; i < count; ++i)
            if (values[i] == value && box.getSelectedId() != i + 1)
                box.setSelectedId (i + 1, dontSendNotification);
    };

    if (enable.getToggleState() != engine.tempoEnabled.load())
        enable.setToggleState (engine.tempoEnabled.load(), dontSendNotification);
    if (std::abs (bpm.getValue() - engine.bpm.load()) > 0.01)
        bpm.setValue (engine.bpm.load(), dontSendNotification);
    selectIndex (signature, signatures, (int) std::size (signatures), engine.beatsPerBar.load());
    selectIndex (countIn, countIns, (int) std::size (countIns), engine.countInBeats.load());
    selectIndex (length, lengths, (int) std::size (lengths), engine.fixedBars.load());
    if (clickMode.getSelectedId() != 1 + engine.clickMode.load())
        clickMode.setSelectedId (1 + engine.clickMode.load(), dontSendNotification);
    if (std::abs (clickVol.getValue() - engine.clickVolume.load()) > 0.001)
        clickVol.setValue (engine.clickVolume.load(), dontSendNotification);

    // Con loops grabados el tempo queda fijo (si no, se cruzarían las pistas).
    const bool locked = engine.isTempoLocked();
    const bool on = engine.tempoEnabled.load();
    enable.setEnabled (! locked);
    bpm.setEnabled (! locked && on);
    tap.setEnabled (! locked && on);
    signature.setEnabled (! locked && on);
    for (Component* c : std::initializer_list<Component*> { &countIn, &length, &clickMode, &clickVol })
        c->setEnabled (on);
    lockLabel.setText (locked && on ? "tempo fijo: hay loops grabados" : String(), dontSendNotification);

    const int beat = engine.getCurrentBeat();
    if (beat != lastBeat)
    {
        lastBeat = beat;
        repaint (dotsArea);
    }
}

void TempoComponent::paint (Graphics& g)
{
    g.setColour (Colours_::panel);
    g.fillRoundedRectangle (getLocalBounds().toFloat().reduced (4.0f, 0.0f), 8.0f);

    // Puntos de pulso: el 1 en azul, el resto en gris; el actual encendido.
    const int bpb = jlimit (1, 12, engine.beatsPerBar.load());
    const int beat = engine.getCurrentBeat();
    auto area = dotsArea.toFloat();
    const float d = jmin (14.0f, area.getHeight() - 6.0f, (area.getWidth() - 4.0f) / (float) bpb - 4.0f);
    float x = area.getX();
    for (int i = 0; i < bpb; ++i)
    {
        auto r = Rectangle<float> (x, area.getCentreY() - d / 2, d, d);
        const bool lit = i == beat;
        g.setColour (i == 0 ? Colours_::accent.withAlpha (lit ? 1.0f : 0.3f)
                            : Colours_::text.withAlpha (lit ? 0.95f : 0.15f));
        g.fillEllipse (r);
        x += d + 4.0f;
    }
}

void TempoComponent::resized()
{
    auto b = getLocalBounds().reduced (12, 6);
    enable.setBounds (b.removeFromLeft (110));
    bpmLabel.setBounds (b.removeFromLeft (36));
    bpm.setBounds (b.removeFromLeft (110));
    b.removeFromLeft (4);
    tap.setBounds (b.removeFromLeft (44));
    sigLabel.setBounds (b.removeFromLeft (60));
    signature.setBounds (b.removeFromLeft (66));
    countLabel.setBounds (b.removeFromLeft (56));
    countIn.setBounds (b.removeFromLeft (104));
    lenLabel.setBounds (b.removeFromLeft (50));
    length.setBounds (b.removeFromLeft (110));
    clickLabel.setBounds (b.removeFromLeft (44));
    clickMode.setBounds (b.removeFromLeft (136));
    b.removeFromLeft (6);
    clickVol.setBounds (b.removeFromLeft (70));
    b.removeFromLeft (8);
    auto right = b;
    dotsArea = right.removeFromLeft (jmin (right.getWidth(), 110));
    lockLabel.setBounds (right);
}

//==============================================================================
MainComponent::MainComponent (LooperEngine& e, PropertiesFile& p) : engine (e), props (p)
{
    for (auto* b : { &projectButton, &audioButton, &pluginsButton, &pedalsButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (*b);
    }
    projectButton.setColour (TextButton::buttonColourId, Colour (0xff2d4a6b));
    projectButton.onClick = [this] { showProjectMenu(); };
    audioButton.onClick = [this] { showAudioSettings(); };
    pluginsButton.onClick = [this] { showPluginScanner(); };
    pedalsButton.onClick = [this] { showPedalMapping(); };

    masterVolume.setSliderStyle (Slider::LinearHorizontal);
    masterVolume.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
    masterVolume.setRange (0.0, 1.5, 0.01);
    masterVolume.setValue (engine.masterVolume.load(), dontSendNotification);
    masterVolume.setDoubleClickReturnValue (true, 0.8);
    masterVolume.onValueChange = [this] { engine.masterVolume.store ((float) masterVolume.getValue()); };
    masterVolume.setWantsKeyboardFocus (false);
    addAndMakeVisible (masterVolume);
    addAndMakeVisible (masterLabel);

    projectLabel.setFont (FontOptions (16.0f, Font::bold));
    projectLabel.setColour (Label::textColourId, Colours_::accent);
    addAndMakeVisible (projectLabel);
    clockLabel.setFont (FontOptions (13.0f));
    clockLabel.setColour (Label::textColourId, Colours_::dim);
    addAndMakeVisible (clockLabel);

    helpLabel.setText ("Espacio grabar/overdub   |   S parar   |   Z deshacer   |   Supr borrar   |   1-9 / flechas pista   |   "
                       "A parar todo   |   M mute   |   T tap   |   C metronomo   |   Ctrl+S guardar",
                       dontSendNotification);
    helpLabel.setColour (Label::textColourId, Colours_::dim);
    helpLabel.setJustificationType (Justification::centred);
    addAndMakeVisible (helpLabel);

    rig = std::make_unique<GlobalRigComponent> (*this, engine);
    addAndMakeVisible (*rig);
    tempo = std::make_unique<TempoComponent> (*this, engine);
    addAndMakeVisible (*tempo);

    tracksView.setViewedComponent (&tracksContent, false);
    tracksView.setScrollBarsShown (false, true, false, true);
    tracksView.setScrollBarThickness (12);
    tracksView.setWantsKeyboardFocus (false);   // si no, se queda con las flechas
    addAndMakeVisible (tracksView);

    addTrackButton.setTooltip ("Agregar una pista (hasta " + String (LooperEngine::maxTracks) + ")");
    addTrackButton.onClick = [this] { addTrack(); };
    removeTrackButton.setTooltip ("Quitar la ultima pista");
    removeTrackButton.onClick = [this] { removeLastTrack(); };
    for (auto* b : { &addTrackButton, &removeTrackButton })
    {
        b->setWantsKeyboardFocus (false);
        addAndMakeVisible (*b);
    }
    trackCountLabel.setJustificationType (Justification::centred);
    trackCountLabel.setFont (FontOptions (13.0f));
    trackCountLabel.setColour (Label::textColourId, Colours_::dim);
    addAndMakeVisible (trackCountLabel);
    syncTracks();

    // Proyecto actual y recientes
    recentProjects.setMaxNumberOfItems (12);
    recentProjects.restoreFromString (props.getValue ("recentProjects"));
    recentProjects.removeNonExistentFiles();
    currentProject = File (props.getValue ("currentProject"));
    if (currentProject.existsAsFile())
    {
        if (auto xml = XmlDocument::parse (currentProject))
        {
            xml->removeAttribute ("selected");
            savedSnapshot = xml->toString();
        }
    }
    else
    {
        currentProject = File();
        savedSnapshot = snapshot();
    }

    engine.addChangeListener (this);
    engine.knownPlugins.addChangeListener (this);

    setWantsKeyboardFocus (true);
    setSize (1180, 700);
    updateTitle();
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    props.setValue ("currentProject", currentProject.getFullPathName());
    props.setValue ("recentProjects", recentProjects.toString());
    engine.removeChangeListener (this);
    engine.knownPlugins.removeChangeListener (this);
    closeAllPluginWindows();
}

void MainComponent::changeListenerCallback (ChangeBroadcaster* source)
{
    if (source == &engine.knownPlugins)
    {
        if (auto xml = engine.knownPlugins.createXml())
        {
            props.setValue ("knownPlugins", xml.get());
            props.saveIfNeeded();
        }
        return;
    }
    syncTracks();
    rig->refresh();
    tempo->refresh();
    for (auto* t : trackComps)
        t->refresh();
    if (std::abs (masterVolume.getValue() - engine.masterVolume.load()) > 0.001)
        masterVolume.setValue (engine.masterVolume.load(), dontSendNotification);
}

void MainComponent::timerCallback()
{
    syncTracks();
    for (auto* t : trackComps)
        t->refresh();
    rig->refresh();
    tempo->refresh();

    const double secs = engine.getMasterSeconds();
    String clock = secs <= 0.0 ? String ("Sin loop maestro") : "Loop maestro: " + String (secs, 2) + " s";
    if (engine.tempoEnabled.load())
    {
        const int bar = engine.getCurrentBar();
        const int total = engine.getLoopBars();
        if (bar < 0 && engine.anyArmed())
            clock << "   |   cuenta...";
        else if (bar >= 0)
            clock << "   |   compas " << (total > 0 ? (bar % total) + 1 : bar + 1) << (total > 0 ? "/" + String (total) : String());
    }
    clockLabel.setText (clock, dontSendNotification);

    repaint (meterArea);
    repaint (masterProgressArea);
}

void MainComponent::paint (Graphics& g)
{
    g.fillAll (Colours_::bg);

    auto m = meterArea.toFloat();
    auto drawMeter = [&g] (Rectangle<float> r, float level, const String& name)
    {
        g.setColour (Colours::black.withAlpha (0.5f));
        g.fillRoundedRectangle (r, 3.0f);
        const float db = Decibels::gainToDecibels (level, -60.0f);
        const float frac = jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f);
        g.setColour (level >= 0.99f ? Colour (0xffe04848) : (db > -6.0f ? Colour (0xffeb9a2e) : Colour (0xff45b85a)));
        g.fillRoundedRectangle (r.withWidth (r.getWidth() * frac), 3.0f);
        g.setColour (Colours_::text);
        g.setFont (FontOptions (11.0f));
        g.drawText (name, r.reduced (4.0f, 0.0f), Justification::centredLeft);
    };
    drawMeter (m.removeFromTop (m.getHeight() / 2.0f).reduced (0, 2), engine.inputLevel.load(), "IN");
    drawMeter (m.reduced (0, 2), engine.outputLevel.load(), "OUT");

    auto pa = masterProgressArea.toFloat();
    g.setColour (Colours::black.withAlpha (0.5f));
    g.fillRoundedRectangle (pa, 3.0f);
    g.setColour (Colours_::accent);
    g.fillRoundedRectangle (pa.withWidth (pa.getWidth() * (float) engine.getMasterProgress()), 3.0f);
}

void MainComponent::resized()
{
    auto b = getLocalBounds().reduced (10);
    auto top = b.removeFromTop (40);
    projectButton.setBounds (top.removeFromLeft (100).reduced (2));
    audioButton.setBounds (top.removeFromLeft (110).reduced (2));
    pluginsButton.setBounds (top.removeFromLeft (130).reduced (2));
    pedalsButton.setBounds (top.removeFromLeft (110).reduced (2));
    top.removeFromLeft (12);
    meterArea = top.removeFromRight (150).reduced (0, 2);
    top.removeFromRight (8);
    masterVolume.setBounds (top.removeFromRight (120));
    masterLabel.setBounds (top.removeFromRight (52));
    projectLabel.setBounds (top.removeFromTop (22));
    clockLabel.setBounds (top);

    b.removeFromTop (4);
    masterProgressArea = b.removeFromTop (8);
    b.removeFromTop (8);
    rig->setBounds (b.removeFromTop (44));
    b.removeFromTop (6);
    tempo->setBounds (b.removeFromTop (40));
    b.removeFromTop (8);

    helpLabel.setBounds (b.removeFromBottom (22));
    b.removeFromBottom (4);

    auto side = b.removeFromRight (40);
    addTrackButton.setBounds (side.removeFromTop (36));
    trackCountLabel.setBounds (side.removeFromTop (26));
    removeTrackButton.setBounds (side.removeFromTop (36));
    b.removeFromRight (4);
    tracksView.setBounds (b);
    layoutTracks();
}

//==============================================================================
// Pistas
void MainComponent::layoutTracks()
{
    // Se reparten el ancho; cuando ya no entran, quedan en el mínimo y aparece
    // la barra para desplazarse.
    constexpr int minWidth = 210;
    const int n = jmax (1, trackComps.size());
    const int w = jmax (minWidth, tracksView.getWidth() / n);
    const bool scrolls = w * n > tracksView.getWidth();
    const int h = tracksView.getHeight() - (scrolls ? tracksView.getScrollBarThickness() + 2 : 0);

    tracksContent.setSize (w * n, h);
    for (int i = 0; i < trackComps.size(); ++i)
        trackComps[i]->setBounds (Rectangle<int> (i * w, 0, w, h).reduced (4, 0));
    shownTrack = -1;
}

void MainComponent::syncTracks()
{
    const int n = engine.getNumTracks();
    if (trackComps.size() != n)
    {
        while (trackComps.size() > n)
            trackComps.removeLast();
        while (trackComps.size() < n)
            tracksContent.addAndMakeVisible (trackComps.add (new TrackComponent (*this, engine, trackComps.size())));

        trackCountLabel.setText (String (n) + "/" + String (LooperEngine::maxTracks), dontSendNotification);
        addTrackButton.setEnabled (n < LooperEngine::maxTracks);
        removeTrackButton.setEnabled (n > 1);
        layoutTracks();
    }

    // Traer a la vista la pista elegida (con el pedal, por ejemplo), pero solo
    // cuando cambia, para no pelear con quien esté moviendo la barra.
    const int sel = engine.getSelectedTrack();
    if (sel != shownTrack && isPositiveAndBelow (sel, trackComps.size()) && tracksView.getWidth() > 0)
    {
        shownTrack = sel;
        const int w = tracksContent.getWidth() / n;
        const int x = tracksView.getViewPositionX();
        tracksView.setViewPosition (jlimit (jmin (sel * w, (sel + 1) * w - tracksView.getWidth()), sel * w, x), 0);
    }
}

void MainComponent::addTrack()
{
    if (! engine.setNumTracks (engine.getNumTracks() + 1))
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "No se pudo agregar la pista",
                                          "No alcanza la memoria de la PC para otra pista.");
    syncTracks();
    tracksView.setViewPosition (tracksContent.getWidth(), 0);   // mostrar la nueva
    refocus();
}

void MainComponent::removeLastTrack()
{
    const int last = engine.getNumTracks() - 1;
    if (last < 1)
        return;

    SafePointer<MainComponent> safe (this);
    auto remove = [safe, last]
    {
        // Mientras estaba la pregunta pudo cambiar la cantidad (otro proyecto).
        if (safe == nullptr || safe->engine.getNumTracks() != last + 1)
            return;
        for (int s = LooperEngine::instrumentSlot; s < LooperEngine::numFxSlots; ++s)
            safe->closePluginEditor (last, s);
        safe->engine.setNumTracks (last);
        safe->syncTracks();
        safe->refocus();
    };

    if (! engine.isTrackInUse (last))
    {
        remove();
        return;
    }

    AlertWindow::showAsync (MessageBoxOptions()
                                .withIconType (MessageBoxIconType::QuestionIcon)
                                .withTitle ("Quitar pista " + String (last + 1))
                                .withMessage ("La pista " + String (last + 1) + " tiene un loop o plugins cargados. Si la quitas, se pierden.")
                                .withButton ("Quitar")
                                .withButton ("Cancelar")
                                .withAssociatedComponent (this),
                            [remove] (int r) { if (r == 1) remove(); });
}

bool MainComponent::keyPressed (const KeyPress& key)
{
    const auto c = key.getTextCharacter();
    const int code = key.getKeyCode();
    const auto mods = key.getModifiers();

    if (mods.isCommandDown())
    {
        if (code == 'S' || code == 's')      saveProject (mods.isShiftDown());
        else if (code == 'O' || code == 'o') openProjectDialog();
        else if (code == 'N' || code == 'n') newProject();
        else return false;
        return true;
    }

    if (code == KeyPress::spaceKey)                                         engine.triggerAction (Action::RecPlay);
    else if (c == 's' || c == 'S')                                          engine.triggerAction (Action::StopPlay);
    else if (c == 'z' || c == 'Z')                                          engine.triggerAction (Action::Undo);
    else if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey) engine.triggerAction (Action::Clear);
    else if (code == KeyPress::rightKey)                                    engine.triggerAction (Action::NextTrack);
    else if (code == KeyPress::leftKey)                                     engine.triggerAction (Action::PrevTrack);
    else if (c >= '1' && c <= '9')                                          engine.triggerAction (actionForTrack (c - '1'));
    else if (c == 'a' || c == 'A')                                          engine.triggerAction (Action::StopAll);
    else if (c == 'm' || c == 'M')                                          engine.triggerAction (Action::MuteSelected);
    else if (c == 't' || c == 'T')                                          engine.triggerAction (Action::TapTempo);
    else if (c == 'c' || c == 'C')                                          engine.triggerAction (Action::ToggleMetronome);
    else return false;

    return true;
}

//==============================================================================
// Proyectos
File MainComponent::projectsFolder() const
{
    auto dir = File::getSpecialLocation (File::userDocumentsDirectory).getChildFile ("LoopHost").getChildFile ("Proyectos");
    dir.createDirectory();
    return dir;
}

String MainComponent::snapshot()
{
    auto xml = engine.createStateXml();
    xml->removeAttribute ("selected");
    return xml->toString();
}

void MainComponent::markSaved()
{
    savedSnapshot = snapshot();
    props.setValue ("currentProject", currentProject.getFullPathName());
    props.setValue ("recentProjects", recentProjects.toString());
    props.saveIfNeeded();
    updateTitle();
}

void MainComponent::updateTitle()
{
    const auto name = currentProject == File() ? String ("Sin proyecto") : currentProject.getFileNameWithoutExtension();
    projectLabel.setText (name, dontSendNotification);
    if (auto* w = findParentComponentOfClass<DocumentWindow>())
        w->setName ("LoopHost - " + name);
}

void MainComponent::showProjectMenu()
{
    PopupMenu menu;
    menu.addItem (1, "Nuevo proyecto (Ctrl+N)");
    menu.addItem (2, "Abrir... (Ctrl+O)");
    menu.addItem (3, "Guardar (Ctrl+S)");
    menu.addItem (4, "Guardar como... (Ctrl+Shift+S)");
    menu.addSeparator();

    PopupMenu recent;
    recentProjects.createPopupMenuItems (recent, 100, true, true);
    menu.addSubMenu ("Recientes", recent, recentProjects.getNumFiles() > 0);
    menu.addItem (5, "Abrir carpeta de proyectos");

    SafePointer<MainComponent> safe (this);
    menu.showMenuAsync (PopupMenu::Options().withTargetComponent (&projectButton), [safe] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& self = *safe;
        if (r == 1)      self.newProject();
        else if (r == 2) self.openProjectDialog();
        else if (r == 3) self.saveProject (false);
        else if (r == 4) self.saveProject (true);
        else if (r == 5) self.projectsFolder().startAsProcess();
        else if (r >= 100)
            self.openProjectFile (self.recentProjects.getFile (r - 100));
    });
}

void MainComponent::confirmDiscard (std::function<void()> then)
{
    if (snapshot() == savedSnapshot)
    {
        then();
        return;
    }

    auto opts = MessageBoxOptions()
                    .withIconType (MessageBoxIconType::QuestionIcon)
                    .withTitle ("Cambios sin guardar")
                    .withMessage ("El proyecto \"" + projectLabel.getText() + "\" tiene cambios sin guardar. Queres guardarlos?")
                    .withButton ("Guardar")
                    .withButton ("No guardar")
                    .withButton ("Cancelar")
                    .withAssociatedComponent (this);

    SafePointer<MainComponent> safe (this);
    AlertWindow::showAsync (opts, [safe, then] (int r)
    {
        if (safe == nullptr) return;
        if (r == 1)          // Guardar
        {
            if (safe->currentProject == File())
            {
                safe->saveProject (true);   // "Guardar como" es asincrónico: el usuario repite la acción después
                return;
            }
            safe->writeProject (safe->currentProject);
            then();
        }
        else if (r == 2)     // No guardar
            then();
    });
}

void MainComponent::newProject()
{
    confirmDiscard ([this]
    {
        closeAllPluginWindows();
        engine.clearAllLoops();
        engine.resetSetup();
        currentProject = File();
        markSaved();
        refocus();
    });
}

void MainComponent::openProjectDialog()
{
    chooser = std::make_unique<FileChooser> ("Abrir proyecto", projectsFolder(), "*.loophost");
    chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f.existsAsFile())
            openProjectFile (f);
    });
}

void MainComponent::openProjectFile (const File& f)
{
    if (! f.existsAsFile())
    {
        recentProjects.removeFile (f);
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Proyecto", "No encuentro " + f.getFullPathName());
        return;
    }
    confirmDiscard ([this, f] { loadProjectNow (f); });
}

void MainComponent::loadProjectNow (const File& f)
{
    closeAllPluginWindows();
    String err;
    StringArray failed;
    MouseCursor::showWaitCursor();
    const bool ok = engine.loadProject (f, err, failed);
    MouseCursor::hideWaitCursor();

    if (! ok)
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "No se pudo abrir el proyecto", err);
        return;
    }

    currentProject = f;
    recentProjects.addFile (f);
    masterVolume.setValue (engine.masterVolume.load(), dontSendNotification);
    markSaved();

    if (! failed.isEmpty())
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Algunos plugins no se cargaron",
                                          "No se pudieron cargar:\n\n" + failed.joinIntoString ("\n")
                                              + "\n\nRevisa que esten instalados y escaneados.");
    refocus();
}

void MainComponent::writeProject (const File& f)
{
    String err;
    if (! engine.saveProject (f, err))
    {
        AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "No se pudo guardar", err);
        return;
    }
    currentProject = f;
    recentProjects.addFile (f);
    markSaved();
}

void MainComponent::saveProject (bool saveAs)
{
    if (! saveAs && currentProject != File())
    {
        writeProject (currentProject);
        return;
    }

    auto suggested = currentProject != File() ? currentProject : projectsFolder().getChildFile ("Nuevo proyecto.loophost");
    chooser = std::make_unique<FileChooser> ("Guardar proyecto", suggested, "*.loophost");
    chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles
                              | FileBrowserComponent::warnAboutOverwriting,
                          [this] (const FileChooser& fc)
    {
        auto f = fc.getResult();
        if (f == File())
            return;
        if (! f.hasFileExtension ("loophost"))
            f = f.withFileExtension ("loophost");
        writeProject (f);
        refocus();
    });
}

//==============================================================================
void MainComponent::openPluginEditor (int track, int slot)
{
    auto* p = engine.getPlugin (track, slot);
    if (p == nullptr)
        return;

    if (auto it = pluginWindows.find (p); it != pluginWindows.end())
    {
        it->second->toFront (true);
        return;
    }

    pluginWindows[p] = std::make_unique<PluginWindow> (*p, [this, p]
    {
        MessageManager::callAsync ([this, p] { pluginWindows.erase (p); });
    });
}

void MainComponent::closePluginEditor (int track, int slot)
{
    if (auto* p = engine.getPlugin (track, slot))
        pluginWindows.erase (p);
}

void MainComponent::closeAllPluginWindows()
{
    pluginWindows.clear();
}

void MainComponent::showPluginScanner()
{
    auto deadMansPedal = props.getFile().getSiblingFile ("PluginsQueFallaron.txt");
    auto* list = new PluginListComponent (engine.formatManager, engine.knownPlugins, deadMansPedal, &props, false);
    list->setSize (700, 500);

    DialogWindow::LaunchOptions o;
    o.content.setOwned (list);
    o.dialogTitle = "Plugins VST3 (usa \"Options... > Scan for new or updated VST3 plug-ins\")";
    o.dialogBackgroundColour = Colours_::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

void MainComponent::showAudioSettings()
{
    DialogWindow::LaunchOptions o;
    o.content.setOwned (new AudioSettingsComponent (engine));
    o.dialogTitle = "Audio / MIDI";
    o.dialogBackgroundColour = Colours_::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

void MainComponent::showPedalMapping()
{
    DialogWindow::LaunchOptions o;
    o.content.setOwned (new PedalMapComponent (engine));
    o.dialogTitle = "Pedales MIDI (M-Vave Chocolate u otro controlador)";
    o.dialogBackgroundColour = Colours_::panel;
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = false;
    o.launchAsync();
}
