#include "MainComponent.h"

using namespace juce;

class LoopHostApplication : public JUCEApplication
{
public:
    const String getApplicationName() override    { return "LoopHost"; }
    const String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override    { return false; }

    void initialise (const String& commandLine) override
    {
        PropertiesFile::Options opts;
        opts.applicationName = "LoopHost";
        opts.filenameSuffix = "settings";
       #if JUCE_LINUX
        opts.folderName = ".config/LoopHost";
       #else
        opts.folderName = "LoopHost";   // Windows: %APPDATA%\\LoopHost
       #endif
        opts.osxLibrarySubFolder = "Application Support";
        opts.storageFormat = PropertiesFile::storeAsXML;
        appProperties.setStorageParameters (opts);

        LookAndFeel::getDefaultLookAndFeel().setColour (ResizableWindow::backgroundColourId, Colour (0xff1c1e22));

        engine = std::make_unique<LooperEngine>();
        engine->initialise (*appProperties.getUserSettings());
        mainWindow = std::make_unique<MainWindow> (*engine, *appProperties.getUserSettings());
        openFromCommandLine (commandLine);
    }

    // Doble clic sobre un .loophost (o arrastrarlo al .exe) abre ese proyecto.
    void anotherInstanceStarted (const String& commandLine) override { openFromCommandLine (commandLine); }

    void openFromCommandLine (const String& commandLine)
    {
        auto path = commandLine.unquoted().trim();
        if (path.isEmpty() || mainWindow == nullptr)
            return;
        File f (path);
        if (f.existsAsFile() && f.hasFileExtension ("loophost"))
            if (auto* mc = dynamic_cast<MainComponent*> (mainWindow->getContentComponent()))
                mc->openProjectFile (f);
    }

    void shutdown() override
    {
        mainWindow = nullptr;   // cierra primero las ventanas de plugins
        if (engine) engine->shutdown();
        engine = nullptr;
        appProperties.closeFiles();
    }

    void systemRequestedQuit() override { quit(); }

    class MainWindow : public DocumentWindow
    {
    public:
        MainWindow (LooperEngine& e, PropertiesFile& p)
            : DocumentWindow ("LoopHost - looper con VST", Colour (0xff1c1e22), DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainComponent (e, p), true);
            setResizable (true, true);
            setResizeLimits (1120, 680, 3000, 2000);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
            if (auto* c = getContentComponent())
                c->grabKeyboardFocus();
        }

        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }

    private:
        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
    };

private:
    ApplicationProperties appProperties;
    std::unique_ptr<LooperEngine> engine;
    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION (LoopHostApplication)
