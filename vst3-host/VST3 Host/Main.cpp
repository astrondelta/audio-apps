// VST3 Host: a mono (default) or stereo input -> VST3 -> stereo output.
#include <juce_audio_utils/juce_audio_utils.h>
#include <iostream>
using namespace juce;

//==============================================================================
/** Owns the plugin and runs it. Touch from the message thread, except the device callbacks. */
class Engine : public AudioIODeviceCallback
{
public:
    enum class Mode { none, oneToTwo, twoToTwo, other };

    /** Asks for the layout matching the input (1->2 or 2->2), then the other one, then 0->2 (instruments),
        and otherwise keeps the plugin's own layout. */
    static Mode negotiate (AudioPluginInstance& p, bool stereoIn)
    {
        const auto mono = AudioChannelSet::mono(), stereo = AudioChannelSet::stereo();

        auto attempt = [&p] (const AudioChannelSet& in, const AudioChannelSet& out, bool disableAux)
        {
            auto l = p.getBusesLayout();
            if (l.outputBuses.isEmpty()) return false;
            if (l.inputBuses.isEmpty() && in.size() > 0) return false;
            if (! l.inputBuses.isEmpty()) l.inputBuses.getReference (0) = in;
            l.outputBuses.getReference (0) = out;
            if (disableAux)
            {
                for (int i = 1; i < l.inputBuses.size(); ++i)  l.inputBuses.getReference (i)  = AudioChannelSet::disabled();
                for (int i = 1; i < l.outputBuses.size(); ++i) l.outputBuses.getReference (i) = AudioChannelSet::disabled();
            }
            p.setBusesLayout (l);
            return p.getMainBusNumInputChannels() == in.size()
                && p.getMainBusNumOutputChannels() == out.size(); // trust the result, not the return value
        };

        for (bool wide : { stereoIn, ! stereoIn })
            for (bool disableAux : { true, false })
                if (attempt (wide ? stereo : mono, stereo, disableAux))
                    return wide ? Mode::twoToTwo : Mode::oneToTwo;
        for (bool disableAux : { true, false })
            if (attempt (AudioChannelSet::disabled(), stereo, disableAux)) return Mode::other;
        return Mode::other;
    }

    void setPlugin (std::unique_ptr<AudioPluginInstance> p)
    {
        mode = Mode::none;
        if (p != nullptr)
        {
            mode = negotiate (*p, stereoIn.load());
            prepare (*p);
        }
        {
            const SpinLock::ScopedLockType sl (lock);
            std::swap (plugin, p);
            work.setSize (jmax (2, plugin ? jmax (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()) : 2), blockSize);
        }
        if (p != nullptr) p->releaseResources(); // the old one
    }

    /** Switches between mono and stereo input, renegotiating the loaded plugin. Audio is silent meanwhile. */
    void setStereoInput (bool b)
    {
        const SpinLock::ScopedLockType sl (lock);
        stereoIn = b;
        if (plugin == nullptr) return;
        plugin->releaseResources();
        mode = negotiate (*plugin, b);
        work.setSize (jmax (2, plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()), blockSize);
        prepare (*plugin);
    }

    AudioPluginInstance* getPlugin() const { return plugin.get(); }
    Mode getMode() const { return mode; }

    String describe() const
    {
        if (plugin == nullptr) return String ("No plugin loaded (dry ") + (stereoIn ? "stereo" : "mono") + " signal passes through)";
        const auto io = String (plugin->getMainBusNumInputChannels()) + " in, "
                      + String (plugin->getMainBusNumOutputChannels()) + " out";
        switch (mode)
        {
            case Mode::oneToTwo: return stereoIn ? "Plugin refused 2 in, 2 out. Mixing stereo down to its one input (" + io + ")"
                                                 : "True mono to stereo (" + io + ")";
            case Mode::twoToTwo: return stereoIn ? "Stereo to stereo (" + io + ")"
                                                 : "Plugin refused 1 in, 2 out. Copying mono to both inputs (" + io + ")";
            default:                   return "Using the plugin's own layout (" + io + ")";
        }
    }

    bool matchesInput() const { return mode == (stereoIn ? Mode::twoToTwo : Mode::oneToTwo); }

    /** Runs up to blockSize samples. inL may be null; inR is only used for stereo input. */
    void process (const float* inL, const float* inR, float* outL, float* outR, int n)
    {
        const SpinLock::ScopedTryLockType sl (lock);
        if (! sl.isLocked() || n > work.getNumSamples()) { FloatVectorOperations::clear (outL, n); FloatVectorOperations::clear (outR, n); return; }

        AudioBuffer<float> buf (work.getArrayOfWritePointers(), work.getNumChannels(), n);
        buf.clear();
        const int wanted = plugin ? plugin->getMainBusNumInputChannels() : 2;
        const bool st = stereoIn.load();
        auto feed = [&] (int channels)
        {
            for (int c = 0; c < channels; ++c)
            {
                if (! st) { if (inL) buf.copyFrom (c, 0, inL, n); }
                else if (channels == 1) // stereo into a one-input plugin: average
                {
                    if (inL) buf.addFrom (c, 0, inL, n, 0.5f);
                    if (inR) buf.addFrom (c, 0, inR, n, 0.5f);
                }
                else if (auto* src = c == 0 ? inL : c == 1 ? inR : nullptr) buf.copyFrom (c, 0, src, n);
            }
        };
        const bool skip = plugin != nullptr && bypass.load();
        feed (skip ? 2 : wanted);

        int outs = 2;
        if (plugin != nullptr)
        {
            midi.clear();
            const ScopedLock pl (plugin->getCallbackLock());
            if (plugin->isSuspended()) buf.clear();
            else if (! skip)
            {
                plugin->processBlock (buf, midi);
                outs = plugin->getMainBusNumOutputChannels();
            }
        }
        const float* l = outs > 0 ? buf.getReadPointer (0) : nullptr;
        const float* r = outs > 1 ? buf.getReadPointer (1) : l;
        for (int i = 0; i < n; ++i)
        {
            const float a = l ? l[i] : 0.0f, b = r ? r[i] : 0.0f;
            outL[i] = std::isfinite (a) ? a : 0.0f;
            outR[i] = std::isfinite (b) ? b : 0.0f;
        }
    }

    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut,
                                           int n, const AudioIODeviceCallbackContext&) override
    {
        ScopedNoDenormals noDenormals;
        const int ch = inputChannel.load();
        const int ch2 = inputChannelR.load();
        const float* src  = ch >= 0 && ch < numIn ? in[ch] : nullptr;
        const float* src2 = stereoIn.load() && ch2 >= 0 && ch2 < numIn ? in[ch2] : nullptr;
        const float g = gain.load();
        const bool mute = muted.load();

        for (int pos = 0; pos < n;)
        {
            const int len = jmin (n - pos, scratch.getNumSamples());
            if (len <= 0) break;
            auto* m = scratch.getWritePointer (0);
            auto* l = scratch.getWritePointer (1);
            auto* r = scratch.getWritePointer (2);
            if (src) FloatVectorOperations::copyWithMultiply (m, src + pos, g, len);
            else     FloatVectorOperations::clear (m, len);
            auto* m2 = scratch.getWritePointer (3);
            if (src2) FloatVectorOperations::copyWithMultiply (m2, src2 + pos, g, len);
            else      FloatVectorOperations::clear (m2, len);
            peak (inPeak, m, len);
            peak (inPeak, m2, len);
            process (m, m2, l, r, len);
            if (mute) { FloatVectorOperations::clear (l, len); FloatVectorOperations::clear (r, len); }
            peak (lPeak, l, len);
            peak (rPeak, r, len);
            if (numOut == 1 && out[0] != nullptr) // a mono output device gets the average
            {
                for (int i = 0; i < len; ++i) out[0][pos + i] = 0.5f * (l[i] + r[i]);
            }
            else
            {
                if (numOut > 0 && out[0]) FloatVectorOperations::copy (out[0] + pos, l, len);
                if (numOut > 1 && out[1]) FloatVectorOperations::copy (out[1] + pos, r, len);
            }
            for (int c = 2; c < numOut; ++c) if (out[c]) FloatVectorOperations::clear (out[c] + pos, len);
            pos += len;
        }
    }

    void audioDeviceAboutToStart (AudioIODevice* d) override { configure (d->getCurrentSampleRate(), d->getCurrentBufferSizeSamples()); }
    void audioDeviceStopped() override {}

    void configure (double sr, int block)
    {
        const SpinLock::ScopedLockType sl (lock);
        sampleRate = sr; blockSize = jmax (1, block);
        scratch.setSize (4, blockSize);
        work.setSize (work.getNumChannels(), blockSize);
        if (plugin) { plugin->releaseResources(); prepare (*plugin); }
    }

    std::atomic<int> inputChannel { 0 }, inputChannelR { 1 };
    std::atomic<bool> stereoIn { false };
    std::atomic<float> gain { 1.0f }, inPeak { 0 }, lPeak { 0 }, rPeak { 0 };
    std::atomic<bool> muted { true }, bypass { false };
    double sampleRate = 48000; int blockSize = 512;

private:
    void prepare (AudioPluginInstance& p)
    {
        p.setRateAndBufferSizeDetails (sampleRate, blockSize);
        p.prepareToPlay (sampleRate, blockSize);
    }
    static void peak (std::atomic<float>& a, const float* d, int n)
    {
        const auto r = FloatVectorOperations::findMinAndMax (d, n);
        const auto v = jmax (std::abs (r.getStart()), std::abs (r.getEnd()));
        if (v > a.load()) a.store (v);
    }
    SpinLock lock;
    std::unique_ptr<AudioPluginInstance> plugin;
    AudioBuffer<float> work { 2, 512 }, scratch { 4, 512 };
    MidiBuffer midi;
    Mode mode = Mode::none;
};

//==============================================================================
struct EditorWindow : public DocumentWindow
{
    EditorWindow (AudioPluginInstance& p, std::function<void()> closed)
        : DocumentWindow (p.getName(), Colours::black, closeButton | minimiseButton), onClose (std::move (closed))
    {
        setUsingNativeTitleBar (true);
        auto* ed = p.createEditorIfNeeded();
        if (ed == nullptr) ed = new GenericAudioProcessorEditor (p);
        const bool canResize = ed->isResizable();
        setContentOwned (ed, true);
        setResizable (canResize, false);
        centreWithSize (getWidth(), getHeight());
        setVisible (true);
    }
    ~EditorWindow() override { clearContentComponent(); }
    void closeButtonPressed() override { MessageManager::callAsync (onClose); }
    std::function<void()> onClose;
};

struct Meter : public Component
{
    void set (std::atomic<float>& a) { level = jmax (a.exchange (0.0f), level * 0.85f); repaint(); }
    void paint (Graphics& g) override
    {
        g.setColour (Colour (0xff15181c)); g.fillRoundedRectangle (getLocalBounds().toFloat(), 3);
        const auto db = Decibels::gainToDecibels (level, -60.0f);
        g.setColour (db > -0.1f ? Colours::red : db > -6 ? Colours::orange : Colour (0xff42c983));
        g.fillRoundedRectangle (getLocalBounds().toFloat().withWidth ((float) getWidth() * jlimit (0.0f, 1.0f, (db + 60) / 60)), 3);
    }
    float level = 0;
};

//==============================================================================
class MainView : public Component, private Timer, private ChangeListener
{
public:
    MainView()
    {
        PropertiesFile::Options o;
        o.applicationName = "VST3 Host"; o.filenameSuffix = "settings";
        o.folderName = "VST3 Host"; o.osxLibrarySubFolder = "Application Support";
        props.setStorageParameters (o);
        formats.addFormat (std::make_unique<VST3PluginFormat>());

        for (auto* c : std::initializer_list<Component*> { &load, &edit, &unload, &audio, &name, &status, &device, &modeL, &modeBox, &input, &inputR, &gain,
                                                           &mute, &bypass, &inL, &gainL, &mi, &ml, &mr, &lIn, &lL, &lR })
            addAndMakeVisible (c);
        name.setFont (FontOptions (22.0f, Font::bold));
        device.setColour (Label::textColourId, Colours::grey);
        gain.setRange (-40, 24, 0.1); gain.setValue (0); gain.setDoubleClickReturnValue (true, 0);
        gain.setTextValueSuffix (" dB"); gain.setTextBoxStyle (Slider::TextBoxRight, false, 80, 24);
        gain.onValueChange = [this] { engine.gain = Decibels::decibelsToGain ((float) gain.getValue()); };
        mute.setToggleState (true, dontSendNotification);
        mute.onClick   = [this] { engine.muted = mute.getToggleState(); };
        bypass.onClick = [this] { engine.bypass = bypass.getToggleState(); };
        modeBox.addItem ("Mono", 1); modeBox.addItem ("Stereo", 2);
        modeBox.setSelectedId (1, dontSendNotification); // always starts in mono
        inputR.setVisible (false);
        modeBox.onChange = [this]
        {
            const bool st = modeBox.getSelectedId() == 2;
            if (st && input.getNumItems() > 1 && inputR.getSelectedId() == input.getSelectedId())
                inputR.setSelectedId (input.getSelectedId() < input.getNumItems() ? input.getSelectedId() + 1 : 1);
            engine.setStereoInput (st);
            inputR.setVisible (st);
            resized(); refreshPlugin();
            if (st && input.getNumItems() < 2) error ("Only one input channel is active, so both sides will use it. Turn on a second one in Audio settings.");
        };
        inputR.onChange = [this] { engine.inputChannelR = inputR.getSelectedId() - 1; };
        input.onChange = [this] { engine.inputChannel = input.getSelectedId() - 1; };
        load.onClick   = [this] { showPluginMenu(); };
        edit.onClick   = [this] { openEditor(); };
        unload.onClick = [this] { setPlugin (nullptr); };
        audio.onClick  = [this] { showAudioSettings(); };

        setSize (600, 430);
        setPlugin (nullptr);
        devices.addChangeListener (this);
        auto start = [safe = SafePointer<MainView> (this)] (bool granted) { if (safe) safe->startAudio (granted); };
        RuntimePermissions::request (RuntimePermissions::recordAudio, start);
        startTimerHz (30);
    }

    ~MainView() override
    {
        stopTimer();
        devices.removeChangeListener (this);
        devices.removeAudioCallback (&engine);
        editor.reset();
        engine.setPlugin (nullptr);
        devices.closeAudioDevice();
    }

    void paint (Graphics& g) override { g.fillAll (Colour (0xff24282e)); }
    void resized() override
    {
        auto r = getLocalBounds().reduced (20);
        auto row = [&r] (int h, int gap = 10) { auto x = r.removeFromTop (h); r.removeFromTop (gap); return x; };
        auto b = row (32, 14);
        const int bw = (b.getWidth() - 24) / 4;
        for (auto* x : { &load, &edit, &unload, &audio }) { x->setBounds (b.removeFromLeft (bw)); b.removeFromLeft (8); }
        name.setBounds (row (28, 2)); status.setBounds (row (24, 2)); device.setBounds (row (22, 14));
        auto md = row (28); modeL.setBounds (md.removeFromLeft (90)); modeBox.setBounds (md.removeFromLeft (150));
        auto a = row (28);  inL.setBounds (a.removeFromLeft (90));
        if (inputR.isVisible()) { input.setBounds (a.removeFromLeft (a.getWidth() / 2 - 4)); a.removeFromLeft (8); inputR.setBounds (a); }
        else input.setBounds (a);
        auto c = row (28);  gainL.setBounds (c.removeFromLeft (90)); gain.setBounds (c);
        auto t = row (28);  t.removeFromLeft (90); mute.setBounds (t.removeFromLeft (150)); bypass.setBounds (t);
        for (auto p : { std::make_pair (&lIn, &mi), std::make_pair (&lL, &ml), std::make_pair (&lR, &mr) })
        { auto m = row (16, 7); p.first->setBounds (m.removeFromLeft (90)); p.second->setBounds (m); }
    }

private:
    void startAudio (bool granted)
    {
        auto xml = props.getUserSettings()->getXmlValue ("audio");
        const auto err = devices.initialise (granted ? 256 : 0, 2, xml.get(), true);
        devices.addAudioCallback (&engine);
        if (! granted) error ("Microphone access is off. Turn it on in System Settings > Privacy & Security > Microphone, then reopen the app.");
        else if (err.isNotEmpty()) error (err);
        refreshDevice();
    }
    void changeListenerCallback (ChangeBroadcaster*) override
    {
        if (auto xml = devices.createStateXml()) props.getUserSettings()->setValue ("audio", xml.get());
        refreshDevice();
    }
    void refreshDevice()
    {
        const int old = jmax (1, input.getSelectedId()), oldR = jmax (2, inputR.getSelectedId());
        input.clear (dontSendNotification); inputR.clear (dontSendNotification);
        if (auto* d = devices.getCurrentAudioDevice())
        {
            device.setText (d->getName() + "   " + String (d->getCurrentSampleRate() / 1000.0, 1) + " kHz   "
                            + String (d->getCurrentBufferSizeSamples()) + " samples", dontSendNotification);
            const auto names = d->getInputChannelNames(); const auto active = d->getActiveInputChannels();
            int id = 0; // callback channels are the active ones, in order
            for (int i = 0; i < names.size(); ++i) if (active[i]) { ++id; for (auto* b : { &input, &inputR }) b->addItem (String (i + 1) + ": " + names[i], id); }
            input.setSelectedId (old <= id ? old : 1, dontSendNotification);
            inputR.setSelectedId (oldR <= id ? oldR : jmin (2, id), dontSendNotification);
        }
        else device.setText ("No audio device", dontSendNotification);
        engine.inputChannel = input.getSelectedId() - 1;
        engine.inputChannelR = inputR.getSelectedId() - 1;
    }
    void showAudioSettings()
    {
        auto c = std::make_unique<AudioDeviceSelectorComponent> (devices, 1, 256, 2, 2, false, false, false, false);
        c->setSize (520, 460);
        DialogWindow::LaunchOptions o;
        o.content.setOwned (c.release()); o.dialogTitle = "Audio settings"; o.useNativeTitleBar = true; o.resizable = false;
        o.dialogBackgroundColour = Colour (0xff24282e);
        o.launchAsync();
    }

    static void addFolder (PopupMenu& menu, const File& dir, Array<File>& files)
    {
        auto kids = dir.findChildFiles (File::findFilesAndDirectories | File::ignoreHiddenFiles, false);
        kids.sort();
        for (auto& f : kids)
        {
            if (f.hasFileExtension ("vst3")) { files.add (f); menu.addItem (files.size(), f.getFileNameWithoutExtension()); }
            else if (f.isDirectory())
            {
                PopupMenu sub; addFolder (sub, f, files);
                if (sub.getNumItems() > 0) menu.addSubMenu (f.getFileName(), sub);
            }
        }
    }
    void showPluginMenu()
    {
        PopupMenu m; auto files = std::make_shared<Array<File>>();
        m.addItem (-1, "Choose a file...");
        m.addSeparator();
        addFolder (m, File ("/Library/Audio/Plug-Ins/VST3"), *files);
        addFolder (m, File ("~/Library/Audio/Plug-Ins/VST3"), *files);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (load), [this, files, safe = SafePointer<MainView> (this)] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r > 0) { openFile ((*files)[r - 1]); return; }
            chooser = std::make_unique<FileChooser> ("Choose a VST3", File ("/Library/Audio/Plug-Ins/VST3"), "*.vst3");
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                  [this] (const FileChooser& fc) { if (fc.getResult().exists()) openFile (fc.getResult()); });
        });
    }
    void openFile (const File& f)
    {
        OwnedArray<PluginDescription> found;
        formats.getFormat (0)->findAllTypesForFile (found, f.getFullPathName());
        if (found.isEmpty()) { error ("No usable plugin was found in " + f.getFileName() + ". It may be Intel-only or not licensed."); return; }
        if (found.size() == 1) { create (*found[0]); return; }
        PopupMenu m; auto list = std::make_shared<Array<PluginDescription>>();
        for (auto* d : found) { list->add (*d); m.addItem (list->size(), d->name); } // one file can hold many plugins
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (load), [safe = SafePointer<MainView> (this), list] (int r)
        { if (safe && r > 0) safe->create ((*list)[r - 1]); });
    }
    void create (const PluginDescription& d)
    {
        status.setText ("Loading " + d.name + "...", dontSendNotification);
        formats.createPluginInstanceAsync (d, engine.sampleRate, engine.blockSize,
            [safe = SafePointer<MainView> (this)] (std::unique_ptr<AudioPluginInstance> p, const String& err)
            {
                if (safe == nullptr) return;
                if (p == nullptr) { safe->error ("The plugin did not load: " + err); safe->refreshPlugin(); return; }
                safe->setPlugin (std::move (p));
                safe->openEditor();
            });
    }
    void setPlugin (std::unique_ptr<AudioPluginInstance> p)
    {
        editor.reset(); // the editor must go before its plugin
        engine.setPlugin (std::move (p));
        refreshPlugin();
    }
    void refreshPlugin()
    {
        auto* p = engine.getPlugin();
        name.setText (p ? p->getName() : "VST3 Host", dontSendNotification);
        status.setText (engine.describe(), dontSendNotification);
        status.setColour (Label::textColourId, engine.matchesInput() ? Colour (0xff42c983) : Colours::lightgrey);
        edit.setEnabled (p != nullptr); unload.setEnabled (p != nullptr); bypass.setEnabled (p != nullptr);
    }
    void openEditor()
    {
        if (editor) { editor->toFront (true); return; }
        if (auto* p = engine.getPlugin())
            editor = std::make_unique<EditorWindow> (*p, [safe = SafePointer<MainView> (this)] { if (safe) safe->editor.reset(); });
    }
    void error (const String& s) { AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "VST3 Host", s); }
    void timerCallback() override { mi.set (engine.inPeak); ml.set (engine.lPeak); mr.set (engine.rPeak); }

    ApplicationProperties props;
    AudioPluginFormatManager formats;
    AudioDeviceManager devices;
    Engine engine;
    std::unique_ptr<EditorWindow> editor;
    std::unique_ptr<FileChooser> chooser;
    TextButton load { "Load VST3" }, edit { "Show plugin" }, unload { "Unload" }, audio { "Audio settings" };
    Label name, status, device, modeL { {}, "Input mode" }, inL { {}, "Input" }, gainL { {}, "Input gain" }, lIn { {}, "In" }, lL { {}, "Out L" }, lR { {}, "Out R" };
    ComboBox modeBox, input, inputR; Slider gain;
    ToggleButton mute { "Mute output" }, bypass { "Bypass plugin" };
    Meter mi, ml, mr;
};

//==============================================================================
/** --test file.vst3: loads the plugin and sends mono noise through the same engine, with no audio device. */
static int runTest (const String& path)
{
    VST3PluginFormat fmt; OwnedArray<PluginDescription> found;
    fmt.findAllTypesForFile (found, path);
    if (found.isEmpty()) { std::cout << "FAIL no plugin found\n"; return 1; }
    String err; auto p = fmt.createInstanceFromDescription (*found[0], 48000, 512, err);
    if (! p) { std::cout << "FAIL " << err << "\n"; return 1; }
    auto holder = std::make_shared<Engine>(); holder->configure (48000, 512); holder->setPlugin (std::move (p));
    Timer::callAfterDelay (5000, [holder] { auto& e = *holder; // some plugins finish loading in the background
    static Random rnd (1); static std::vector<float> in (512), in2 (512), l (512), r (512);
    auto pass = [holder] (const char* tag, bool silenceL)
    {
        auto& e = *holder;
        double sl = 0, sr = 0, sd = 0;
        for (int b = 0; b < 300; ++b)
        {
            for (auto& x : in)  x = silenceL ? 0.0f : (rnd.nextFloat() - 0.5f) * 0.25f;
            for (auto& x : in2) x = (rnd.nextFloat() - 0.5f) * 0.25f;
            e.process (in.data(), in2.data(), l.data(), r.data(), 512);
            if (b < 100) continue; // let the previous pass fade
            for (int i = 0; i < 512; ++i) { sl += l[i] * l[i]; sr += r[i] * r[i]; sd += (l[i] - r[i]) * (l[i] - r[i]); }
        }
        auto rms = [] (double x) { return String (Decibels::gainToDecibels (std::sqrt (x / (200 * 512))), 1); };
        std::cout << tag << " | " << e.describe() << " | L " << rms (sl) << " R " << rms (sr) << " L-R " << rms (sd) << std::endl;
    };
    pass ("mono", false);
    e.setStereoInput (true);  pass ("stereo", false); pass ("stereo, R only", true);
    e.setStereoInput (false); pass ("back to mono", false);
    e.bypass = true; e.setStereoInput (true); pass ("bypass stereo, R only", true); e.bypass = false;
    Timer::callAfterDelay (5000, [holder, pass]
    {
        pass ("stereo, after 5 s", false);
        holder->setStereoInput (false);
        Timer::callAfterDelay (5000, [holder, pass] { pass ("mono, after 5 s", false); holder->setPlugin (nullptr); JUCEApplication::getInstance()->quit(); });
    }); });
    return 0;
}

class App : public JUCEApplication
{
public:
    const String getApplicationName() override { return "VST3 Host"; }
    const String getApplicationVersion() override { return "1.0.0"; }
    bool moreThanOneInstanceAllowed() override { return true; }
    void initialise (const String&) override
    {
        const auto args = getCommandLineParameterArray();
        if (args.size() >= 2 && args[0] == "--test")
        {
            MessageManager::callAsync ([path = args[1]] { const int r = runTest (path); setRet (r); if (r != 0) quit(); });
            return;
        }
        window = std::make_unique<Window>();
    }
    void shutdown() override { window.reset(); }
    void systemRequestedQuit() override { quit(); }
private:
    static void setRet (int r) { getInstance()->setApplicationReturnValue (r); }
    struct Window : public DocumentWindow
    {
        Window() : DocumentWindow ("VST3 Host", Colour (0xff24282e), closeButton | minimiseButton)
        {
            setUsingNativeTitleBar (true);
            setContentOwned (new MainView(), true);
            centreWithSize (getWidth(), getHeight());
            setVisible (true);
        }
        void closeButtonPressed() override { JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    std::unique_ptr<Window> window;
};
START_JUCE_APPLICATION (App)
