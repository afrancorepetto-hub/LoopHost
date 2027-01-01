#pragma once

#include "LooperEngine.h"
#include <map>

//==============================================================================
// Ventana flotante con el editor de un plugin.
class PluginWindow : public juce::DocumentWindow
{
public:
    PluginWindow (juce::AudioPluginInstance& p, std::function<void()> onClose);
    void closeButtonPressed() override;

private:
    std::function<void()> closeCallback;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginWindow)
};

class MainComponent;

//==============================================================================
class TrackComponent : public juce::Component
{
public:
    TrackComponent (MainComponent& owner, LooperEngine& engine, int index);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void refresh();

private:
    void showSlotMenu (int slot);

    MainComponent& owner;
    LooperEngine& engine;
    const int index;

    juce::Label title, stateLabel;
    juce::ComboBox inputBox;
    juce::ToggleButton useRigButton { "Usar rig global" };
    juce::TextButton instrumentButton;
    std::array<juce::TextButton, LooperEngine::numFxSlots> fxButtons;
    juce::TextButton recButton { "Grabar" }, stopButton { "Parar" }, undoButton { "Deshacer" }, clearButton { "Borrar" };
    juce::Slider volume;
    juce::ToggleButton muteButton { "Mute" };
    juce::Rectangle<int> progressArea;
    float progress = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TrackComponent)
};

//==============================================================================
// Rig de guitarra global: cadena de efectos ilimitada antes de las pistas.
class GlobalRigComponent : public juce::Component
{
public:
    GlobalRigComponent (MainComponent& owner, LooperEngine& engine);

    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    void showSlotMenu (int slot);
    void showAddMenu();
    void layoutButtons();

    MainComponent& owner;
    LooperEngine& engine;
    juce::Label title { {}, "Rig global" };
    juce::Viewport viewport;
    juce::Component content;
    juce::OwnedArray<juce::TextButton> slotButtons;
    juce::TextButton addButton { "+ Agregar efecto" };
    juce::ToggleButton midiFxButton { "MIDI a efectos" };
    juce::StringArray lastNames;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlobalRigComponent)
};

//==============================================================================
// Barra de tempo: metrónomo, BPM, tap, compás, cuenta previa y largo fijo.
class TempoComponent : public juce::Component
{
public:
    TempoComponent (MainComponent& owner, LooperEngine& engine);

    void paint (juce::Graphics&) override;
    void resized() override;
    void refresh();

private:
    MainComponent& owner;
    LooperEngine& engine;
    juce::ToggleButton enable { "Metronomo" };
    juce::Label bpmLabel { {}, "BPM" }, sigLabel { {}, "Compas" }, countLabel { {}, "Cuenta" },
                lenLabel { {}, "Largo" }, clickLabel { {}, "Click" }, lockLabel;
    juce::Slider bpm { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };
    juce::TextButton tap { "Tap" };
    juce::ComboBox signature, countIn, length, clickMode;
    juce::Slider clickVol { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::Rectangle<int> dotsArea;
    int lastBeat = -2;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TempoComponent)
};

//==============================================================================
class MainComponent : public juce::Component,
                      private juce::Timer,
                      private juce::ChangeListener
{
public:
    MainComponent (LooperEngine& engine, juce::PropertiesFile& props);
    ~MainComponent() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void parentHierarchyChanged() override { updateTitle(); }

    void addTrack();
    void removeLastTrack();               // pregunta si tiene algo
    void openPluginEditor (int track, int slot);
    void closePluginEditor (int track, int slot);
    void closeAllPluginWindows();
    void showPluginScanner();
    void refocus() { grabKeyboardFocus(); }

    // Proyectos
    void openProjectFile (const juce::File& f);   // pregunta si hay cambios sin guardar

private:
    void timerCallback() override;
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void showAudioSettings();
    void showPedalMapping();

    void showProjectMenu();
    void newProject();
    void openProjectDialog();
    void saveProject (bool saveAs);
    void loadProjectNow (const juce::File& f);
    void writeProject (const juce::File& f);
    void confirmDiscard (std::function<void()> then);
    juce::String snapshot();
    void syncTracks();                    // que haya un panel por pista del motor
    void layoutTracks();
    void markSaved();
    void updateTitle();
    juce::File projectsFolder() const;

    LooperEngine& engine;
    juce::PropertiesFile& props;

    juce::TextButton projectButton { "Proyecto" }, audioButton { "Audio / MIDI" },
                     pluginsButton { "Escanear plugins" }, pedalsButton { "Pedales MIDI" };
    juce::Slider masterVolume;
    juce::Label masterLabel { {}, "Master" }, clockLabel, projectLabel, helpLabel;
    juce::Rectangle<int> meterArea, masterProgressArea;

    std::unique_ptr<GlobalRigComponent> rig;
    std::unique_ptr<TempoComponent> tempo;
    juce::Viewport tracksView;             // con muchas pistas, se desplaza de costado
    juce::Component tracksContent;
    juce::OwnedArray<TrackComponent> trackComps;
    juce::TextButton addTrackButton { "+" }, removeTrackButton { "-" };
    juce::Label trackCountLabel;
    int shownTrack = -1;                   // última pista que se trajo a la vista
    std::map<juce::AudioPluginInstance*, std::unique_ptr<PluginWindow>> pluginWindows;

    juce::File currentProject;
    juce::String savedSnapshot;
    juce::RecentlyOpenedFilesList recentProjects;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::TooltipWindow tooltipWindow { this, 600 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

// Menú con los plugins escaneados (instrumentos o efectos) agrupados por fabricante.
juce::PopupMenu buildPluginMenu (LooperEngine& engine, bool instruments, int firstId,
                                 juce::Array<juce::PluginDescription>& outList);
